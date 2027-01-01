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

    public var label: String {
        switch self {
        case .idle: "Dracua: idle"
        case .active(let n): "Dracua: \(n) active"
        case .approvalPending(let n): "Dracua: \(n) waiting for you"
        case .panic: "Dracua: panic stop"
        }
    }

    /// Renders the custom monochrome Dracua crescent, twin fangs, and nested cutout diamond template image.
    /// Adapts automatically to Light and Dark Mode macOS menu bars via `isTemplate = true`.
    public func makeMenuBarImage() -> NSImage {
        let state = self
        let size = NSSize(width: 18, height: 18)
        let image = NSImage(size: size, flipped: false) { rect in
            guard let ctx = NSGraphicsContext.current?.cgContext else { return false }
            ctx.saveGState()
            ctx.setAllowsAntialiasing(true)
            ctx.setShouldAntialias(true)
            ctx.translateBy(x: rect.minX, y: rect.minY)
            ctx.scaleBy(x: rect.width / 18.0, y: rect.height / 18.0)

            let ink = NSColor.black.cgColor
            ctx.beginTransparencyLayer(auxiliaryInfo: nil)

            // 1. Geometric crescent cradle with nested diamond cutout in its lower band.
            let isBold: Bool
            switch state {
            case .active: isBold = true
            case .idle, .approvalPending, .panic: isBold = false
            }

            ctx.setFillColor(ink)
            ctx.addEllipse(in: CGRect(x: 1.8, y: 1.4, width: 14.4, height: 14.4))
            ctx.fillPath()

            ctx.setBlendMode(.clear)
            if isBold {
                ctx.addEllipse(in: CGRect(x: 3.9, y: 5.8, width: 10.2, height: 10.2))
            } else {
                ctx.addEllipse(in: CGRect(x: 3.5, y: 5.2, width: 11.0, height: 11.0))
            }
            ctx.fillPath()

            let diamond = CGMutablePath()
            let diamondY: CGFloat = isBold ? 3.6 : 3.3
            let diamondHalfW: CGFloat = isBold ? 1.2 : 1.05
            let diamondHalfH: CGFloat = isBold ? 1.15 : 1.05
            diamond.move(to: CGPoint(x: 9.0, y: diamondY + diamondHalfH))
            diamond.addLine(to: CGPoint(x: 9.0 + diamondHalfW, y: diamondY))
            diamond.addLine(to: CGPoint(x: 9.0, y: diamondY - diamondHalfH))
            diamond.addLine(to: CGPoint(x: 9.0 - diamondHalfW, y: diamondY))
            diamond.closeSubpath()
            ctx.addPath(diamond)
            ctx.fillPath()

            // 2. Twin-fang crown silhouette centered inside the crescent cradle.
            ctx.setBlendMode(.normal)
            ctx.setFillColor(ink)
            let fangs = CGMutablePath()
            if isBold {
                fangs.move(to: CGPoint(x: 4.9, y: 13.7))
                fangs.addLine(to: CGPoint(x: 13.1, y: 13.7))
                fangs.addLine(to: CGPoint(x: 11.3, y: 7.0))
                fangs.addLine(to: CGPoint(x: 9.8, y: 11.3))
                fangs.addLine(to: CGPoint(x: 9.0, y: 10.6))
                fangs.addLine(to: CGPoint(x: 8.2, y: 11.3))
                fangs.addLine(to: CGPoint(x: 6.7, y: 7.0))
                fangs.closeSubpath()
            } else {
                fangs.move(to: CGPoint(x: 5.2, y: 13.5))
                fangs.addLine(to: CGPoint(x: 12.8, y: 13.5))
                fangs.addLine(to: CGPoint(x: 11.2, y: 7.3))
                fangs.addLine(to: CGPoint(x: 9.7, y: 11.5))
                fangs.addLine(to: CGPoint(x: 9.0, y: 10.9))
                fangs.addLine(to: CGPoint(x: 8.3, y: 11.5))
                fangs.addLine(to: CGPoint(x: 6.8, y: 7.3))
                fangs.closeSubpath()
            }
            ctx.addPath(fangs)
            ctx.fillPath()

            // 3. State-specific monochrome indicator overlays.
            switch state {
            case .idle:
                break
            case .active:
                // Upper-right filled active indicator dot with clear halo wide enough to knock out the right crescent tip cleanly.
                ctx.setBlendMode(.clear)
                ctx.addEllipse(in: CGRect(x: 10.8, y: 11.3, width: 6.8, height: 6.8))
                ctx.fillPath()
                ctx.setBlendMode(.normal)
                ctx.setFillColor(ink)
                ctx.addEllipse(in: CGRect(x: 12.2, y: 12.7, width: 4.0, height: 4.0))
                ctx.fillPath()
            case .approvalPending:
                // Upper-right attention ring with center pip, distinct from the solid active dot.
                ctx.setBlendMode(.clear)
                ctx.addEllipse(in: CGRect(x: 10.7, y: 10.7, width: 7.2, height: 7.2))
                ctx.fillPath()
                ctx.setBlendMode(.normal)
                ctx.setStrokeColor(ink)
                ctx.setLineWidth(1.15)
                ctx.addEllipse(in: CGRect(x: 11.85, y: 11.85, width: 4.9, height: 4.9))
                ctx.strokePath()
                ctx.setFillColor(ink)
                ctx.addEllipse(in: CGRect(x: 13.65, y: 13.65, width: 1.3, height: 1.3))
                ctx.fillPath()
            case .panic:
                // Crisp diagonal stop/slash overlay across the mark with clear trench separation.
                ctx.setBlendMode(.clear)
                ctx.setLineWidth(3.2)
                ctx.setLineCap(.round)
                ctx.move(to: CGPoint(x: 2.4, y: 2.4))
                ctx.addLine(to: CGPoint(x: 15.6, y: 15.6))
                ctx.strokePath()

                ctx.setBlendMode(.normal)
                ctx.setStrokeColor(ink)
                ctx.setLineWidth(1.7)
                ctx.setLineCap(.round)
                ctx.move(to: CGPoint(x: 2.4, y: 2.4))
                ctx.addLine(to: CGPoint(x: 15.6, y: 15.6))
                ctx.strokePath()
            }

            ctx.endTransparencyLayer()
            ctx.restoreGState()
            return true
        }
        image.isTemplate = true
        image.accessibilityDescription = label
        return image
    }
}

