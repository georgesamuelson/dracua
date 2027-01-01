import AppKit

/// What a person is asked to allow, exactly once.
public struct ApprovalRequest: Equatable, Sendable {
    public enum Scope: Equatable, Sendable {
        case foregroundAction(String)
        case destructiveAction(String)
        case persistentProfile(profileName: String, domains: [String], allowVisible: Bool)
        var text: String {
            switch self {
            case .foregroundAction(let step):
                return "One foreground action (rung 4): \(displaySafe(step))"
            case .destructiveAction(let step):
                return "One destructive action: \(displaySafe(step))"
            case .persistentProfile(let profileName, let domains, let allowVisible):
                let domainList = domains.isEmpty ? "none" : domains.map { displaySafe($0) }.joined(separator: ", ")
                let vis = allowVisible ? ", visible window" : ""
                return "Signed-in Chrome profile '\(displaySafe(profileName))' (domains: \(domainList)\(vis))"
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
/// fresh hardware left-mouse click directly inside the specific approval or confirm button's bounds. A click
/// made by a program carries its process id, an accessibility press has no fresh hardware mouse event, and
/// a keystroke or click elsewhere in the panel never satisfies button hit-testing.
public struct ClickOrigin: Equatable, Sendable {
    public var isMouseOrKeyboard: Bool
    public var sourceProcess: Int64
    public var ageSeconds: Double
    public var inApprovalPanel: Bool
    public var inApprovalButton: Bool

    public init(
        isMouseOrKeyboard: Bool,
        sourceProcess: Int64,
        ageSeconds: Double,
        inApprovalPanel: Bool,
        inApprovalButton: Bool = true
    ) {
        self.isMouseOrKeyboard = isMouseOrKeyboard
        self.sourceProcess = sourceProcess
        self.ageSeconds = ageSeconds
        self.inApprovalPanel = inApprovalPanel
        self.inApprovalButton = inApprovalButton
    }

    public var isHuman: Bool {
        isMouseOrKeyboard
            && sourceProcess == 0
            && (0...1).contains(ageSeconds)
            && inApprovalPanel
            && inApprovalButton
    }

    /// Evaluates a concrete `NSEvent` against the owning window and target approval/confirm `NSButton`.
    /// Accepts ONLY a fresh hardware left-mouse click (`.leftMouseUp` or `.leftMouseDown`, never keystrokes)
    /// whose window coordinates convert into `button.bounds`.
    @MainActor public static func evaluate(
        event: NSEvent?,
        in window: NSWindow?,
        button: NSButton?,
        nowUptime: TimeInterval = ProcessInfo.processInfo.systemUptime
    ) -> ClickOrigin {
        let none = ClickOrigin(
            isMouseOrKeyboard: false,
            sourceProcess: -1,
            ageSeconds: .infinity,
            inApprovalPanel: false,
            inApprovalButton: false
        )
        guard let window, let event, let raw = event.cgEvent else { return none }
        let isMouseClick = [.leftMouseUp, .leftMouseDown].contains(event.type)
        let inWindow = event.window === window
        let inButton: Bool
        if let button {
            if isMouseClick && inWindow && button.window === window && !button.isHiddenOrHasHiddenAncestor && button.isEnabled {
                let localPoint = button.convert(event.locationInWindow, from: nil)
                inButton = button.bounds.contains(localPoint)
            } else {
                inButton = false
            }
        } else {
            inButton = isMouseClick && inWindow && hitConfirmButton(in: window, at: event.locationInWindow)
        }
        return ClickOrigin(
            isMouseOrKeyboard: isMouseClick,
            sourceProcess: raw.getIntegerValueField(.eventSourceUnixProcessID),
            ageSeconds: nowUptime - event.timestamp,
            inApprovalPanel: inWindow,
            inApprovalButton: inButton
        )
    }

    @MainActor static func current(in window: NSWindow?, button: NSButton? = nil) -> ClickOrigin {
        evaluate(event: NSApp.currentEvent, in: window, button: button)
    }

    @MainActor private static func hitConfirmButton(in window: NSWindow, at windowPoint: NSPoint) -> Bool {
        guard let root = window.contentView else { return false }
        return containsHitConfirmButton(in: root, windowPoint: windowPoint)
    }

    @MainActor private static func containsHitConfirmButton(in view: NSView, windowPoint: NSPoint) -> Bool {
        if let btn = view as? NSButton,
           btn.title == "Confirm & allow resume",
           !btn.isHiddenOrHasHiddenAncestor,
           btn.isEnabled
        {
            let localPoint = btn.convert(windowPoint, from: nil)
            if btn.bounds.contains(localPoint) { return true }
        }
        for subview in view.subviews {
            if containsHitConfirmButton(in: subview, windowPoint: windowPoint) { return true }
        }
        return false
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
    /// Optional headless presentation hook used by tests so they never open a live panel window.
    var customPresenter: (@MainActor (Ticket) -> Void)?
    private(set) var activeRequestId: String?
    private var seen: Set<String> = []
    private var dismissed: Set<String> = []
    private let channel: any ApprovalChannel
    private let clock: MillisecondClock
    private let wallClock: MillisecondClock
    private var panel: NSPanel?
    private var countdown: Timer?

    public init(
        channel: any ApprovalChannel = NoApprovalChannel(),
        clock: @escaping MillisecondClock = monotonicMs,
        wallClock: @escaping MillisecondClock = { UInt64(Date().timeIntervalSince1970 * 1000) }
    ) {
        self.channel = channel
        self.clock = clock
        self.wallClock = wallClock
        super.init()
    }

    /// Requests that can still be answered. One past its deadline is left out, even when no countdown is running.
    public var pending: [Ticket] {
        let now = clock()
        return tickets.filter { $0.state == .pending && now < $0.deadlineMs }
    }

    /// The oldest pending request that the operator has not already dismissed by closing its panel.
    var nextPendingToPresent: Ticket? {
        pending.first { !dismissed.contains($0.request.id) }
    }

    /// Queues a request. An id is good for one request, ever.
    @discardableResult public func receive(_ request: ApprovalRequest, ttlMs: UInt64 = ApprovalController.grantTtlMs) -> Bool {
        guard seen.insert(request.id).inserted else { return false }
        let clampedTtl = min(max(1, ttlMs), Self.grantTtlMs)
        tickets.append(Ticket(request: request, deadlineMs: clock() + clampedTtl, state: .pending))
        onChange?()
        onRequest?()
        return true
    }

    /// Converts a daemon `PendingApproval` into an `ApprovalRequest` and queues it with its remaining TTL.
    @discardableResult public func receive(_ pending: PendingApproval, nowWallMs: UInt64? = nil) -> Bool {
        let now = nowWallMs ?? wallClock()
        guard pending.expiresAtMs > now else { return false }
        let remainingMs = min(max(1, pending.expiresAtMs - now), Self.grantTtlMs)
        let (scope, app, window): (ApprovalRequest.Scope, String, String) = switch pending.kind {
        case .foreground:
            (.foregroundAction(pending.summary), pending.scope ?? "foreground target", pending.summary)
        case .destructive:
            (.destructiveAction(pending.scope ?? pending.summary), pending.summary, pending.scope ?? pending.summary)
        case .persistentProfile:
            (.persistentProfile(profileName: pending.profileName ?? "profile", domains: pending.requestedDomains, allowVisible: pending.requestedVisible), "Google Chrome", pending.summary)
        }
        return receive(ApprovalRequest(id: pending.approvalRequestId, sessionLabel: pending.sessionLabel, caller: pending.sessionId, app: app, window: window, scope: scope), ttlMs: remainingMs)
    }

    /// Reconciles local pending tickets with the daemon's `human_list_approvals` snapshot:
    /// expires local pending tickets whose ID disappeared, and queues newly arrived daemon tickets.
    public func sync(pendingApprovals: [PendingApproval], nowWallMs: UInt64? = nil) {
        tick()
        let liveIds = Set(pendingApprovals.map(\.approvalRequestId))
        var pruned = false, activePruned = false
        for i in tickets.indices where tickets[i].state == .pending && !liveIds.contains(tickets[i].request.id) {
            tickets[i].state = .expired; pruned = true
            if tickets[i].request.id == activeRequestId { activePruned = true }
        }
        if pruned { onChange?() }
        if activePruned && (panel != nil || customPresenter != nil) { present() }
        let now = nowWallMs ?? wallClock()
        for item in pendingApprovals { _ = receive(item, nowWallMs: now) }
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

    /// Shows the oldest open request that has not been dismissed. Neither button is the default,
    /// so Return cannot approve by accident.
    func present() {
        closePanelSilently()
        stopCountdown()
        guard let ticket = nextPendingToPresent else { return }
        let id = ticket.request.id
        activeRequestId = id
        if let customPresenter {
            customPresenter(ticket)
            return
        }
        let clockLine = textLine("")
        let buttons = ApprovalChoice.allCases.map { choice -> NSButton in
            weak var buttonRef: NSButton?
            let button = ActionButton(choice.rawValue) { [weak self] in
                guard let self else { return }
                // After a failed answer, either button moves on to the next request.
                if case .failed? = self.tickets.first(where: { $0.request.id == id })?.state { return self.present() }
                let origin = ClickOrigin.current(in: self.panel, button: buttonRef)
                Task {
                    await self.decide(id, choice, origin: origin)
                    if case .failed(let why)? = self.tickets.first(where: { $0.request.id == id })?.state {
                        self.invalidateCountdown()
                        clockLine.stringValue = why
                    } else if self.tickets.first(where: { $0.request.id == id })?.state != .pending {
                        self.present()
                    }
                }
            }
            buttonRef = button
            return button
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

    /// Shows the time left at once, and then four times a second. Stops once the request is no longer pending.
    func startCountdown(_ id: String, show: @escaping @MainActor (String) -> Void) {
        invalidateCountdown()
        activeRequestId = id
        show("Expires in \(secondsLeft(id)) s")
        countdown = Timer.scheduledTimer(withTimeInterval: 0.25, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.tick()
                switch self.tickets.first(where: { $0.request.id == id })?.state {
                case .pending:
                    show("Expires in \(self.secondsLeft(id)) s")
                case .sending:
                    break
                case .expired:
                    self.invalidateCountdown()
                    self.present()
                case .approved, .denied, .failed, nil:
                    self.invalidateCountdown()
                }
            }
        }
    }

    private func invalidateCountdown() {
        countdown?.invalidate()
        countdown = nil
    }

    private func closePanelSilently() {
        guard let old = panel else { return }
        old.delegate = nil
        panel = nil
        old.close()
    }

    private func stopCountdown() {
        invalidateCountdown()
        panel = nil
        activeRequestId = nil
    }

    /// Closing the panel answers nothing, so the dismissed request expires on its own and stays refused,
    /// while the next pending queued approval request surfaces immediately.
    public func windowWillClose(_ notification: Notification) {
        if let closed = notification.object as? NSWindow, let current = panel, closed !== current {
            return
        }
        if let active = activeRequestId {
            dismissed.insert(active)
        }
        stopCountdown()
        if nextPendingToPresent != nil {
            present()
        }
    }
}
