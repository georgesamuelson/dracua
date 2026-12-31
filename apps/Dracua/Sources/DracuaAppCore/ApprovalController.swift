import AppKit

/// What a person is asked to allow, exactly once.
public struct ApprovalRequest: Equatable, Sendable {
    public enum Scope: Equatable, Sendable {
        case foregroundAction(String)
        case destructiveAction(String)
        var text: String {
            switch self {
            case .foregroundAction(let step): "One foreground action (rung 4): \(displaySafe(step))"
            case .destructiveAction(let step): "One destructive action: \(displaySafe(step))"
            }
        }
    }
    public let id: String
    public let sessionLabel: String
    public let caller: String
    public let app: String
    public let window: String
    public let scope: Scope
    public init(id: String, sessionLabel: String, caller: String, app: String, window: String, scope: Scope) {
        self.id = id
        self.sessionLabel = sessionLabel
        self.caller = caller
        self.app = app
        self.window = window
        self.scope = scope
    }
}

/// The only two answers. There is no standing permission.
public enum ApprovalChoice: String, CaseIterable, Sendable {
    case approveOnce = "Approve once"
    case deny = "Deny"
}

/// The trusted, human-facing side of the daemon. It is not the normal socket, which refuses every grant.
public protocol ApprovalChannel: Sendable { func send(_ choice: ApprovalChoice, requestId: String) async throws }

public struct NoApprovalChannel: ApprovalChannel {
    public init() {}
    public func send(_ choice: ApprovalChoice, requestId: String) async throws { throw ChannelUnavailable("approvals from the app") }
}

/// Where a click came from. An agent that can click must not be able to approve itself, so approval needs a
/// fresh hardware event in the approval panel. A click made by a program carries its process id, and an
/// accessibility press has no fresh event at all.
public struct ClickOrigin: Equatable, Sendable {
    public var isMouseOrKeyboard: Bool
    public var sourceProcess: Int64
    public var ageSeconds: Double
    public var inApprovalPanel: Bool

    public init(isMouseOrKeyboard: Bool, sourceProcess: Int64, ageSeconds: Double, inApprovalPanel: Bool) {
        self.isMouseOrKeyboard = isMouseOrKeyboard
        self.sourceProcess = sourceProcess
        self.ageSeconds = ageSeconds
        self.inApprovalPanel = inApprovalPanel
    }

    public var isHuman: Bool { isMouseOrKeyboard && sourceProcess == 0 && (0...1).contains(ageSeconds) && inApprovalPanel }

    @MainActor static func current(in window: NSWindow?) -> ClickOrigin {
        let none = ClickOrigin(isMouseOrKeyboard: false, sourceProcess: -1, ageSeconds: .infinity, inApprovalPanel: false)
        guard let window, let event = NSApp.currentEvent, let raw = event.cgEvent else { return none }
        return ClickOrigin(
            isMouseOrKeyboard: [.leftMouseUp, .leftMouseDown, .keyDown, .keyUp].contains(event.type),
            sourceProcess: raw.getIntegerValueField(.eventSourceUnixProcessID),
            ageSeconds: ProcessInfo.processInfo.systemUptime - event.timestamp,
            inApprovalPanel: event.window === window)
    }
}

@MainActor public final class ApprovalController: NSObject, NSWindowDelegate {
    /// The same as the daemon's `DEFAULT_GRANT_TTL_MS`.
    public static let grantTtlMs: UInt64 = 30_000
    public static let panelStyle = PanelStyle(hiddenFromScreenSharing: true, ignoresMouse: false, allSpacesAndFullScreen: true)

    public enum State: Equatable, Sendable { case pending, sending, approved, denied, expired, failed(String) }
    public struct Ticket: Equatable, Sendable {
        public let request: ApprovalRequest
        public let deadlineMs: UInt64
        public internal(set) var state: State
    }

    public private(set) var tickets: [Ticket] = []
    public var onChange: (() -> Void)?
    /// Called for a new request only, so an answer that failed stays on screen.
    var onRequest: (() -> Void)?
    private var seen: Set<String> = []
    private let channel: any ApprovalChannel
    private let clock: MillisecondClock
    private var panel: NSPanel?
    private var countdown: Timer?

    public init(channel: any ApprovalChannel = NoApprovalChannel(), clock: @escaping MillisecondClock = monotonicMs) {
        self.channel = channel
        self.clock = clock
        super.init()
    }