/// The menu-bar item and its popover. It shows state and passes clicks along. It decides no policy.
@MainActor public final class StatusItemController {
    public let monitor: DaemonMonitor
    public let permissions: PermissionsController
    public let approvals: ApprovalController
    public let browserApprovals = BrowserApprovalController()
    public let sessionStart: SessionStartController
    public let panic: GlobalPanicController
    public let schedules: ScheduleController
    public let replay = ReplayController()
    public let allowlist = AllowlistController()
    public let overlay: OverlayController
    public let peekIn = PeekInController()
    /// Optional explicit human control channel (primarily for tests). When nil, uses the live
    /// channel registered by a running `DaemonHostController` for the same daemon socket path.
    public var humanControl: (any HumanControlChannel)? { didSet { updateApprovalPolling(); changed() } }
    public var effectiveHumanControl: (any HumanControlChannel)? {
        humanControl ?? HostedHumanControlRegistry.client(for: monitor.socketPath)
    }
    public private(set) var selectedSessionId: String?
    public private(set) var showAllEnded = false
    public private(set) var actionFeedback: String?
    /// Why the app's own daemon is not running. It is shown only while no daemon answers.
    public var hostProblem: String? { didSet { changed() } }

    public static let popoverWidth: CGFloat = 400
    public static let maxSessionsListHeight: CGFloat = 240
    public static let maxSchedulesListHeight: CGFloat = 140
    public static let defaultEndedLimit = 5
    public static let approvalPollInterval: TimeInterval = 0.5

    private var item: NSStatusItem?
    private let popover = Lazy { NSPopover() }
    private var drawn: [String] = []
    private weak var sessionsScrollView: NSScrollView?
    private weak var schedulesScrollView: NSScrollView?
    private var savedSessionsScrollY: CGFloat = 0
    private var savedSchedulesScrollY: CGFloat = 0
    private var approvalTimer: Timer?
    private var isPollingApprovals = false

    var isApprovalPollingActive: Bool { approvalTimer != nil }

