import AppKit
import Foundation
import Testing
@testable import DracuaAppCore

private actor FakeHumanControl: HumanControlChannel {
    var handoffs: [HumanHandoffEntry]
    private(set) var confirmCalls: [(sessionId: String, handoffId: String, approvedBy: String)] = []
    private(set) var grantCalls: [(sessionId: String, profileName: String, domains: [String], allowVisible: Bool)] = []

    init(handoffs: [HumanHandoffEntry] = []) {
        self.handoffs = handoffs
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
            grantId: "pg1.\(sessionId).1",
            sessionId: sessionId,
            profileName: profileName,
            allowedDomains: allowedDomains,
            allowVisible: allowVisible,
            expiresAtMs: 900_000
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

    private func collectViews(in root: NSView) -> [NSView] {
        var result: [NSView] = [root]
        for child in root.subviews { result.append(contentsOf: collectViews(in: child)) }
        return result
    }
}
