import AppKit
import Foundation
import Testing
@testable import DracuaAppCore

private actor FakeHumanControl: HumanControlChannel {
    var sessions: [SessionSummary]
    var handoffs: [HumanHandoffEntry]
    var nextExpiresAtMs: UInt64
    private(set) var psCalls = 0
    private(set) var shutdownCalls = 0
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
        nextExpiresAtMs: UInt64 = UInt64(Date().timeIntervalSince1970 * 1000) + BrowserApprovalController.defaultProfileGrantTtlMs
    ) {
        self.sessions = sessions
        self.handoffs = handoffs
        self.nextExpiresAtMs = nextExpiresAtMs
    }

    func ps() async throws -> [SessionSummary] {
        psCalls += 1
        return sessions
    }

    func start(_ manifest: SessionManifest) async throws -> StartedSession {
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
        return StartedSession(session: s, callerToken: "tok-started")
    }

    func shutdown() async throws -> Bool {
        shutdownCalls += 1
        return true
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
            #expect(status.statusNote.contains(StatusItemController.restartForBrowserApprovalsNote))
            #expect(status.statusNote.contains("takeover"))

            // Attach humanControl and refresh sessions + handoffs.
            status.humanControl = fakeChannel
            #expect(!status.statusNote.contains(StatusItemController.restartForBrowserApprovalsNote))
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

    private func collectViews(in root: NSView) -> [NSView] {
        var result: [NSView] = [root]
        for child in root.subviews { result.append(contentsOf: collectViews(in: child)) }
        return result
    }
}