    public init(
        client: DaemonClient,
        panic: GlobalPanicController? = nil,
        approvals: ApprovalController? = nil,
        schedules: ScheduleController? = nil,
        humanControl: (any HumanControlChannel)? = nil,
        sessionStart: SessionStartController? = nil,
        overlay: OverlayController? = nil
    ) {
        let box = WeakStatusBox()
        monitor = DaemonMonitor(client: client)
        permissions = PermissionsController(client: client)
        self.approvals = approvals ?? ApprovalController(channel: HumanControlApprovalChannel { box.owner?.effectiveHumanControl })
        self.overlay = overlay ?? OverlayController(channel: HumanControlHandoffChannel { box.owner?.effectiveHumanControl })
        self.sessionStart = sessionStart ?? SessionStartController()
        self.panic = panic ?? GlobalPanicController(client: client)
        self.schedules = schedules ?? ScheduleController()
        self.humanControl = humanControl
        box.owner = self
        monitor.humanControlProvider = { [weak self] in self?.effectiveHumanControl }
        monitor.onChange = { [weak self] in
            guard let self else { return }
            self.updateApprovalPolling()
            self.changed()
            if self.monitor.link == .connected, self.effectiveHumanControl != nil {
                Task {
                    await self.refreshBrowserHandoffs()
                    if self.monitor.sessions.contains(where: \.isActive) {
                        await self.refreshPendingApprovals()
                    } else {
                        self.approvals.sync(pendingApprovals: [])
                    }
                }
            } else if self.monitor.link != .connected {
                Task {
                    await self.browserApprovals.refreshHandoffs(using: nil)
                    self.approvals.sync(pendingApprovals: [])
                }
            }
        }
        self.panic.onChange = { [weak self] in self?.changed() }
        self.approvals.onChange = { [weak self] in self?.changed() }
        self.approvals.onRequest = { [weak self] in if self?.item != nil { self?.approvals.present() } }
        self.browserApprovals.onChange = { [weak self] in self?.changed() }
        self.sessionStart.onChange = { [weak self] in self?.changed() }
        self.sessionStart.onSessionStarted = { [weak self] in
            guard let self else { return }
            await self.monitor.refresh()
            if self.monitor.link == .connected {
                await self.refreshBrowserHandoffs()
                await self.refreshPendingApprovals()
            }
        }
        self.allowlist.onLimitsUpdated = { [weak self] in
            await self?.monitor.refresh()
        }
        HostedHumanControlRegistry.observe(socketPath: client.socketPath, owner: ObjectIdentifier(self)) { [weak self] in
            guard let self else { return }
            self.updateApprovalPolling()
            self.changed()
            Task {
                await self.monitor.refresh()
                if self.monitor.link == .connected {
                    await self.refreshBrowserHandoffs()
                    await self.refreshPendingApprovals()
                }
            }
        }
    }

    /// Shown when this app did not spawn the running daemon and therefore has no human control secret.
    public static let restartForBrowserApprovalsNote = "Restart Dracua daemon from this app for 1-click browser approvals."

    /// Empty when the authenticated human control channel is active; otherwise advises restarting the daemon from this app.
    public var statusNote: String {
        effectiveHumanControl == nil ? Self.restartForBrowserApprovalsNote : ""
    }

    public var badge: BadgeState {
        .derive(
            panic: panic.phase,
            approvals: approvals.pending.count + browserApprovals.waitingHandoffs.count,
            sessions: monitor.sessions
        )
    }

    public func refreshBrowserHandoffs() async {
        guard monitor.link == .connected else {
            await browserApprovals.refreshHandoffs(using: nil)
            return
        }
        await browserApprovals.refreshHandoffs(using: effectiveHumanControl)
    }

    /// Polls `human_list_approvals` and reconciles pending tickets in `ApprovalController`.
    public func refreshPendingApprovals() async {
        guard !isPollingApprovals else { return }
        isPollingApprovals = true
        defer { isPollingApprovals = false }
        guard monitor.link == .connected, let hc = effectiveHumanControl else {
            approvals.sync(pendingApprovals: [])
            return
        }
        if let list = try? await hc.listApprovals() {
            approvals.sync(pendingApprovals: list)
        }
    }

    public func clearActionFeedback() {
        guard actionFeedback != nil else { return }
        actionFeedback = nil
        changed()
    }

    public func stopSession(_ session: SessionSummary) async {
        guard let hc = effectiveHumanControl else { actionFeedback = Self.restartForBrowserApprovalsNote; changed(); return }
        do {
            _ = try await hc.stopSession(sessionId: session.sessionId)
            actionFeedback = "Stopped \(displaySafe(session.sessionLabel))."
            await monitor.refresh(); await refreshBrowserHandoffs(); await refreshPendingApprovals(); changed()
        } catch { actionFeedback = explain(error); changed() }
    }

    public func revealSession(_ session: SessionSummary) async {
        guard let hc = effectiveHumanControl else { actionFeedback = Self.restartForBrowserApprovalsNote; changed(); return }
        let who = NSUserName().trimmingCharacters(in: .whitespacesAndNewlines)
        do {
            let result = try await hc.reveal(sessionId: session.sessionId, windowId: nil, targetId: session.browsers?.first?.targetId, approvedBy: who.isEmpty ? "local_operator" : who)
            actionFeedback = result.revealed
                ? "Brought \(displaySafe(session.sessionLabel)) to the foreground."
                : "Requested foreground reveal for \(displaySafe(session.sessionLabel)), but could not confirm it is in front."
            await monitor.refresh(); changed()
        } catch { actionFeedback = explain(error); changed() }
    }

