import AppKit

public enum BadgeState: Equatable, Sendable {
    case idle, active(Int), approvalPending(Int), panic

    /// Panic comes first, then a waiting question, and then running sessions.
    public static func derive(panic: GlobalPanicController.Phase, approvals: Int, sessions: [SessionSummary]) -> BadgeState {
        if panic != .ready { return .panic }
        if approvals > 0 { return .approvalPending(approvals) }
        let running = sessions.filter(\.isActive).count
        return running > 0 ? .active(running) : .idle
    }

    public var symbol: String {
        switch self {
        case .idle: "moon"
        case .active: "moon.fill"
        case .approvalPending: "questionmark.circle.fill"
        case .panic: "stop.circle.fill"
        }
    }

    public var label: String {
        switch self {
        case .idle: "Dracua: idle"
        case .active(let n): "Dracua: \(n) active"
        case .approvalPending(let n): "Dracua: \(n) waiting for you"
        case .panic: "Dracua: panic stop"
        }
    }
}

/// The menu-bar item and its popover. It shows state and passes clicks along. It decides no policy.
@MainActor public final class StatusItemController {
    public let monitor: DaemonMonitor
    public let permissions: PermissionsController
    public let approvals: ApprovalController
    public let panic: GlobalPanicController
    public let schedules: ScheduleController
    public let replay = ReplayController()
    public let allowlist = AllowlistController()
    public let overlay = OverlayController()
    public let peekIn = PeekInController()
    public private(set) var selectedSessionId: String?
    /// Why the app's own daemon is not running. It is shown only while no daemon answers.
    public var hostProblem: String? { didSet { changed() } }

    private var item: NSStatusItem?
    private let popover = Lazy { NSPopover() }
    private var drawn: [String] = []

    public init(client: DaemonClient, panic: GlobalPanicController? = nil, approvals: ApprovalController? = nil, schedules: ScheduleController? = nil) {
        monitor = DaemonMonitor(client: client)
        permissions = PermissionsController(client: client)
        self.approvals = approvals ?? ApprovalController()
        self.panic = panic ?? GlobalPanicController(client: client)
        self.schedules = schedules ?? ScheduleController()
        monitor.onChange = { [weak self] in self?.changed() }
        self.panic.onChange = { [weak self] in self?.changed() }
        self.approvals.onChange = { [weak self] in self?.changed() }
        self.approvals.onRequest = { [weak self] in if self?.item != nil { self?.approvals.present() } }
    }

    /// What the app has a view for, but the daemon has no method or event for.
    public static let missingNote = "Not supported by this daemon yet: approvals, takeover, live view, and changes to limits."

    public var badge: BadgeState { .derive(panic: panic.phase, approvals: approvals.pending.count, sessions: monitor.sessions) }

    public var healthText: String {
        switch monitor.link {
        case .unknown: "Checking the daemon"
        case .connected: monitor.reconnects == 0 ? "Daemon connected" : "Daemon connected again"
        case .offline(let why): hostProblem.map { "\(why) \($0)" } ?? why
        }
    }

    /// The chosen session, or the first one when the choice has gone.
    public var selected: SessionSummary? { monitor.sessions.first { $0.sessionId == selectedSessionId } ?? monitor.sessions.first }

    public func select(sessionId: String) {
        guard monitor.sessions.contains(where: { $0.sessionId == sessionId }) else { return }
        selectedSessionId = sessionId
        changed()
    }

    public static func sessionLine(_ s: SessionSummary) -> String {
        "\(displaySafe(s.sessionLabel))  \(displaySafe(s.state))  \(displaySafe(s.mode))\(s.backgroundOnly ? "  background only" : "")"
    }

    // MARK: Drawing

    /// Adds the menu-bar item. Tests never call this.
    public func install() {
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        item.button?.target = self
        item.button?.action = #selector(toggle)
        self.item = item
        panic.enableShortcut()
        monitor.startWatching()
        changed()
    }

    public func uninstall() {
        monitor.stopWatching()
        panic.disableShortcut()
        if let item { NSStatusBar.system.removeStatusItem(item) }
        item = nil
    }

    private func changed() {
        guard let button = item?.button else { return }
        button.image = NSImage(systemSymbolName: badge.symbol, accessibilityDescription: badge.label)
        button.toolTip = badge.label
        // Redraw only when the text changed, so a refresh does not close a menu someone is using.
        if popover.value.isShown, summary != drawn { draw() }
    }

    @objc private func toggle() {
        guard let button = item?.button else { return }
        if popover.value.isShown { popover.value.close(); return }
        popover.value.behavior = .transient
        draw()
        popover.value.show(relativeTo: button.bounds, of: button, preferredEdge: .minY)
        Task { await permissions.refresh(); await schedules.refresh(); await monitor.refresh() }
    }

    private var permissionLines: [String] {
        permissions.report.map { PermissionsController.rows(for: $0).map { "\($0.level == .good ? "✓" : "•") \($0.title): \($0.detail)" } } ?? [permissions.problem ?? "Checking"]
    }

    private var summary: [String] {
        [healthText, panic.text, selected?.sessionId ?? ""] + monitor.sessions.map(Self.sessionLine) + permissionLines + schedules.lines
    }

    private func draw() {
        drawn = summary
        var views: [NSView] = [textLine("Dracua", bold: true), textLine(healthText)]
        views.append(ActionButton("Panic stop  \(panic.shortcutActive ? GlobalPanicController.shortcutText : "")") { [weak self] in Task { await self?.panic.panic() } })
        if panic.phase != .ready {
            views += [textLine(panic.text), ActionButton("Clear") { [weak self] in self?.panic.acknowledge() }]
        }
        views.append(textLine("Sessions", bold: true))
        views += monitor.sessions.isEmpty ? [textLine("No sessions")] : monitor.sessions.map { s in
            let button = ActionButton(Self.sessionLine(s)) { [weak self] in self?.select(sessionId: s.sessionId) }
            button.setButtonType(.radio)
            button.state = s.sessionId == selected?.sessionId ? .on : .off
            return button
        }
        if let session = selected {
            views.append(ActionButton("Limits…") { [weak self] in self?.allowlist.show(session: session, missingApps: self?.permissions.report?.authorizedTargetsMissing) })
        }
        views.append(textLine("Permissions", bold: true))
        views += permissionLines.map { textLine($0) }
        views.append(textLine("Schedules", bold: true))
        views += schedules.lines.map { textLine($0) }
        views.append(textLine(Self.missingNote))
        views.append(row([ActionButton("Replay…") { [weak self] in self?.replay.chooseAndShow() }, ActionButton("Quit") { NSApp.terminate(nil) }]))
        let holder = NSViewController()
        holder.view = column(views)
        popover.value.contentViewController = holder
    }
}

/// Builds its value on first use, so creating a controller in a test makes no window.
@MainActor private final class Lazy<Value> {
    private let make: () -> Value
    lazy var value = make()
    init(_ make: @escaping () -> Value) { self.make = make }
}
