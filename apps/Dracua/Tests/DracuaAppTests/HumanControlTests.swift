import AppKit
import Foundation
import Testing
@testable import DracuaAppCore

private actor FakeHumanControl: HumanControlChannel {
    var sessions: [SessionSummary]
    var handoffs: [HumanHandoffEntry]
    var approvals: [PendingApproval] = []
    var nextExpiresAtMs: UInt64
    private(set) var psCalls = 0
    private(set) var startCalls: [SessionManifest] = []
    private(set) var shutdownCalls = 0
    private(set) var stopCalls: [String] = []
    private(set) var updateLimitsCalls: [(sessionId: String, patch: SessionLimitsPatch)] = []
    private(set) var listApprovalsCalls = 0
    private(set) var decideApprovalCalls: [(id: String, approved: Bool, approvedBy: String)] = []
    private(set) var takeoverCalls: [(sessionId: String, reason: String?)] = []
    private(set) var revealCalls: [(sessionId: String, windowId: UInt64?, targetId: String?, approvedBy: String)] = []
    private(set) var confirmCalls: [(sessionId: String, handoffId: String, approvedBy: String)] = []
    private(set) var grantCalls: [(sessionId: String, profileName: String, domains: [String], allowVisible: Bool)] = []

    init(
        sessions: [SessionSummary] = [
            SessionSummary(
                sessionLabel: "demo",
                sessionId: "s-1",
                mode: "background",
                state: "active",
                backgroundOnly: true,
                createdAtMs: 100,
                lastActivityMs: 200
            )
        ],
        handoffs: [HumanHandoffEntry] = [],
        approvals: [PendingApproval] = [],
        nextExpiresAtMs: UInt64 = UInt64(Date().timeIntervalSince1970 * 1000) + BrowserApprovalController.defaultProfileGrantTtlMs
    ) {
        self.sessions = sessions
        self.handoffs = handoffs
        self.approvals = approvals
        self.nextExpiresAtMs = nextExpiresAtMs
    }

    func setApprovals(_ next: [PendingApproval]) { approvals = next }

    func ps() async throws -> [SessionSummary] {
        psCalls += 1
        return sessions
    }

    func start(_ manifest: SessionManifest) async throws -> StartedSession {
        startCalls.append(manifest)
        let s = SessionSummary(
            sessionLabel: manifest.label,
            sessionId: "s-started-\(sessions.count + 1)",
            mode: manifest.mode,
            state: "active",
            backgroundOnly: manifest.backgroundOnly,
            createdAtMs: 100,
            lastActivityMs: 100
        )
        sessions.append(s)
        return StartedSession(session: s, callerToken: "tok-started-\(sessions.count)")
    }

    func shutdown() async throws -> Bool {
        shutdownCalls += 1
        return true
    }

    func stopSession(sessionId: String) async throws -> StopResult {
        stopCalls.append(sessionId)
        if let i = sessions.firstIndex(where: { $0.sessionId == sessionId }) {
            let s = sessions[i]
            sessions[i] = SessionSummary(sessionLabel: s.sessionLabel, sessionId: s.sessionId, mode: s.mode, state: "ended", backgroundOnly: s.backgroundOnly, createdAtMs: s.createdAtMs, lastActivityMs: s.lastActivityMs + 1, allowApps: s.allowApps, maxActionsPerMinute: s.maxActionsPerMinute, maxStepsPerBatch: s.maxStepsPerBatch, idleTimeoutSeconds: s.idleTimeoutSeconds, allowDestructive: s.allowDestructive, browsers: [])
        }
        return StopResult(stopped: true, sessions: 1, tokens: 0, leases: 0, browsers: 0)
    }

    func updateLimits(sessionId: String, patch: SessionLimitsPatch) async throws -> SessionSummary {
        updateLimitsCalls.append((sessionId, patch))
        guard let i = sessions.firstIndex(where: { $0.sessionId == sessionId }) else {
            throw DaemonError.refused(code: "unknown_session", message: "No session", hint: "Check session id")
        }
        let s = sessions[i]
        let updated = SessionSummary(sessionLabel: s.sessionLabel, sessionId: s.sessionId, mode: s.mode, state: s.state, backgroundOnly: s.backgroundOnly, createdAtMs: s.createdAtMs, lastActivityMs: s.lastActivityMs, allowApps: patch.allowApps ?? s.allowApps, maxActionsPerMinute: patch.maxActionsPerMinute ?? s.maxActionsPerMinute, maxStepsPerBatch: patch.maxStepsPerBatch ?? s.maxStepsPerBatch, idleTimeoutSeconds: patch.idleTimeoutSeconds ?? s.idleTimeoutSeconds, allowDestructive: patch.allowDestructive ?? s.allowDestructive, browsers: s.browsers)
        sessions[i] = updated
        return updated
    }

    func listApprovals() async throws -> [PendingApproval] { listApprovalsCalls += 1; return approvals }

    func decideApproval(approvalRequestId: String, approved: Bool, allowedDomains: [String]?, ttlMs: UInt64?, allowVisible: Bool?, approvedBy: String) async throws -> HumanApprovalDecision {
        decideApprovalCalls.append((approvalRequestId, approved, approvedBy))
        let kind = approvals.first(where: { $0.approvalRequestId == approvalRequestId })?.kind ?? .foreground
        approvals.removeAll { $0.approvalRequestId == approvalRequestId }
        return HumanApprovalDecision(approvalRequestId: approvalRequestId, sessionId: "s-1", kind: kind, approved: approved)
    }

    func takeover(sessionId: String, reason: String?) async throws -> HumanTakeoverResult {
        takeoverCalls.append((sessionId, reason))
        return HumanTakeoverResult(sessionId: sessionId, sessionLabel: "demo", paused: true, revokedViews: 2, revokedForegroundGrants: 1, clearedPendingApprovals: 1)
    }

    func reveal(sessionId: String, windowId: UInt64?, targetId: String?, approvedBy: String) async throws -> HumanRevealResult {
        revealCalls.append((sessionId, windowId, targetId, approvedBy))
        return HumanRevealResult(kind: "browser", sessionId: sessionId, revealed: true, windowId: windowId, browser: nil, urls: ["https://example.com"])
    }

    func listHandoffs() async throws -> [HumanHandoffEntry] { handoffs }

    func confirmHandoff(sessionId: String, handoffId: String, approvedBy: String) async throws -> BrowserHandoff {
        confirmCalls.append((sessionId, handoffId, approvedBy))
        guard let idx = handoffs.firstIndex(where: { $0.handoff.handoffId == handoffId }) else {
            throw DaemonError.refused(code: "user_interference", message: "No handoff", hint: "Wait")
        }
        let h = handoffs[idx].handoff
        let updated = BrowserHandoff(
            handoffId: h.handoffId,
            sessionId: h.sessionId,
            targetId: h.targetId,
            tabId: h.tabId,
            reason: h.reason,
            message: h.message,
            url: h.url,
            status: "confirmed_ready_to_resume",
            humanConfirmed: true,
            startedAtMs: h.startedAtMs,
            confirmedAtMs: 500
        )
        handoffs[idx] = HumanHandoffEntry(sessionLabel: handoffs[idx].sessionLabel, handoff: updated)
        return updated
    }

    func grantPersistentProfile(
        sessionId: String,
        profileName: String,
        allowedDomains: [String],
        allowVisible: Bool,
        ttlMs: UInt64?,
        approvedBy: String
    ) async throws -> ProfileGrantReceipt {
        grantCalls.append((sessionId, profileName, allowedDomains, allowVisible))
        return ProfileGrantReceipt(
            grantId: "pg1.\(sessionId).\(grantCalls.count)",
            sessionId: sessionId,
            profileName: profileName,
            allowedDomains: allowedDomains,
            allowVisible: allowVisible,
            expiresAtMs: nextExpiresAtMs
        )
    }
}