    public func takeOverSession(_ session: SessionSummary) async {
        guard let hc = effectiveHumanControl else { actionFeedback = Self.restartForBrowserApprovalsNote; changed(); return }
        do {
            _ = try await hc.takeover(sessionId: session.sessionId, reason: OverlayController.takeoverReason)
            actionFeedback = "Took over \(displaySafe(session.sessionLabel)); session is paused."
            await monitor.refresh(); await refreshPendingApprovals(); changed()
        } catch { actionFeedback = explain(error); changed() }
    }

    private func updateApprovalPolling() {
        let shouldPoll = item != nil && monitor.link == .connected && effectiveHumanControl != nil && monitor.sessions.contains(where: \.isActive)
        if shouldPoll {
            guard approvalTimer == nil else { return }
            approvalTimer = Timer.scheduledTimer(withTimeInterval: Self.approvalPollInterval, repeats: true) { [weak self] _ in
                MainActor.assumeIsolated { guard let self else { return }; Task { await self.refreshPendingApprovals() } }
            }
        } else { approvalTimer?.invalidate(); approvalTimer = nil }
    }

    public var healthText: String {
        switch monitor.link {
        case .unknown: "Checking the daemon"
        case .connected: monitor.reconnects == 0 ? "Daemon connected" : "Daemon connected again"
        case .offline(let why): hostProblem.map { "\(why) \($0)" } ?? why
        }
    }

    /// Active sessions first, followed by inactive sessions ordered from most recent to oldest.
    public var orderedSessions: [SessionSummary] {
        let indexed = monitor.sessions.enumerated()
        let active = indexed.filter { $0.element.isActive }.map(\.element)
        let inactive = indexed
            .filter { !$0.element.isActive }
            .sorted { lhs, rhs in
                if lhs.element.lastActivityMs != rhs.element.lastActivityMs {
                    return lhs.element.lastActivityMs > rhs.element.lastActivityMs
                }
                if lhs.element.createdAtMs != rhs.element.createdAtMs {
                    return lhs.element.createdAtMs > rhs.element.createdAtMs
                }
                return lhs.offset < rhs.offset
            }
            .map(\.element)
        return active + inactive
    }

    /// Sessions shown in the popover: all active sessions plus either all or the most recent `defaultEndedLimit` inactive sessions.
    public var visibleSessions: [SessionSummary] {
        let ordered = orderedSessions
        let active = ordered.filter(\.isActive)
        let inactive = ordered.filter { !$0.isActive }
        let shownInactive = showAllEnded ? inactive : Array(inactive.prefix(Self.defaultEndedLimit))
        return active + shownInactive
    }

    /// Number of ended sessions currently hidden by the collapsed history cap.
    public var hiddenEndedCount: Int {
        guard !showAllEnded else { return 0 }
        let inactiveCount = monitor.sessions.filter { !$0.isActive }.count
        return max(0, inactiveCount - Self.defaultEndedLimit)
    }

    /// The chosen session, or the first ordered one when the choice has gone.
    public var selected: SessionSummary? {
        monitor.sessions.first { $0.sessionId == selectedSessionId } ?? orderedSessions.first
    }

    /// Whether the currently selected session is hidden by the collapsed ended-sessions cap.
    public var isSelectedSessionHidden: Bool {
        guard let session = selected else { return false }
        return !visibleSessions.contains { $0.sessionId == session.sessionId }
    }

    public func select(sessionId: String) {
        guard monitor.sessions.contains(where: { $0.sessionId == sessionId }) else { return }
        selectedSessionId = sessionId
        changed()
    }

    public func toggleShowAllEnded() {
        showAllEnded.toggle()
        changed()
    }

    public static func sessionLine(_ s: SessionSummary) -> String {
        "\(displaySafe(s.sessionLabel))  \(displaySafe(s.state))  \(displaySafe(s.mode))\(s.backgroundOnly ? "  background only" : "")"
    }

    public static func sessionMetadataLine(_ s: SessionSummary) -> String {
        var parts = [displaySafe(s.state), displaySafe(s.mode)]
        if s.backgroundOnly { parts.append("background only") }
        if let browsers = s.browsers, !browsers.isEmpty {
            let visibleCount = browsers.filter { !$0.headless }.count
            let kind = visibleCount > 0 ? "\(visibleCount) visible" : "headless"
            parts.append("\(browsers.count) \(browsers.count == 1 ? "browser" : "browsers") (\(kind))")
        }
        if let allowApps = s.allowApps {
            parts.append("\(allowApps.count) \(allowApps.count == 1 ? "app" : "apps")")
        }
        return parts.joined(separator: " · ")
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
        updateApprovalPolling()
        changed()
    }