    /// Requests that can still be answered. One past its deadline is left out, even when no countdown is running.
    public var pending: [Ticket] {
        let now = clock()
        return tickets.filter { $0.state == .pending && now < $0.deadlineMs }
    }

    /// Queues a request. An id is good for one request, ever.
    @discardableResult public func receive(_ request: ApprovalRequest) -> Bool {
        guard seen.insert(request.id).inserted else { return false }
        tickets.append(Ticket(request: request, deadlineMs: clock() + Self.grantTtlMs, state: .pending))
        onChange?()
        onRequest?()
        return true
    }

    public func secondsLeft(_ id: String) -> UInt64 {
        guard let ticket = tickets.first(where: { $0.request.id == id }), ticket.state == .pending else { return 0 }
        let now = clock()
        return ticket.deadlineMs > now ? (ticket.deadlineMs - now + 999) / 1000 : 0
    }

    /// Expires every request whose time is up.
    public func tick() {
        let now = clock()
        var changed = false
        for i in tickets.indices where tickets[i].state == .pending && now >= tickets[i].deadlineMs {
            tickets[i].state = .expired
            changed = true
        }
        if changed { onChange?() }
    }

    /// Answers one request once. Any second answer is ignored, even while the first is still being sent.
    public func decide(_ id: String, _ choice: ApprovalChoice, origin: ClickOrigin) async {
        tick()
        guard let i = tickets.firstIndex(where: { $0.request.id == id }), tickets[i].state == .pending else { return }
        switch choice {
        case .deny:
            // No is final, even when the daemon cannot be told. Without a grant, the action stays refused.
            tickets[i].state = .denied
            onChange?()
            try? await channel.send(.deny, requestId: id)
        case .approveOnce:
            guard origin.isHuman else { return }
            tickets[i].state = .sending
            do { try await channel.send(.approveOnce, requestId: id); tickets[i].state = .approved }
            catch { tickets[i].state = .failed(explain(error)) }
            onChange?()
        }
    }

    public static func lines(for request: ApprovalRequest) -> [String] {
        [
            "Session: \(displaySafe(request.sessionLabel))",
            "Asked by: \(displaySafe(request.caller))",
            "App: \(displaySafe(request.app))",
            "Window: \(displaySafe(request.window))",
            request.scope.text,
        ]
    }

    /// Shows the oldest open request. Neither button is the default, so Return cannot approve by accident.
    func present() {
        panel?.close()
        stopCountdown()
        guard let ticket = pending.first else { return }
        let id = ticket.request.id
        let clockLine = textLine("")
        let buttons = ApprovalChoice.allCases.map { choice in
            ActionButton(choice.rawValue) { [weak self] in
                guard let self else { return }
                // After a failed answer, either button moves on to the next request.
                if case .failed? = self.tickets.first(where: { $0.request.id == id })?.state { return self.present() }
                let origin = ClickOrigin.current(in: self.panel)
                Task {
                    await self.decide(id, choice, origin: origin)
                    if case .failed(let why)? = self.tickets.first(where: { $0.request.id == id })?.state { clockLine.stringValue = why }
                    else if self.tickets.first(where: { $0.request.id == id })?.state != .pending { self.present() }
                }
            }
        }
        let content = column([textLine("Dracua needs your answer", bold: true)] + Self.lines(for: ticket.request).map { textLine($0) } + [clockLine, row(buttons)])
        let made = Self.panelStyle.makePanel(title: "Approval", content: content)
        panel = made
        made.delegate = self
        startCountdown(id) { clockLine.stringValue = $0 }
        made.center()
        made.orderFrontRegardless()
    }

    var isCountingDown: Bool { countdown != nil }

    /// Shows the time left at once, and then four times a second.
    func startCountdown(_ id: String, show: @escaping @MainActor (String) -> Void) {
        countdown?.invalidate()
        show("Expires in \(secondsLeft(id)) s")
        countdown = Timer.scheduledTimer(withTimeInterval: 0.25, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.tick()
                switch self.tickets.first(where: { $0.request.id == id })?.state {
                case .pending: show("Expires in \(self.secondsLeft(id)) s")
                case .expired: self.present()
                default: break
                }
            }
        }
    }

    private func stopCountdown() {
        countdown?.invalidate()
        countdown = nil
        panel = nil
    }

    /// Closing the panel answers nothing, so the request expires and the action stays refused.
    public func windowWillClose(_ notification: Notification) { stopCountdown() }
}