@Suite @MainActor struct HumanControlTests {
    private let validToken = String(repeating: "0a", count: 32)

    @Test func humanControlClientRoundTripsOverLocalOwnerOnlyUnixSocket() async throws {
        let token = validToken
        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path) { request in
                guard request["human_token"] as? String == token else {
                    return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"error\":{\"code\":\"unauthorized_caller\",\"message\":\"Bad token\",\"hint\":{\"recommended_action\":\"abort\",\"reason\":\"Invalid token\"},\"failure_stage\":\"policy\"}}"
                }
                let params = request["params"] as? [String: Any]
                switch request["method"] as? String {
                case "human_ps":
                    return ok(request, "[{\"session_label\":\"demo\",\"session_id\":\"s-1\",\"mode\":\"background\",\"state\":\"active\",\"background_only\":true,\"created_at_ms\":100,\"last_activity_ms\":200}]")
                case "human_start":
                    return ok(request, "{\"session\":{\"session_label\":\"started\",\"session_id\":\"s-2\",\"mode\":\"background\",\"state\":\"active\",\"background_only\":true,\"created_at_ms\":100,\"last_activity_ms\":100},\"caller_token\":\"tok-2\"}")
                case "human_shutdown":
                    return ok(request, "{\"shutdown\":true}")
                case "human_list_handoffs":
                    return ok(request, "[{\"session_label\":\"demo\",\"handoff\":{\"handoff_id\":\"ho1.s-1.1\",\"session_id\":\"s-1\",\"target_id\":\"cdp_1\",\"reason\":\"login\",\"message\":\"Complete SSO\",\"url\":\"https://example.com/login\",\"status\":\"waiting_for_human\",\"human_confirmed\":false,\"started_at_ms\":100}}]")
                case "human_confirm_handoff":
                    guard params?["source"] as? String == "menu_bar",
                          params?["session_id"] as? String == "s-1",
                          params?["handoff_id"] as? String == "ho1.s-1.1"
                    else { return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"bad params\"}" }
                    return ok(request, "{\"handoff_id\":\"ho1.s-1.1\",\"session_id\":\"s-1\",\"target_id\":\"cdp_1\",\"reason\":\"login\",\"message\":\"Complete SSO\",\"url\":\"https://example.com/login\",\"status\":\"confirmed_ready_to_resume\",\"human_confirmed\":true,\"started_at_ms\":100,\"confirmed_at_ms\":200}")
                case "human_grant_persistent_profile":
                    guard params?["source"] as? String == "menu_bar",
                          params?["session_id"] as? String == "s-1",
                          params?["profile_name"] as? String == "work",
                          params?["allow_visible"] as? Bool == true
                    else { return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"bad params\"}" }
                    return ok(request, "{\"grant_id\":\"pg1.s-1.1\",\"session_id\":\"s-1\",\"profile_name\":\"work\",\"allowed_domains\":[\"example.com\",\"*.app.example.com\"],\"allow_visible\":true,\"expires_at_ms\":120000}")
                default:
                    return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"unknown human control method\"}"
                }
            }
            defer { daemon.stop() }

            let hc = HumanControlClient(socketPath: path, humanToken: token)
            #expect(!"\(hc)".contains(token) && !String(reflecting: hc).contains(token))

            let handoffs = try await hc.listHandoffs()
            #expect(handoffs.count == 1)
            #expect(handoffs[0].sessionLabel == "demo")
            #expect(handoffs[0].handoff.handoffId == "ho1.s-1.1")
            #expect(handoffs[0].isWaitingForHuman)

            let listed = try await hc.ps()
            #expect(listed.count == 1 && listed[0].sessionId == "s-1")

            let started = try await hc.start(SessionManifest(label: "started", allowApps: ["com.apple.TextEdit"]))
            #expect(started.session.sessionLabel == "started" && started.callerToken == "tok-2")

            let shut = try await hc.shutdown()
            #expect(shut)
            #expect(hc.requestShutdown(timeoutMs: 1_000))

            let confirmed = try await hc.confirmHandoff(sessionId: "s-1", handoffId: "ho1.s-1.1", approvedBy: "george")
            #expect(confirmed.status == "confirmed_ready_to_resume" && confirmed.humanConfirmed)

            let receipt = try await hc.grantPersistentProfile(
                sessionId: "s-1",
                profileName: "work",
                allowedDomains: ["example.com", "*.app.example.com"],
                allowVisible: true,
                ttlMs: 60_000,
                approvedBy: "george"
            )
            #expect(receipt.grantId == "pg1.s-1.1")
            #expect(receipt.allowedDomains == ["example.com", "*.app.example.com"])
            #expect(receipt.allowVisible)