    public func uninstall() {
        HostedHumanControlRegistry.stopObserving(owner: ObjectIdentifier(self))
        approvalTimer?.invalidate()
        approvalTimer = nil
        sessionStart.dismissPanel()
        monitor.stopWatching()
        panic.disableShortcut()
        if let item { NSStatusBar.system.removeStatusItem(item) }
        item = nil
    }

    private func changed() {
        guard let button = item?.button else { return }
        button.image = badge.makeMenuBarImage()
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
        Task {
            await permissions.refresh()
            await schedules.refresh()
            await monitor.refresh()
            await refreshBrowserHandoffs()
            await refreshPendingApprovals()
        }
    }

    private var permissionLines: [String] {
        permissions.report.map { PermissionsController.rows(for: $0).map { "\($0.level == .good ? "✓" : "•") \($0.title): \($0.detail)" } } ?? [permissions.problem ?? "Checking"]
    }

    var summary: [String] {
        [
            healthText,
            panic.text,
            selected?.sessionId ?? "",
            showAllEnded ? "all" : "capped",
            "hidden-ended:\(hiddenEndedCount)",
            isSelectedSessionHidden ? "selected-hidden" : "selected-visible",
            effectiveHumanControl != nil ? "hc-on" : "hc-off",
            browserApprovals.lastError ?? "",
            actionFeedback ?? "",
            schedules.shouldDisplay ? "sched-on" : "sched-off",
        ]
            + browserApprovals.waitingHandoffs.map { "\($0.handoff.handoffId):\($0.handoff.status)" }
            + visibleSessions.map { Self.sessionLine($0) + "|" + Self.sessionMetadataLine($0) }
            + permissionLines
            + (schedules.shouldDisplay ? schedules.lines : [])
    }

    private func captureScrollOffsets() {
        if let sessionsScrollView {
            savedSessionsScrollY = max(0, sessionsScrollView.contentView.bounds.origin.y)
        }
        if let schedulesScrollView {
            savedSchedulesScrollY = max(0, schedulesScrollView.contentView.bounds.origin.y)
        }
    }

    private func applyScrollOffset(_ saved: inout CGFloat, to scrollView: NSScrollView?) {
        guard let scrollView, let doc = scrollView.documentView else {
            saved = 0
            return
        }
        let viewportHeight = scrollView.contentView.bounds.height > 0
            ? scrollView.contentView.bounds.height
            : scrollView.frame.height
        let maxY = max(0, doc.frame.height - viewportHeight)
        let clamped = min(max(0, saved), maxY)
        saved = clamped
        doc.scroll(NSPoint(x: 0, y: clamped))
        scrollView.contentView.scroll(to: NSPoint(x: 0, y: clamped))
        scrollView.reflectScrolledClipView(scrollView.contentView)
    }

    /// Builds the popover view hierarchy without touching `NSStatusBar` or presenting a live window.
    public func makePopoverContentView() -> NSView {
        captureScrollOffsets()
        let innerWidth = Self.popoverWidth - 24
        var views: [NSView] = [textLine("Dracua", bold: true), textLine(healthText)]
        views.append(ActionButton("Panic stop  \(panic.shortcutActive ? GlobalPanicController.shortcutText : "")") { [weak self] in Task { await self?.panic.panic() } })
        if panic.phase != .ready {
            views += [textLine(panic.text), ActionButton("Clear") { [weak self] in self?.panic.acknowledge() }]
        }
        let waiting = browserApprovals.waitingHandoffs
        if !waiting.isEmpty {
            views.append(textLine("Browser handoffs", bold: true))
            for entry in waiting {
                views.append(textLine(BrowserApprovalController.handoffHeadline(for: entry)))
                if let detail = BrowserApprovalController.handoffDetail(for: entry) {
                    views.append(textLine(detail))
                }
                weak var confirmButtonRef: NSButton?
                let confirmButton = ActionButton("Confirm & allow resume") { [weak self] in
                    guard let self else { return }
                    let origin = ClickOrigin.current(in: confirmButtonRef?.window, button: confirmButtonRef)
                    Task {
                        _ = await self.browserApprovals.confirmHandoff(
                            entry,
                            using: self.effectiveHumanControl,
                            origin: origin
                        )
                    }
                }
                confirmButtonRef = confirmButton
                views.append(confirmButton)
            }
        }
        if let err = browserApprovals.lastError {
            views.append(textLine(err))
            if browserApprovals.lastActionError != nil {
                views.append(ActionButton("Dismiss") { [weak self] in
                    self?.browserApprovals.clearError()
                })
            }
        }
        views.append(textLine("Sessions", bold: true))
        let startSessionButton = ActionButton(SessionStartController.startButtonTitle) { [weak self] in
            guard let self else { return }
            self.sessionStart.presentStartSessionPanel { [weak self] in
                self?.effectiveHumanControl
            }
        }
        startSessionButton.isEnabled = effectiveHumanControl != nil
        if effectiveHumanControl == nil {
            startSessionButton.toolTip = Self.restartForBrowserApprovalsNote
        }
        views.append(startSessionButton)
        let shown = visibleSessions
        let inactiveCount = monitor.sessions.filter { !$0.isActive }.count
        if shown.isEmpty {
            sessionsScrollView = nil
            savedSessionsScrollY = 0
            views.append(textLine("No sessions"))
        } else {
            let sessionsScroll = makeSessionsScrollView(sessions: shown, innerWidth: innerWidth)
            sessionsScrollView = sessionsScroll
            views.append(sessionsScroll)
            if inactiveCount > Self.defaultEndedLimit {
                let title = showAllEnded ? "Hide older ended" : "Show all \(inactiveCount) ended"
                views.append(ActionButton(title) { [weak self] in self?.toggleShowAllEnded() })
            }
        }
        if let feedback = actionFeedback {
            views.append(textLine(feedback))
            views.append(ActionButton("Dismiss") { [weak self] in self?.clearActionFeedback() })
        }
        if let session = selected {
            let selectedHidden = isSelectedSessionHidden
            if selectedHidden {
                views.append(textLine("Selected ended session (\(displaySafe(session.sessionLabel, limit: 48))) is hidden; expand ended sessions or pick a visible session for Limits…"))
            }
            let limitsButton = ActionButton("Limits…") { [weak self] in
                guard let self, !self.isSelectedSessionHidden else { return }
                self.allowlist.show(
                    session: session,
                    missingApps: self.permissions.report?.authorizedTargetsMissing,
                    using: { [weak self] in self?.effectiveHumanControl }
                )
            }
            limitsButton.isEnabled = !selectedHidden
            limitsButton.toolTip = selectedHidden
                ? "Expand ended sessions or select a visible session to view limits for \(displaySafe(session.sessionLabel))."
                : "View or edit limits for \(displaySafe(session.sessionLabel))."
            var actions: [NSView] = [limitsButton]
            if session.isActive {
                let takeOverButton = ActionButton("Take over") { [weak self] in
                    guard let self else { return }
                    Task { await self.takeOverSession(session) }
                }
                takeOverButton.isEnabled = effectiveHumanControl != nil
                takeOverButton.toolTip = effectiveHumanControl == nil
                    ? Self.restartForBrowserApprovalsNote
                    : "Pause \(displaySafe(session.sessionLabel)) and revoke its active views and grants."
                actions.append(takeOverButton)
                let approveProfileButton = ActionButton("Approve Chrome profile…") { [weak self] in
                    guard let self else { return }
                    self.browserApprovals.presentProfileApprovalPanel(for: session) { [weak self] in
                        self?.effectiveHumanControl
                    }
                }
                approveProfileButton.isEnabled = effectiveHumanControl != nil
                actions.append(approveProfileButton)
            }
            views.append(row(actions))
        }
        views.append(textLine("Permissions", bold: true))
        views += permissionLines.map { textLine($0) }
        if schedules.shouldDisplay {
            views.append(textLine("Schedules", bold: true))
            let schedulesScroll = makeSchedulesScrollView(lines: schedules.lines, innerWidth: innerWidth)
            schedulesScrollView = schedulesScroll
            views.append(schedulesScroll)
        } else {
            schedulesScrollView = nil
            savedSchedulesScrollY = 0
        }
        if !statusNote.isEmpty {
            views.append(textLine(statusNote))
        }
        views.append(row([ActionButton("Replay…") { [weak self] in self?.replay.chooseAndShow() }, ActionButton("Quit") { NSApp.terminate(nil) }]))
        let root = column(views, width: Self.popoverWidth)
        root.layoutSubtreeIfNeeded()
        root.frame = NSRect(origin: .zero, size: root.fittingSize)
        root.layoutSubtreeIfNeeded()
        applyScrollOffset(&savedSessionsScrollY, to: sessionsScrollView)
        applyScrollOffset(&savedSchedulesScrollY, to: schedulesScrollView)
        return root
    }