            // Wrong token fails closed with refused unauthorized_caller.
            let wrong = HumanControlClient(socketPath: path, humanToken: "bad-token")
            await #expect(throws: DaemonError.refused(code: "unauthorized_caller", message: "Bad token", hint: "Invalid token")) {
                try await wrong.listHandoffs()
            }
        }
    }

    @Test func humanControlClientRefusesWorldReadableSocket() async throws {
        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path, mode: 0o666) { ok($0, "[]") }
            defer { daemon.stop() }
            let hc = HumanControlClient(socketPath: path, humanToken: validToken)
            await #expect(throws: DaemonError.offline("The daemon's socket is not private to you, so the app did not use it.")) {
                try await hc.listHandoffs()
            }
            #expect(daemon.lines.isEmpty)
        }
    }

    @Test func syntheticClicksCannotConfirmHandoffOrApproveProfileWhileHumanClicksSucceedAndUpdateBadge() async throws {
        let entry = HumanHandoffEntry(
            sessionLabel: "demo",
            handoff: BrowserHandoff(
                handoffId: "ho1.s-1.1",
                sessionId: "s-1",
                targetId: "cdp_1",
                reason: "two_factor",
                message: "Enter code [redacted]",
                url: "https://example.com/2fa",
                status: "waiting_for_human"
            )
        )
        let fakeChannel = FakeHumanControl(handoffs: [entry])
        let humanClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 0.1, inApprovalPanel: true)
        let syntheticPidClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 4242, ageSeconds: 0.1, inApprovalPanel: true)
        let axClick = ClickOrigin(isMouseOrKeyboard: false, sourceProcess: 0, ageSeconds: 0.1, inApprovalPanel: true)
        let outsideClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 0.1, inApprovalPanel: false)
        let staleClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 3.0, inApprovalPanel: true)

        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path, answer: answerLikeTheDaemon)
            defer { daemon.stop() }

            let status = StatusItemController(
                client: client(path),
                panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer }
            )
            // When humanControl is nil, statusNote tells the user honestly to restart the daemon from this app.
            #expect(status.statusNote == StatusItemController.restartForBrowserApprovalsNote)

            // Attach humanControl and refresh sessions + handoffs; statusNote clears completely.
            status.humanControl = fakeChannel
            #expect(status.statusNote.isEmpty)
            await status.monitor.refresh()
            await status.refreshBrowserHandoffs()
            #expect(status.badge == .approvalPending(1))
            #expect(status.browserApprovals.waitingHandoffs.count == 1)

            // Popover renders waiting handoff + Confirm button + Approve Chrome profile button.
            let popoverRoot = status.makePopoverContentView()
            let popoverButtons = collectViews(in: popoverRoot).compactMap { $0 as? NSButton }
            #expect(popoverButtons.contains { $0.title == "Confirm & allow resume" })
            #expect(popoverButtons.contains { $0.title == "Approve Chrome profile…" && $0.isEnabled })
            #expect(BrowserApprovalController.panelStyle.hiddenFromScreenSharing)

            // Synthetic and non-human clicks MUST fail closed for both handoff confirmation and profile approval.
            for badOrigin in [syntheticPidClick, axClick, outsideClick, staleClick] {
                let confirmed = await status.browserApprovals.confirmHandoff(
                    entry, using: fakeChannel, origin: badOrigin, approvedBy: "george"
                )
                #expect(!confirmed)
                let minted = await status.browserApprovals.approvePersistentProfile(
                    sessionId: "s-1",
                    profileName: "work",
                    domainsText: "example.com, *.app.example.com",
                    allowVisible: true,
                    using: fakeChannel,
                    origin: badOrigin,
                    approvedBy: "george"
                )
                #expect(minted == nil)
            }
            #expect(await fakeChannel.confirmCalls.isEmpty)
            #expect(await fakeChannel.grantCalls.isEmpty)
            #expect(status.badge == .approvalPending(1))
            #expect(status.browserApprovals.lastGrantReceipt == nil)

            // Genuine human click confirms the handoff and clears .approvalPending -> .active(1).
            let okConfirm = await status.browserApprovals.confirmHandoff(
                entry, using: fakeChannel, origin: humanClick, approvedBy: "george"
            )
            #expect(okConfirm)
            #expect(status.browserApprovals.waitingHandoffs.isEmpty)
            #expect(status.badge == .active(1))
            #expect(await fakeChannel.confirmCalls.count == 1)

            // Genuine human click mints a persistent ProfileGrant and exposes the grant_id.
            let receipt = await status.browserApprovals.approvePersistentProfile(
                sessionId: "s-1",
                profileName: "work",
                domainsText: "example.com, *.app.example.com",
                allowVisible: true,
                using: fakeChannel,
                origin: humanClick,
                approvedBy: "george"
            )
            #expect(receipt?.grantId == "pg1.s-1.1")
            #expect(status.browserApprovals.lastGrantReceipt?.grantId == "pg1.s-1.1")
            #expect(await fakeChannel.grantCalls.count == 1)
        }
    }

    @Test func clickOriginRequiresHardwareMouseClickInsideSpecificApprovalButtonBounds() throws {
        let app = NSApplication.shared
        app.setActivationPolicy(.prohibited)

        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 320, height: 160),
            styleMask: [.borderless],
            backing: .buffered,
            defer: false
        )
        let root = NSView(frame: NSRect(x: 0, y: 0, width: 320, height: 160))
        let approveButton = NSButton(title: BrowserApprovalController.approveProfileButtonTitle, target: nil, action: nil)
        approveButton.frame = NSRect(x: 20, y: 20, width: 120, height: 32)
        let closeButton = NSButton(title: "Close", target: nil, action: nil)
        closeButton.frame = NSRect(x: 160, y: 20, width: 100, height: 32)
        let confirmButton = NSButton(title: "Confirm & allow resume", target: nil, action: nil)
        confirmButton.frame = NSRect(x: 20, y: 80, width: 180, height: 32)
        let limitsButton = NSButton(title: "Limits…", target: nil, action: nil)
        limitsButton.frame = NSRect(x: 220, y: 80, width: 80, height: 32)
        root.addSubview(approveButton)
        root.addSubview(closeButton)
        root.addSubview(confirmButton)
        root.addSubview(limitsButton)
        window.contentView = root
        root.layoutSubtreeIfNeeded()

        let now: TimeInterval = 500.0
        let winNum = window.windowNumber

        func withSourcePid(_ base: NSEvent?, pid: Int64) throws -> NSEvent {
            let ev = try #require(base)
            let cg = try #require(ev.cgEvent?.copy())
            cg.setIntegerValueField(.eventSourceUnixProcessID, value: pid)
            return try #require(NSEvent(cgEvent: cg))
        }

        let insideApprove = try withSourcePid(NSEvent.mouseEvent(
            with: .leftMouseUp,
            location: NSPoint(x: 80, y: 36),
            modifierFlags: [],
            timestamp: now - 0.05,
            windowNumber: winNum,
            context: nil,
            eventNumber: 1,
            clickCount: 1,
            pressure: 1.0
        ), pid: 0)

        let insideClose = try withSourcePid(NSEvent.mouseEvent(
            with: .leftMouseUp,
            location: NSPoint(x: 210, y: 36),
            modifierFlags: [],
            timestamp: now - 0.05,
            windowNumber: winNum,
            context: nil,
            eventNumber: 2,
            clickCount: 1,
            pressure: 1.0
        ), pid: 0)

        let emptyPanelPoint = try withSourcePid(NSEvent.mouseEvent(
            with: .leftMouseUp,
            location: NSPoint(x: 10, y: 145),
            modifierFlags: [],
            timestamp: now - 0.05,
            windowNumber: winNum,
            context: nil,
            eventNumber: 3,
            clickCount: 1,
            pressure: 1.0
        ), pid: 0)

        let keyEvent = try withSourcePid(NSEvent.keyEvent(
            with: .keyDown,
            location: NSPoint(x: 80, y: 36),
            modifierFlags: [],
            timestamp: now - 0.05,
            windowNumber: winNum,
            context: nil,
            characters: " ",
            charactersIgnoringModifiers: " ",
            isARepeat: false,
            keyCode: 49
        ), pid: 0)

        let syntheticInsideApprove = try withSourcePid(NSEvent.mouseEvent(
            with: .leftMouseUp,
            location: NSPoint(x: 80, y: 36),
            modifierFlags: [],
            timestamp: now - 0.05,
            windowNumber: winNum,
            context: nil,
            eventNumber: 4,
            clickCount: 1,
            pressure: 1.0
        ), pid: 4242)

        let staleInsideApprove = try withSourcePid(NSEvent.mouseEvent(
            with: .leftMouseUp,
            location: NSPoint(x: 80, y: 36),
            modifierFlags: [],
            timestamp: now - 2.0,
            windowNumber: winNum,
            context: nil,
            eventNumber: 5,
            clickCount: 1,
            pressure: 1.0
        ), pid: 0)

        // 1. Direct hardware click inside approveButton succeeds.
        let okOrigin = ClickOrigin.evaluate(event: insideApprove, in: window, button: approveButton, nowUptime: now)
        #expect(okOrigin.inApprovalPanel)
        #expect(okOrigin.inApprovalButton)
        #expect(okOrigin.isHuman)

        // 2. Hardware click on another button or empty area in the SAME panel MUST fail.
        let siblingOrigin = ClickOrigin.evaluate(event: insideClose, in: window, button: approveButton, nowUptime: now)
        #expect(siblingOrigin.inApprovalPanel)
        #expect(!siblingOrigin.inApprovalButton)
        #expect(!siblingOrigin.isHuman)

        let emptyOrigin = ClickOrigin.evaluate(event: emptyPanelPoint, in: window, button: approveButton, nowUptime: now)
        #expect(emptyOrigin.inApprovalPanel)
        #expect(!emptyOrigin.inApprovalButton)
        #expect(!emptyOrigin.isHuman)

        // 3. Hardware keystroke in the panel MUST NOT approve even within 1 second.
        let keyOrigin = ClickOrigin.evaluate(event: keyEvent, in: window, button: approveButton, nowUptime: now)
        #expect(!keyOrigin.isHuman)

        // 4. Synthetic PID click or stale click inside approveButton MUST fail.
        #expect(!ClickOrigin.evaluate(event: syntheticInsideApprove, in: window, button: approveButton, nowUptime: now).isHuman)
        #expect(!ClickOrigin.evaluate(event: staleInsideApprove, in: window, button: approveButton, nowUptime: now).isHuman)

        // 5. Hidden or disabled button MUST fail even when coordinates match.
        approveButton.isEnabled = false
        #expect(!ClickOrigin.evaluate(event: insideApprove, in: window, button: approveButton, nowUptime: now).isHuman)
        approveButton.isEnabled = true
        approveButton.isHidden = true
        #expect(!ClickOrigin.evaluate(event: insideApprove, in: window, button: approveButton, nowUptime: now).isHuman)
        approveButton.isHidden = false

        // 6. Window-only fallback (popover confirm path) accepts direct click on "Confirm & allow resume"
        //    and rejects clicks on sibling buttons (e.g. "Limits…") or keystrokes.
        let insideConfirm = try withSourcePid(NSEvent.mouseEvent(
            with: .leftMouseUp,
            location: NSPoint(x: 90, y: 96),
            modifierFlags: [],
            timestamp: now - 0.05,
            windowNumber: winNum,
            context: nil,
            eventNumber: 6,
            clickCount: 1,
            pressure: 1.0
        ), pid: 0)

        let insideLimits = try withSourcePid(NSEvent.mouseEvent(
            with: .leftMouseUp,
            location: NSPoint(x: 260, y: 96),
            modifierFlags: [],
            timestamp: now - 0.05,
            windowNumber: winNum,
            context: nil,
            eventNumber: 7,
            clickCount: 1,
            pressure: 1.0
        ), pid: 0)

        #expect(ClickOrigin.evaluate(event: insideConfirm, in: window, button: nil, nowUptime: now).isHuman)
        #expect(!ClickOrigin.evaluate(event: insideLimits, in: window, button: nil, nowUptime: now).isHuman)
        #expect(!ClickOrigin.evaluate(event: keyEvent, in: window, button: nil, nowUptime: now).isHuman)
    }

    @Test func handoffConfirmationErrorSurvivesRefreshTickUntilClearedOrConfirmed() async throws {
        let entry = HumanHandoffEntry(
            sessionLabel: "demo",
            handoff: BrowserHandoff(
                handoffId: "ho1.s-1.1",
                sessionId: "s-1",
                targetId: "cdp_1",
                reason: "login",
                message: "Sign in",
                url: "https://example.com/login",
                status: "waiting_for_human"
            )
        )
        let fakeChannel = FakeHumanControl(handoffs: [entry])
        let syntheticClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 4242, ageSeconds: 0.1, inApprovalPanel: true)
        let humanClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 0.1, inApprovalPanel: true)

        let controller = BrowserApprovalController()
        await controller.refreshHandoffs(using: fakeChannel)
        let okSynthetic = await controller.confirmHandoff(entry, using: fakeChannel, origin: syntheticClick, approvedBy: "george")
        #expect(!okSynthetic)
        #expect(controller.lastError == "Handoff confirmation requires a direct click.")

        // Simulate the 2-second refresh tick returning the same waiting handoff list.
        await controller.refreshHandoffs(using: fakeChannel)
        #expect(controller.lastError == "Handoff confirmation requires a direct click.")

        // Popover still displays the preserved confirmation error alongside a Dismiss action.
        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path, answer: answerLikeTheDaemon)
            defer { daemon.stop() }
            let status = StatusItemController(
                client: client(path),
                panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer },
                humanControl: fakeChannel
            )
            await status.monitor.refresh()
            await status.refreshBrowserHandoffs()
            let rejected = await status.browserApprovals.confirmHandoff(
                entry, using: fakeChannel, origin: syntheticClick, approvedBy: "george"
            )
            #expect(!rejected)
            await status.refreshBrowserHandoffs()
            #expect(status.browserApprovals.lastError == "Handoff confirmation requires a direct click.")
            let popoverViews = collectViews(in: status.makePopoverContentView())
            let labels = popoverViews.compactMap { ($0 as? NSTextField)?.stringValue }
            let buttons = popoverViews.compactMap { ($0 as? NSButton)?.title }
            #expect(labels.contains("Handoff confirmation requires a direct click."))
            #expect(buttons.contains("Dismiss"))
            status.browserApprovals.clearError()
            #expect(status.browserApprovals.lastError == nil)
        }

        // Genuine confirmation clears the preserved error.
        let okHuman = await controller.confirmHandoff(entry, using: fakeChannel, origin: humanClick, approvedBy: "george")
        #expect(okHuman)
        #expect(controller.lastError == nil)
    }

    @Test func profileApprovalGuardsDuplicateGrantsAndShowsExpiryWording() async throws {
        final class TestClock: @unchecked Sendable {
            private let lock = NSLock()
            private var value: UInt64
            init(_ start: UInt64) { value = start }
            func now() -> UInt64 { lock.withLock { value } }
            func set(_ next: UInt64) { lock.withLock { value = next } }
        }
        let clock = TestClock(100_000)
        let fakeChannel = FakeHumanControl(nextExpiresAtMs: 100_000 + BrowserApprovalController.defaultProfileGrantTtlMs)
        let humanClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 0.1, inApprovalPanel: true)
        let controller = BrowserApprovalController(wallClock: { clock.now() })

        // Panel button title explicitly names the expiry window instead of "Approve once".
        #expect(BrowserApprovalController.approveProfileButtonTitle == "Approve for 30 min")
        #expect(BrowserApprovalController.approveProfileButtonTitle != "Approve once")
        let sampleSession = SessionSummary(
            sessionLabel: "demo",
            sessionId: "s-1",
            mode: "background",
            state: "active",
            backgroundOnly: true,
            createdAtMs: 100,
            lastActivityMs: 100
        )
        let panelView = controller.makeProfileApprovalContentView(for: sampleSession, using: { fakeChannel })
        let panelButtons = collectViews(in: panelView).compactMap { $0 as? NSButton }
        #expect(panelButtons.contains { $0.title == "Approve for 30 min" })
        #expect(!panelButtons.contains { $0.title == "Approve once" })

        let first = await controller.approvePersistentProfile(
            sessionId: "s-1",
            profileName: "work",
            domainsText: "example.com",
            allowVisible: false,
            using: fakeChannel,
            origin: humanClick,
            approvedBy: "george"
        )
        #expect(first != nil)

        // Second identical click while grant is active must not mint a duplicate grant.
        let duplicate = await controller.approvePersistentProfile(
            sessionId: "s-1",
            profileName: "work",
            domainsText: "EXAMPLE.COM",
            allowVisible: false,
            using: fakeChannel,
            origin: humanClick,
            approvedBy: "george"
        )
        #expect(duplicate == nil)
        #expect(controller.lastError?.contains("already has an active grant") == true)
        #expect(await fakeChannel.grantCalls.count == 1)

        // A different profile name is still allowed immediately.
        let other = await controller.approvePersistentProfile(
            sessionId: "s-1",
            profileName: "personal",
            domainsText: "example.com",
            allowVisible: false,
            using: fakeChannel,
            origin: humanClick,
            approvedBy: "george"
        )
        #expect(other != nil)
        #expect(await fakeChannel.grantCalls.count == 2)

        // Once the grant expires, renewing the original profile succeeds.
        clock.set(100_000 + BrowserApprovalController.defaultProfileGrantTtlMs + 1)
        let renewed = await controller.approvePersistentProfile(
            sessionId: "s-1",
            profileName: "work",
            domainsText: "example.com",
            allowVisible: false,
            using: fakeChannel,
            origin: humanClick,
            approvedBy: "george"
        )
        #expect(renewed != nil)
        #expect(await fakeChannel.grantCalls.count == 3)
    }

    @Test func defaultHumanSocketPathDerivesPerSocketFilenameWithoutDirectoryCollision() {
        #expect(DaemonClient.defaultHumanSocketPath(for: "/tmp/dracua.sock") == "/tmp/dracua-human.sock")
        #expect(DaemonClient.defaultHumanSocketPath(for: "/tmp/work-a.sock") == "/tmp/work-a-human.sock")
        #expect(DaemonClient.defaultHumanSocketPath(for: "/tmp/work-b.sock") == "/tmp/work-b-human.sock")
        #expect(DaemonClient.defaultHumanSocketPath(for: "/tmp/work-a.sock") != DaemonClient.defaultHumanSocketPath(for: "/tmp/work-b.sock"))
        #expect(DaemonClient.defaultHumanSocketPath(for: "/tmp/custom") == "/tmp/custom-human.sock")
        #expect(DaemonClient.defaultHumanSocketPath(for: "/tmp/.sock") == "/tmp/.sock-human.sock")
        #expect(DaemonClient.defaultHumanSocketPath(for: "dracua.sock") == "dracua-human.sock")
        #expect(DaemonClient.defaultHumanSocketPath(for: "/dracua.sock") == "/dracua-human.sock")
    }

    @Test func statusItemControllerUsesHumanPsWhenOwnedAndFallsBackToDaemonClientPsWhenReusing() async throws {
        try await withSocketPath { mainPath in
            // Main socket refuses unauthenticated ps (as when operator auth is enabled).
            let lockedDaemon = try FakeDaemon(path: mainPath) { request in
                if request["method"] as? String == "ps" {
                    return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"error\":{\"code\":\"unauthorized_caller\",\"message\":\"Operator auth required\",\"hint\":{\"recommended_action\":\"abort\",\"reason\":\"Use human_ps\"},\"failure_stage\":\"policy\"}}"
                }
                return answerLikeTheDaemon(request)
            }
            defer { lockedDaemon.stop() }

            let fakeChannel = FakeHumanControl()
            let ownedStatus = StatusItemController(
                client: client(mainPath),
                panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer },
                humanControl: fakeChannel
            )
            await ownedStatus.monitor.refresh()
            #expect(ownedStatus.monitor.link == .connected)
            #expect(ownedStatus.monitor.sessions.count == 1)
            #expect(await fakeChannel.psCalls == 1)
            #expect(lockedDaemon.lines.isEmpty)
        }

        try await withSocketPath { reusePath in
            // Reused external daemon (humanControl == nil) falls back to DaemonClient.ps().
            let extDaemon = try FakeDaemon(path: reusePath, answer: answerLikeTheDaemon)
            defer { extDaemon.stop() }

            let reusedStatus = StatusItemController(
                client: client(reusePath),
                panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer },
                humanControl: nil
            )
            await reusedStatus.monitor.refresh()
            #expect(reusedStatus.monitor.link == .connected)
            #expect(reusedStatus.monitor.sessions.count == 1)
            #expect(extDaemon.lines.contains { $0.contains("\"method\":\"ps\"") })
        }
    }

    @Test func popoverExposesEnabledStartSessionButtonWhenHumanControlIsActive() async throws {
        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path, answer: answerLikeTheDaemon)
            defer { daemon.stop() }
            let status = StatusItemController(
                client: client(path),
                panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer },
                humanControl: nil
            )
            let disabledButtons = collectViews(in: status.makePopoverContentView()).compactMap { $0 as? NSButton }
            #expect(disabledButtons.contains { $0.title == "Start session…" && !$0.isEnabled })

            status.humanControl = FakeHumanControl()
            let enabledButtons = collectViews(in: status.makePopoverContentView()).compactMap { $0 as? NSButton }
            #expect(enabledButtons.contains { $0.title == "Start session…" && $0.isEnabled })
        }
    }

    @Test func sessionStartControllerRejectsNonHumanClicksAndInvalidInputsAndWipesOneTimeTokenOnClose() async throws {
        final class FakePasteboard: PasteboardWriter, @unchecked Sendable {
            private let lock = NSLock()
            private var values: [String] = []
            var copied: [String] { lock.withLock { values } }
            @MainActor func copyString(_ value: String) { lock.withLock { values.append(value) } }
        }

        let pasteboard = FakePasteboard()
        let controller = SessionStartController(pasteboard: pasteboard)
        let fakeChannel = FakeHumanControl(sessions: [])
        let humanClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 0.05, inApprovalPanel: true, inApprovalButton: true)
        let syntheticPidClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 9999, ageSeconds: 0.05, inApprovalPanel: true, inApprovalButton: true)
        let axClick = ClickOrigin(isMouseOrKeyboard: false, sourceProcess: 0, ageSeconds: 0.05, inApprovalPanel: true, inApprovalButton: true)
        let wrongButtonClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 0.05, inApprovalPanel: true, inApprovalButton: false)
        let staleClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 2.5, inApprovalPanel: true, inApprovalButton: true)

        #expect(SessionStartController.panelStyle.hiddenFromScreenSharing)

        // 1. All non-human clicks are rejected with zero daemon calls.
        for badOrigin in [syntheticPidClick, axClick, wrongButtonClick, staleClick] {
            let res = await controller.startSession(
                label: "demo",
                allowAppsText: "com.apple.TextEdit",
                backgroundOnly: true,
                using: fakeChannel,
                origin: badOrigin
            )
            #expect(res == nil)
            #expect(controller.lastError == "Starting a session requires a direct click.")
        }

        // 2. Empty label and empty allowlist are rejected cleanly before calling the daemon.
        let emptyLabel = await controller.startSession(
            label: "   ",
            allowAppsText: "com.apple.TextEdit",
            backgroundOnly: true,
            using: fakeChannel,
            origin: humanClick
        )
        #expect(emptyLabel == nil)
        #expect(controller.lastError == "Enter a session label.")

        let emptyAllow = await controller.startSession(
            label: "demo",
            allowAppsText: " , \n  ",
            backgroundOnly: true,
            using: fakeChannel,
            origin: humanClick
        )
        #expect(emptyAllow == nil)
        #expect(controller.lastError == "Enter at least one allowed app bundle ID.")
        #expect(await fakeChannel.startCalls.isEmpty)

        // 3. Content view has expected defaults ("demo", background_only checked) and wires Copy + Close.
        let contentView = controller.makeStartSessionContentView(using: { fakeChannel })
        let allViews = collectViews(in: contentView)
        let fields = allViews.compactMap { $0 as? NSTextField }
        let buttons = allViews.compactMap { $0 as? NSButton }
        #expect(fields.contains { $0.identifier?.rawValue == "sessionStartLabelField" && $0.stringValue == "demo" })
        #expect(buttons.contains { $0.identifier?.rawValue == "sessionStartBackgroundOnlyCheckbox" && $0.state == .on })
        #expect(buttons.contains { $0.title == "Start session" && $0.isEnabled })
        #expect(buttons.contains { $0.title == "Copy" && !$0.isEnabled })

        // 4. Genuine human click starts session with parsed comma/newline allowlist, copies token once,
        //    never leaks token via description/debugDescription, and wipes token on close/dismiss.
        var refreshedCount = 0
        controller.onSessionStarted = { refreshedCount += 1 }
        let started = await controller.startSession(
            label: "work-qa",
            allowAppsText: "com.apple.TextEdit, com.apple.calculator\ncom.apple.TextEdit",
            backgroundOnly: false,
            using: fakeChannel,
            origin: humanClick
        )
        let minted = try #require(started)
        #expect(minted.session.sessionLabel == "work-qa")
        #expect(!minted.session.backgroundOnly)
        #expect(minted.session.mode == "live_desktop")
        #expect(refreshedCount == 1)
        #expect(controller.hasOneTimeCallerToken)
        #expect(!"\(controller)".contains(minted.callerToken))
        #expect(!String(reflecting: controller).contains(minted.callerToken))
        let sentCalls = await fakeChannel.startCalls
        #expect(sentCalls.count == 1)
        #expect(sentCalls[0].allowApps == ["com.apple.TextEdit", "com.apple.calculator"])
        #expect(!sentCalls[0].backgroundOnly)

        #expect(controller.copyCallerToken())
        #expect(pasteboard.copied == [minted.callerToken])

        // Closing/dismissing wipes the one-time caller token from memory.
        controller.dismissPanel()
        #expect(!controller.hasOneTimeCallerToken)
        #expect(controller.lastStartedSessionId == nil)
        #expect(!controller.copyCallerToken())
        #expect(pasteboard.copied.count == 1)
    }

    @Test func hostedDaemonRefusesMainSocketStartWhileStartSessionSucceedsOverAuthenticatedHumanSocket() async throws {
        final class FakePasteboard: PasteboardWriter, @unchecked Sendable {
            private let lock = NSLock()
            private var values: [String] = []
            var copied: [String] { lock.withLock { values } }
            @MainActor func copyString(_ value: String) { lock.withLock { values.append(value) } }
        }
        final class HostedFakeChild: HostedProcess, @unchecked Sendable {
            private let lock = NSLock()
            private var running = true
            var isRunning: Bool { lock.withLock { running } }
            func markExited() { lock.withLock { running = false } }
            func terminate() { lock.withLock { running = false } }
            func kill() { lock.withLock { running = false } }
            func waitForExit(seconds: Double) -> Bool { !isRunning }
        }
        final class HostedFakeRunner: ProcessRunner, @unchecked Sendable {
            let child = HostedFakeChild()
            private let lock = NSLock()
            private var args: [String] = []
            private var stdinValue: Data?
            var launchedArgs: [String] { lock.withLock { args } }
            var stdinData: Data? { lock.withLock { stdinValue } }
            func run(
                _ program: URL,
                arguments: [String],
                stdinData: Data?,
                onExit: @escaping @Sendable (Int32) -> Void
            ) throws -> any HostedProcess {
                lock.withLock {
                    args = [program.path] + arguments
                    stdinValue = stdinData
                }
                return child
            }
        }

        try await withSocketPath { mainPath in
            let humanPath = DaemonHostController.defaultHumanSocketPath(for: mainPath)
            let stateLock = NSLock()
            nonisolated(unsafe) var expectedHumanToken = ""
            nonisolated(unsafe) var createdSessionsJson: [String] = []
            let mintedToken = "minted-" + String(repeating: "b7", count: 16)

            // Main agent socket refuses unauthenticated start and ps when human_control is active.
            let mainDaemon = try FakeDaemon(path: mainPath) { request in
                let method = request["method"] as? String
                if method == "start" || method == "ps" || method == "shutdown" {
                    return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"error\":{\"code\":\"unauthorized_caller\",\"message\":\"Operator auth required\",\"hint\":{\"recommended_action\":\"abort\",\"reason\":\"Use the authenticated human control socket\"},\"failure_stage\":\"policy\"}}"
                }
                return answerLikeTheDaemon(request)
            }
            defer { mainDaemon.stop() }

            let runner = HostedFakeRunner()
            let humanDaemon = try FakeDaemon(path: humanPath) { request in
                let expected = stateLock.withLock { expectedHumanToken }
                guard !expected.isEmpty, request["human_token"] as? String == expected else {
                    return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"error\":{\"code\":\"unauthorized_caller\",\"message\":\"Bad token\",\"hint\":{\"recommended_action\":\"abort\",\"reason\":\"Invalid human token\"},\"failure_stage\":\"policy\"}}"
                }
                switch request["method"] as? String {
                case "human_start":
                    guard let params = request["params"] as? [String: Any],
                          let manifest = params["manifest"] as? [String: Any],
                          let label = manifest["label"] as? String,
                          let allowApps = manifest["allow_apps"] as? [String],
                          !allowApps.isEmpty
                    else { return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"invalid human_start parameters\"}" }
                    let bg = (manifest["background_only"] as? Bool) ?? true
                    let mode = (manifest["mode"] as? String) ?? "background"
                    let sessJson = "{\"session_label\":\"\(label)\",\"session_id\":\"s-live-1\",\"mode\":\"\(mode)\",\"state\":\"active\",\"background_only\":\(bg ? "true" : "false"),\"created_at_ms\":100,\"last_activity_ms\":100}"
                    stateLock.withLock { createdSessionsJson.append(sessJson) }
                    return ok(request, "{\"session\":\(sessJson),\"caller_token\":\"\(mintedToken)\"}")
                case "human_ps":
                    let list = stateLock.withLock { createdSessionsJson.joined(separator: ",") }
                    return ok(request, "[\(list)]")
                case "human_list_handoffs":
                    return ok(request, "[]")
                case "human_shutdown":
                    runner.child.markExited()
                    return ok(request, "{\"shutdown\":true}")
                default:
                    return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"unknown human control method\"}"
                }
            }
            defer { humanDaemon.stop() }

            let helper = URL(fileURLWithPath: "/fake/Dracua.app/Contents/Helpers/dracua")
            let host = DaemonHostController(
                socketPath: mainPath,
                humanSocketPath: humanPath,
                helper: helper,
                runner: runner,
                registerShared: true
            ) { false }
            defer { host.stop() }

            await host.start()
            #expect(host.state == .running)
            #expect(runner.launchedArgs.contains("--human-socket"))
            #expect(runner.launchedArgs.contains("--human-token-stdin"))
            let stdinBytes = try #require(runner.stdinData)
            let token = String(decoding: stdinBytes, as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
            #expect(token.count == 64)
            stateLock.withLock { expectedHumanToken = token }

            // Unauthenticated start on dracua.sock MUST remain refused.
            await #expect(throws: DaemonError.refused(
                code: "unauthorized_caller",
                message: "Operator auth required",
                hint: "Use the authenticated human control socket"
            )) {
                try await client(mainPath).start(SessionManifest(label: "rogue", allowApps: ["com.apple.TextEdit"]))
            }

            // StatusItemController automatically discovers the hosted humanControl channel via registry.
            let pasteboard = FakePasteboard()
            let startController = SessionStartController(pasteboard: pasteboard)
            let status = StatusItemController(
                client: client(mainPath),
                panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer },
                sessionStart: startController
            )
            defer { status.uninstall() }

            #expect(status.effectiveHumanControl != nil)
            let popoverButtons = collectViews(in: status.makePopoverContentView()).compactMap { $0 as? NSButton }
            #expect(popoverButtons.contains { $0.title == "Start session…" && $0.isEnabled })

            // Human click through Start session… succeeds over human_sock and immediately refreshes sessions.
            let humanClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 0.05, inApprovalPanel: true, inApprovalButton: true)
            let started = await status.sessionStart.startSession(
                label: "demo",
                allowAppsText: "com.apple.TextEdit",
                backgroundOnly: true,
                using: status.effectiveHumanControl,
                origin: humanClick
            )
            let created = try #require(started)
            #expect(created.session.sessionId == "s-live-1")
            #expect(created.callerToken == mintedToken)
            #expect(status.monitor.link == .connected)
            #expect(status.monitor.sessions.map(\.sessionId) == ["s-live-1"])
            #expect(status.sessionStart.copyCallerToken())
            #expect(pasteboard.copied == [mintedToken])

            // Closing wipes token; stopping host clears effectiveHumanControl and disables Start session….
            status.sessionStart.dismissPanel()
            #expect(!status.sessionStart.hasOneTimeCallerToken)
            host.stop()
            #expect(status.effectiveHumanControl == nil)
            let afterStopButtons = collectViews(in: status.makePopoverContentView()).compactMap { $0 as? NSButton }
            #expect(afterStopButtons.contains { $0.title == "Start session…" && !$0.isEnabled })
        }
    }

    private func collectViews(in root: NSView) -> [NSView] {
        var result: [NSView] = [root]
        for child in root.subviews { result.append(contentsOf: collectViews(in: child)) }
        return result
    }
}