    private func makeSessionsScrollView(sessions: [SessionSummary], innerWidth: CGFloat) -> NSScrollView {
        let rowWidth = innerWidth - 16
        let hasHuman = effectiveHumanControl != nil
        let cards: [NSView] = sessions.map { s in
            let safeLabel = displaySafe(s.sessionLabel)
            let selectButton = ActionButton(safeLabel) { [weak self] in self?.select(sessionId: s.sessionId) }
            selectButton.identifier = NSUserInterfaceItemIdentifier("sessionSelectButton-\(s.sessionId)")
            selectButton.setButtonType(.radio); selectButton.state = s.sessionId == selected?.sessionId ? .on : .off
            selectButton.lineBreakMode = .byTruncatingMiddle; selectButton.usesSingleLineMode = true
            selectButton.toolTip = safeLabel; selectButton.setAccessibilityLabel(Self.sessionLine(s))
            selectButton.translatesAutoresizingMaskIntoConstraints = false
            selectButton.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
            selectButton.setContentHuggingPriority(.defaultLow, for: .horizontal)

            var topViews: [NSView] = [selectButton]
            if s.isActive {
                let hasBrowsers = !(s.browsers ?? []).isEmpty
                @MainActor func compactButton(_ title: String, id: String, enabled: Bool, tip: String, run: @escaping () -> Void) -> NSButton {
                    let b = ActionButton(title, run); b.identifier = NSUserInterfaceItemIdentifier(id)
                    b.controlSize = .small; b.isEnabled = enabled; b.toolTip = tip
                    b.setContentCompressionResistancePriority(.required, for: .horizontal)
                    b.setContentHuggingPriority(.required, for: .horizontal)
                    return b
                }
                let showTip = !hasHuman ? Self.restartForBrowserApprovalsNote : (hasBrowsers ? "Bring this session's browser window to the foreground." : "No browser target in this session to show in the foreground.")
                topViews.append(compactButton("Show", id: "sessionShowButton-\(s.sessionId)", enabled: hasHuman && hasBrowsers, tip: showTip) { [weak self] in Task { await self?.revealSession(s) } })
                topViews.append(compactButton("Stop", id: "sessionStopButton-\(s.sessionId)", enabled: hasHuman, tip: hasHuman ? "Stop \(safeLabel)." : Self.restartForBrowserApprovalsNote) { [weak self] in Task { await self?.stopSession(s) } })
            }

            let line1 = NSStackView(views: topViews)
            line1.orientation = .horizontal; line1.alignment = .centerY; line1.spacing = 6
            line1.translatesAutoresizingMaskIntoConstraints = false; line1.widthAnchor.constraint(equalToConstant: rowWidth).isActive = true

            let meta = Self.sessionMetadataLine(s)
            let line2 = NSTextField(labelWithString: meta)
            line2.identifier = NSUserInterfaceItemIdentifier("sessionMetaLine-\(s.sessionId)")
            line2.font = .systemFont(ofSize: NSFont.smallSystemFontSize); line2.textColor = .secondaryLabelColor
            line2.lineBreakMode = .byTruncatingTail; line2.usesSingleLineMode = true; line2.toolTip = meta
            line2.translatesAutoresizingMaskIntoConstraints = false; line2.widthAnchor.constraint(equalToConstant: rowWidth).isActive = true

            let card = NSStackView(views: [line1, line2])
            card.orientation = .vertical; card.alignment = .leading; card.spacing = 2
            card.translatesAutoresizingMaskIntoConstraints = false; card.widthAnchor.constraint(equalToConstant: rowWidth).isActive = true
            return card
        }

        let rowsStack = NSStackView(views: cards)
        rowsStack.orientation = .vertical
        rowsStack.alignment = .leading
        rowsStack.spacing = 6
        rowsStack.translatesAutoresizingMaskIntoConstraints = false

        let documentView = FlippedDocumentView(frame: .zero)
        documentView.translatesAutoresizingMaskIntoConstraints = false
        documentView.addSubview(rowsStack)
        NSLayoutConstraint.activate([
            rowsStack.topAnchor.constraint(equalTo: documentView.topAnchor),
            rowsStack.leadingAnchor.constraint(equalTo: documentView.leadingAnchor),
            rowsStack.trailingAnchor.constraint(equalTo: documentView.trailingAnchor),
            rowsStack.bottomAnchor.constraint(equalTo: documentView.bottomAnchor),
            documentView.widthAnchor.constraint(equalToConstant: rowWidth),
        ])
        documentView.layoutSubtreeIfNeeded()
        let contentHeight = max(documentView.fittingSize.height, rowsStack.fittingSize.height)
        documentView.translatesAutoresizingMaskIntoConstraints = true
        documentView.frame = NSRect(x: 0, y: 0, width: rowWidth, height: contentHeight)
        documentView.layoutSubtreeIfNeeded()

        let clampedHeight = min(contentHeight, Self.maxSessionsListHeight)
        let scrollView = NSScrollView(frame: NSRect(x: 0, y: 0, width: innerWidth, height: clampedHeight))
        scrollView.identifier = NSUserInterfaceItemIdentifier("sessionsScrollView")
        scrollView.drawsBackground = false
        scrollView.borderType = .noBorder
        scrollView.hasVerticalScroller = contentHeight > Self.maxSessionsListHeight
        scrollView.hasHorizontalScroller = false
        scrollView.autohidesScrollers = true
        scrollView.documentView = documentView
        documentView.scroll(.zero)
        scrollView.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            scrollView.widthAnchor.constraint(equalToConstant: innerWidth),
            scrollView.heightAnchor.constraint(equalToConstant: clampedHeight),
        ])
        return scrollView
    }

    private func makeSchedulesScrollView(lines: [String], innerWidth: CGFloat) -> NSScrollView {
        let rowWidth = innerWidth - 16
        let rowFields: [NSView] = lines.map { line in
            let field = textLine(line)
            field.preferredMaxLayoutWidth = rowWidth
            field.translatesAutoresizingMaskIntoConstraints = false
            field.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
            field.setContentHuggingPriority(.defaultLow, for: .horizontal)
            field.widthAnchor.constraint(equalToConstant: rowWidth).isActive = true
            return field
        }

        let rowsStack = NSStackView(views: rowFields)
        rowsStack.orientation = .vertical
        rowsStack.alignment = .leading
        rowsStack.spacing = 4
        rowsStack.translatesAutoresizingMaskIntoConstraints = false

        let documentView = FlippedDocumentView(frame: .zero)
        documentView.translatesAutoresizingMaskIntoConstraints = false
        documentView.addSubview(rowsStack)
        NSLayoutConstraint.activate([
            rowsStack.topAnchor.constraint(equalTo: documentView.topAnchor),
            rowsStack.leadingAnchor.constraint(equalTo: documentView.leadingAnchor),
            rowsStack.trailingAnchor.constraint(equalTo: documentView.trailingAnchor),
            rowsStack.bottomAnchor.constraint(equalTo: documentView.bottomAnchor),
            documentView.widthAnchor.constraint(equalToConstant: rowWidth),
        ])
        documentView.layoutSubtreeIfNeeded()
        let contentHeight = max(documentView.fittingSize.height, rowsStack.fittingSize.height)
        documentView.translatesAutoresizingMaskIntoConstraints = true
        documentView.frame = NSRect(x: 0, y: 0, width: rowWidth, height: contentHeight)
        documentView.layoutSubtreeIfNeeded()

        let clampedHeight = min(contentHeight, Self.maxSchedulesListHeight)
        let scrollView = NSScrollView(frame: NSRect(x: 0, y: 0, width: innerWidth, height: clampedHeight))
        scrollView.identifier = NSUserInterfaceItemIdentifier("schedulesScrollView")
        scrollView.drawsBackground = false
        scrollView.borderType = .noBorder
        scrollView.hasVerticalScroller = contentHeight > Self.maxSchedulesListHeight
        scrollView.hasHorizontalScroller = false
        scrollView.autohidesScrollers = true
        scrollView.documentView = documentView
        documentView.scroll(.zero)
        scrollView.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            scrollView.widthAnchor.constraint(equalToConstant: innerWidth),
            scrollView.heightAnchor.constraint(equalToConstant: clampedHeight),
        ])
        return scrollView
    }

    private func draw() {
        drawn = summary
        let holder = NSViewController()
        holder.view = makePopoverContentView()
        popover.value.contentViewController = holder
    }
}

/// Top-to-bottom document container for the bounded sessions `NSScrollView`.
@MainActor private final class FlippedDocumentView: NSView {
    override var isFlipped: Bool { true }
}

/// Builds its value on first use, so creating a controller in a test makes no window.
@MainActor private final class Lazy<Value> {
    private let make: () -> Value
    lazy var value = make()
    init(_ make: @escaping () -> Value) { self.make = make }
}

/// Weak holder breaking any retain cycle between default human-control adapters and `StatusItemController`.
@MainActor private final class WeakStatusBox {
    weak var owner: StatusItemController?
}