@Suite @MainActor struct LiveDracuaApp327Tests {
    private let validToken = String(repeating: "0a", count: 32)
    private let humanClick = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 0.05, inApprovalPanel: true, inApprovalButton: true)

    private func collect(_ root: NSView) -> [NSView] {
        [root] + root.subviews.flatMap(collect)
    }

    @Test func allSixNewHumanControlRpcsRoundTripAndEnforceDenyUnknownFields() async throws {
        let token = validToken
        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path) { request in
                guard request["human_token"] as? String == token else { return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"bad token\"}" }
                let params = request["params"] as? [String: Any]
                switch request["method"] as? String {
                case "human_ps":
                    return ok(request, "[{\"session_label\":\"work\",\"session_id\":\"s-1\",\"mode\":\"background\",\"state\":\"active\",\"background_only\":true,\"created_at_ms\":10,\"last_activity_ms\":20,\"allow_apps\":[\"com.apple.TextEdit\"],\"max_actions_per_minute\":90,\"max_steps_per_batch\":12,\"idle_timeout_seconds\":600,\"allow_destructive\":true,\"browsers\":[{\"target_id\":\"cdp_1\",\"session_id\":\"s-1\",\"profile_mode\":\"isolated\",\"started_at_ms\":15}]}]")
                case "human_stop_session":
                    guard params?["session_id"] as? String == "s-1" else { return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"bad stop\"}" }
                    return ok(request, "{\"stopped\":true,\"sessions\":1,\"tokens\":2,\"leases\":1,\"browsers\":1}")
                case "human_update_limits":
                    let allowed: Set<String> = ["session_id", "allow_apps", "max_actions_per_minute", "max_steps_per_batch", "idle_timeout_seconds", "allow_destructive"]
                    guard let p = params, Set(p.keys).isSubset(of: allowed), p["background_only"] == nil, p["deny_apps"] == nil else {
                        return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"unknown field\"}"
                    }
                    return ok(request, "{\"session_label\":\"work\",\"session_id\":\"s-1\",\"mode\":\"background\",\"state\":\"active\",\"background_only\":true,\"created_at_ms\":10,\"last_activity_ms\":25,\"allow_apps\":[\"com.apple.Notes\"],\"max_actions_per_minute\":60,\"max_steps_per_batch\":8,\"idle_timeout_seconds\":300,\"allow_destructive\":false,\"browsers\":[]}")
                case "human_list_approvals":
                    return ok(request, "[{\"approval_request_id\":\"ap_1\",\"session_id\":\"s-1\",\"session_label\":\"work\",\"kind\":\"foreground\",\"summary\":\"Focus Notes\",\"created_at_ms\":1000,\"expires_at_ms\":16000},{\"approval_request_id\":\"ap_2\",\"session_id\":\"s-1\",\"session_label\":\"work\",\"kind\":\"persistent_profile\",\"summary\":\"Open profile\",\"profile_name\":\"corp\",\"requested_domains\":[\"example.com\"],\"requested_visible\":true,\"created_at_ms\":1000,\"expires_at_ms\":21000}]")
                case "human_decide_approval":
                    guard params?["source"] as? String == "menu_bar", params?["approval_request_id"] as? String == "ap_1" else {
                        return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"bad decide\"}"
                    }
                    return ok(request, "{\"approval_request_id\":\"ap_1\",\"session_id\":\"s-1\",\"kind\":\"foreground\",\"approved\":true,\"foreground_grant_id\":\"fg_1\",\"expires_at_ms\":31000}")
                case "human_takeover":
                    guard params?["session_id"] as? String == "s-1", params?["reason"] as? String == "user_interference" else {
                        return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"bad takeover\"}"
                    }
                    return ok(request, "{\"session_id\":\"s-1\",\"session_label\":\"work\",\"paused\":true,\"revoked_views\":3,\"revoked_captures\":1,\"revoked_foreground_grants\":1,\"revoked_leases\":1,\"cleared_pending_approvals\":2}")
                case "human_reveal":
                    guard params?["source"] as? String == "menu_bar", params?["session_id"] as? String == "s-1", params?["target_id"] as? String == "cdp_1" else {
                        return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"bad reveal\"}"
                    }
                    return ok(request, "{\"kind\":\"browser\",\"session_id\":\"s-1\",\"revealed\":true,\"browser\":{\"target_id\":\"cdp_2\",\"session_id\":\"s-1\",\"profile_mode\":\"isolated\",\"started_at_ms\":30,\"headless\":false}}")
                default:
                    return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"unknown human control method\"}"
                }
            }
            defer { daemon.stop() }
            let hc = HumanControlClient(socketPath: path, humanToken: token)

            let ps = try await hc.ps()
            #expect(ps.count == 1 && ps[0].allowApps == ["com.apple.TextEdit"] && ps[0].maxActionsPerMinute == 90 && ps[0].allowDestructive == true)
            #expect(ps[0].browsers?.first?.headless == true && ps[0].browsers?.first?.allowedDomains == [])

            let stopped = try await hc.stopSession(sessionId: "s-1")
            #expect(stopped.stopped && stopped.browsers == 1)

            let updated = try await hc.updateLimits(sessionId: "s-1", patch: SessionLimitsPatch(allowApps: ["com.apple.Notes"], maxActionsPerMinute: 60, maxStepsPerBatch: 8, idleTimeoutSeconds: 300, allowDestructive: false))
            #expect(updated.allowApps == ["com.apple.Notes"] && updated.backgroundOnly && updated.maxActionsPerMinute == 60)

            let approvals = try await hc.listApprovals()
            #expect(approvals.count == 2 && approvals[0].requestedDomains == [] && !approvals[0].requestedVisible)
            #expect(approvals[1].kind == .persistentProfile && approvals[1].profileName == "corp" && approvals[1].requestedVisible)

            let decision = try await hc.decideApproval(approvalRequestId: "ap_1", approved: true, approvedBy: "george")
            #expect(decision.approved && decision.foregroundGrantId == "fg_1")

            let taken = try await hc.takeover(sessionId: "s-1", reason: "user_interference")
            #expect(taken.paused && taken.revokedViews == 3 && taken.clearedPendingApprovals == 2)

            let revealed = try await hc.reveal(sessionId: "s-1", targetId: "cdp_1", approvedBy: "george")
            #expect(revealed.revealed && revealed.urls == [] && revealed.browser?.headless == false)
        }
    }

    @Test func livePopoverIs400PtWithTwoLineCardsInlineButtonsHiddenSchedulesAndCleanStatusNote() async throws {
        #expect(StatusItemController.popoverWidth == 400 && StatusItemController.approvalPollInterval == 0.5)
        struct BrokenScheduleFeed: ScheduleFeed { func list() async throws -> [ScheduledSession] { throw DaemonError.noAnswer } }
        let brokenSchedules = ScheduleController(feed: BrokenScheduleFeed())
        await brokenSchedules.refresh()
        #expect(brokenSchedules.shouldDisplay, "real transport errors must stay visible in Schedules")
        let browser = BrowserTargetSummary(targetId: "cdp_1", sessionId: "s-1", profileMode: "isolated", startedAtMs: 10, headless: true)
        let activeWithBrowser = SessionSummary(sessionLabel: "browser-job", sessionId: "s-1", mode: "background", state: "active", backgroundOnly: true, createdAtMs: 10, lastActivityMs: 20, allowApps: ["com.apple.TextEdit"], maxActionsPerMinute: 120, maxStepsPerBatch: 16, idleTimeoutSeconds: 1800, allowDestructive: false, browsers: [browser])
        let activeNoBrowser = SessionSummary(sessionLabel: "native-job", sessionId: "s-2", mode: "background", state: "active", backgroundOnly: true, createdAtMs: 10, lastActivityMs: 19, allowApps: ["com.apple.TextEdit", "com.apple.Notes"], browsers: [])
        let fakeHC = FakeHumanControl(sessions: [activeWithBrowser, activeNoBrowser])

        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path, answer: answerLikeTheDaemon)
            defer { daemon.stop() }
            let status = StatusItemController(client: client(path), panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer }, humanControl: fakeHC)
            await status.monitor.refresh()
            await status.schedules.refresh()

            #expect(!status.schedules.shouldDisplay)
            #expect(status.statusNote.isEmpty)

            let root = status.makePopoverContentView()
            let views = collect(root)
            #expect(root.frame.width == 400)
            let labels = views.compactMap { ($0 as? NSTextField)?.stringValue }
            #expect(!labels.contains("Schedules"))
            #expect(!labels.contains(StatusItemController.restartForBrowserApprovalsNote))
            #expect(labels.contains { $0.contains("1 browser (headless)") && $0.contains("1 app") })

            let buttons = views.compactMap { $0 as? NSButton }
            let show1 = try #require(buttons.first { $0.identifier?.rawValue == "sessionShowButton-s-1" })
            let show2 = try #require(buttons.first { $0.identifier?.rawValue == "sessionShowButton-s-2" })
            let stop1 = try #require(buttons.first { $0.identifier?.rawValue == "sessionStopButton-s-1" })
            #expect(show1.isEnabled && !show2.isEnabled && stop1.isEnabled)
            #expect(buttons.contains { $0.title == "Take over" && $0.isEnabled })

            await status.revealSession(activeWithBrowser)
            #expect(await fakeHC.revealCalls.count == 1 && status.actionFeedback?.contains("foreground") == true)
            await status.takeOverSession(activeWithBrowser)
            #expect(await fakeHC.takeoverCalls.count == 1 && status.actionFeedback?.contains("paused") == true)
            await status.stopSession(activeWithBrowser)
            #expect(await fakeHC.stopCalls == ["s-1"])
            #expect(status.monitor.sessions.first(where: { $0.sessionId == "s-1" })?.state == "ended")
        }
    }

    @Test func pushApprovalsSyncWithRemainingTtlPruneDisappearedTicketsAndEnforceClickOrigin() async throws {
        let mono = FakeClock()
        final class Wall: @unchecked Sendable {
            private let lock = NSLock()
            private var v: UInt64 = 100_000
            var now: UInt64 { lock.withLock { v } }
        }
        let wall = Wall()
        let tickets = [
            PendingApproval(approvalRequestId: "ap_fg", sessionId: "s-1", sessionLabel: "work", kind: .foreground, summary: "Focus Notes", scope: "com.apple.Notes", createdAtMs: 90_000, expiresAtMs: 105_000),
            PendingApproval(approvalRequestId: "ap_dest", sessionId: "s-1", sessionLabel: "work", kind: .destructive, summary: "Delete draft", scope: "delete", createdAtMs: 90_000, expiresAtMs: 120_000),
            PendingApproval(approvalRequestId: "ap_prof", sessionId: "s-1", sessionLabel: "work", kind: .persistentProfile, summary: "Chrome profile", profileName: "corp", requestedDomains: ["example.com"], requestedVisible: true, createdAtMs: 90_000, expiresAtMs: 125_000),
        ]
        let fakeHC = FakeHumanControl(approvals: tickets)
        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path, answer: answerLikeTheDaemon)
            defer { daemon.stop() }
            let box: @MainActor @Sendable () -> (any HumanControlChannel)? = { fakeHC }
            let approvals = ApprovalController(channel: HumanControlApprovalChannel(approvedBy: "george", provider: box), clock: { mono.now }, wallClock: { wall.now })
            let status = StatusItemController(client: client(path), panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer }, approvals: approvals, humanControl: fakeHC)
            await status.monitor.refresh()
            await status.refreshPendingApprovals()

            #expect(approvals.pending.count == 3)
            #expect(approvals.secondsLeft("ap_fg") == 5, "aged ticket must keep remaining 5 s TTL instead of fresh 30 s")
            let profLines = ApprovalController.lines(for: try #require(approvals.pending.first { $0.request.id == "ap_prof" }).request)
            #expect(profLines.joined(separator: " ").contains("corp") && profLines.joined(separator: " ").contains("visible window"))

            // Synthetic, off-button, and stale clicks are rejected.
            for bad in [
                ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 77, ageSeconds: 0.1, inApprovalPanel: true),
                ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 0.1, inApprovalPanel: true, inApprovalButton: false),
                ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 2.0, inApprovalPanel: true),
            ] {
                await approvals.decide("ap_fg", .approveOnce, origin: bad)
            }
            #expect(await fakeHC.decideApprovalCalls.isEmpty)

            // Genuine human click approves ap_fg via human_decide_approval.
            await approvals.decide("ap_fg", .approveOnce, origin: humanClick)
            #expect(await fakeHC.decideApprovalCalls.count == 1)
            #expect(approvals.tickets.first(where: { $0.request.id == "ap_fg" })?.state == .approved)

            // Disappeared ticket ap_dest is pruned/expired on next sync.
            await fakeHC.setApprovals([tickets[2]])
            await status.refreshPendingApprovals()
            #expect(approvals.tickets.first(where: { $0.request.id == "ap_dest" })?.state == .expired)
            #expect(approvals.pending.map(\.request.id) == ["ap_prof"])

            // Advancing clock past 25 s expires ap_prof.
            mono.advance(25_001)
            approvals.tick()
            #expect(approvals.pending.isEmpty)

            // Channel fails closed when humanControl is nil.
            let noChannel = ApprovalController(channel: HumanControlApprovalChannel(provider: { nil }), clock: { mono.now })
            noChannel.receive(ApprovalRequest(id: "ap_x", sessionLabel: "w", caller: "s", app: "a", window: "w", scope: .foregroundAction("focus")))
            await noChannel.decide("ap_x", .approveOnce, origin: humanClick)
            #expect(noChannel.tickets[0].state == .failed(ChannelUnavailable("approvals from the app").description))
        }
    }

    @Test func overlayTakeoverAndEditableAllowlistLimitsWorkEndToEnd() async throws {
        let initial = SessionSummary(sessionLabel: "work", sessionId: "s-1", mode: "background", state: "active", backgroundOnly: true, createdAtMs: 10, lastActivityMs: 20, allowApps: ["com.apple.TextEdit"], maxActionsPerMinute: 120, maxStepsPerBatch: 16, idleTimeoutSeconds: 1800, allowDestructive: false)
        let fakeHC = FakeHumanControl(sessions: [initial])

        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path, answer: answerLikeTheDaemon)
            defer { daemon.stop() }
            let status = StatusItemController(client: client(path), panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer }, humanControl: fakeHC)
            await status.monitor.refresh()

            // OverlayController wired by default to HumanControlHandoffChannel calls human_takeover and refuses handBack honestly.
            status.overlay.leaseChanged(to: CursorOwner(sessionLabel: "work", sessionId: "s-1"))
            await status.overlay.takeOver()
            #expect(status.overlay.state == .humanDriving)
            #expect(await fakeHC.takeoverCalls.count == 1)
            await status.overlay.handBack()
            #expect(status.overlay.state == .humanDriving && status.overlay.problem?.contains("resuming after takeover") == true)

            // AllowlistController displays real human_ps limits and validates/saves edits without touching background_only.
            let realLines = AllowlistController.lines(for: initial, missingApps: [])
            #expect(realLines.contains("Allowed apps: com.apple.TextEdit") && realLines.contains("Max actions/min: 120") && realLines.contains("Allow destructive: no"))

            let badEdit = await status.allowlist.updateLimits(for: initial, allowAppsText: "com.apple.Notes", maxActionsPerMinute: "0", maxStepsPerBatch: "8", idleTimeoutSeconds: "600", allowDestructive: false, using: fakeHC)
            #expect(badEdit == nil && status.allowlist.lastError?.contains("positive integer") == true)
            #expect(await fakeHC.updateLimitsCalls.isEmpty)

            let saved = await status.allowlist.updateLimits(for: initial, allowAppsText: "com.apple.TextEdit, com.apple.Notes", maxActionsPerMinute: "60", maxStepsPerBatch: "8", idleTimeoutSeconds: "900", allowDestructive: true, using: fakeHC)
            #expect(saved?.allowApps == ["com.apple.TextEdit", "com.apple.Notes"] && saved?.backgroundOnly == true && saved?.allowDestructive == true)
            #expect(status.monitor.sessions.first?.maxActionsPerMinute == 60)

            let editView = status.allowlist.makeLimitsContentView(for: initial, missingApps: nil, using: { fakeHC })
            let editButtons = collect(editView).compactMap { $0 as? NSButton }
            #expect(editButtons.contains { $0.title == "Save limits" })
        }
    }
}
