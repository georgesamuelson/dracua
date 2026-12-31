import Foundation
import Testing
@testable import DracuaAppCore

/// A made-up daemon on a private socket in its own temporary folder. It never uses the real daemon's path.
final class FakeDaemon: @unchecked Sendable {
    typealias Answer = @Sendable (_ request: [String: Any]) -> String?

    private let listener: Int32
    private let path: String
    private let done = DispatchSemaphore(value: 0)
    private let lock = NSLock()
    private var stopping = false
    private var seen: [String] = []

    /// The raw lines received so far.
    var lines: [String] { lock.withLock { seen } }

    init(path: String, mode: mode_t = 0o600, answer: @escaping Answer) throws {
        self.path = path
        listener = socket(AF_UNIX, SOCK_STREAM, 0)
        var address = sockaddr_un()
        address.sun_family = sa_family_t(AF_UNIX)
        withUnsafeMutableBytes(of: &address.sun_path) { $0.copyBytes(from: Array(path.utf8)) }
        let bound = withUnsafePointer(to: &address) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(listener, $0, socklen_t(MemoryLayout<sockaddr_un>.size)) }
        }
        try #require(bound == 0 && chmod(path, mode) == 0 && listen(listener, 8) == 0)
        Thread.detachNewThread { [self] in serve(answer) }
    }

    func stop() {
        lock.withLock { stopping = true }
        done.wait()
        close(listener)
        unlink(path)
    }

    private func serve(_ answer: Answer) {
        defer { done.signal() }
        while !lock.withLock({ stopping }) {
            var item = pollfd(fd: listener, events: Int16(POLLIN), revents: 0)
            guard poll(&item, 1, 20) > 0 else { continue }
            let client = accept(listener, nil, nil)
            guard client >= 0 else { continue }
            defer { close(client) }
            // The app hangs up on an answer that is too large, and that must not end the test run.
            var on: Int32 = 1
            setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &on, socklen_t(MemoryLayout<Int32>.size))
            var line = Data(), byte: UInt8 = 0
            while read(client, &byte, 1) == 1, byte != 0x0A { line.append(byte) }
            lock.withLock { seen.append(String(decoding: line, as: UTF8.self)) }
            guard let request = try? JSONSerialization.jsonObject(with: line) as? [String: Any], let reply = answer(request) else { continue }
            // Two writes, so the client has to put a split answer back together.
            let bytes = Array((reply + "\n").utf8), half = bytes.count / 2
            _ = bytes[..<half].withUnsafeBytes { write(client, $0.baseAddress, $0.count) }
            _ = bytes[half...].withUnsafeBytes { write(client, $0.baseAddress, $0.count) }
        }
    }
}

private let session = """
{"session_label":"demo","session_id":"s-1","mode":"background","state":"active","background_only":true,"created_at_ms":1,"last_activity_ms":2}
"""

func ok(_ request: [String: Any], _ result: String) -> String { "{\"id\":\(request["id"] ?? 0),\"ok\":true,\"result\":\(result)}" }

func answerLikeTheDaemon(_ request: [String: Any]) -> String? {
    let params = request["params"] as? [String: Any]
    switch request["method"] as? String {
    case "ps": return ok(request, "[\(session)]")
    case "start": return ok(request, "{\"session\":\(session),\"caller_token\":\"fake\"}")
    case "stop" where params?["panic"] as? Bool == true: return ok(request, "{\"stopped\":true,\"sessions\":2,\"tokens\":3,\"leases\":1,\"browsers\":0}")
    case "stop": return ok(request, "{\"stopped\":true,\"sessions\":1,\"tokens\":0,\"leases\":0,\"browsers\":0}")
    case "inspect": return ok(request, "{\"view_id\":\"v-1\",\"window_id\":7,\"tree_text\":\"[1] button\",\"truncated\":false}")
    case "capture":
        return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"error\":{\"code\":\"screen_recording_missing\",\"message\":\"No capture\",\"hint\":{\"recommended_action\":\"request_permission_grant\",\"reason\":\"Ask the user\"},\"failure_stage\":\"policy\"}}"
    default: return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"message\":\"unknown daemon method\"}"
    }
}

/// Runs `body` with a socket path in a new, short temporary folder, and removes the folder afterward.
@MainActor func withSocketPath(_ body: @MainActor (String) async throws -> Void) async throws {
    var template = Array("/tmp/dracua-test-XXXXXX".utf8CString)
    let folder = try #require(mkdtemp(&template).map { String(cString: $0) })
    defer { try? FileManager.default.removeItem(atPath: folder) }
    try await body(folder + "/d.sock")
}

func client(_ path: String, timeoutMs: UInt64 = 5_000) -> DaemonClient { DaemonClient(socketPath: path, timeoutMs: timeoutMs, doctorHelper: nil) }

@Suite @MainActor struct DracuaAppCoreSmokeTests {
    @Test func everyMethodMakesARoundTrip() async throws {
        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path, answer: answerLikeTheDaemon)
            defer { daemon.stop() }
            let client = client(path), target = WindowTarget(pid: 5, windowId: 7)

            #expect(try await client.ps().map(\.sessionLabel) == ["demo"])
            let started = try await client.start(SessionManifest(label: "demo", allowApps: ["com.example.app"]))
            #expect(!"\(started)".contains("fake") && !String(reflecting: started).contains("fake"))
            #expect(try await client.stop(sessionId: "s-1", callerToken: started.callerToken).sessions == 1)
            #expect(try await client.panicStop() == PanicReport(sessions: 2, tokens: 3, leases: 1, browsers: 0, substrates: nil))
            #expect(try await client.inspect(sessionId: "s-1", callerToken: "fake", target: target).viewId == "v-1")
            await #expect(throws: DaemonError.refused(code: "screen_recording_missing", message: "No capture", hint: "Ask the user")) {
                try await client.capture(sessionId: "s-1", callerToken: "fake", target: target)
            }

            // The daemon refuses unknown fields, so the exact names matter.
            let start = try #require(daemon.lines.first { $0.contains("\"start\"") })
            let sent = try #require(JSONSerialization.jsonObject(with: Data(start.utf8)) as? [String: Any])
            let manifest = try #require((sent["params"] as? [String: Any])?["manifest"] as? [String: Any])
            #expect(Set(sent.keys) == ["id", "method", "params"])
            #expect(Set(manifest.keys) == ["label", "mode", "allow_apps", "background_only"])
            #expect(manifest["background_only"] as? Bool == true)
        }
    }

    @Test func theMonitorFindsARestartedDaemon() async throws {
        try await withSocketPath { path in
            let monitor = DaemonMonitor(client: client(path))
            await monitor.refresh()
            #expect(monitor.link == .offline("The daemon is not running."))
            #expect(monitor.reconnects == 0)

            let first = try FakeDaemon(path: path, answer: answerLikeTheDaemon)
            await monitor.refresh()
            first.stop()
            #expect(monitor.link == .connected && monitor.sessions.count == 1 && monitor.reconnects == 0)

            await monitor.refresh()
            #expect(monitor.link == .offline("The daemon is not running.") && monitor.sessions.isEmpty)

            let second = try FakeDaemon(path: path, answer: answerLikeTheDaemon)
            await monitor.refresh()
            second.stop()
            #expect(monitor.link == .connected && monitor.reconnects == 1)
        }
    }

    @Test func badAnswersAreNeverTakenAsSuccess() async throws {
        let cases: [(FakeDaemon.Answer, DaemonError)] = [
            ({ _ in nil }, .noAnswer),
            ({ _ in "not json" }, .badReply("The daemon sent an answer this app cannot read.")),
            ({ _ in "{\"id\":0,\"ok\":true,\"result\":[]}" }, .badReply("The daemon answered a different request.")),
            ({ _ in "{\"id\":0,\"ok\":false,\"message\":\"invalid IPC request JSON\"}" }, .failed("invalid IPC request JSON")),
            ({ ok($0, "{\"stopped\":true}") }, .badReply("The daemon did not confirm the panic stop.")),
        ]
        for (answer, expected) in cases {
            try await withSocketPath { path in
                let daemon = try FakeDaemon(path: path, answer: answer)
                defer { daemon.stop() }
                await #expect(throws: expected) { try await client(path).panicStop() }
            }
        }
    }

    @Test func aSocketOtherPeopleCanOpenIsNotUsed() async throws {
        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path, mode: 0o666, answer: answerLikeTheDaemon)
            defer { daemon.stop() }
            await #expect(throws: DaemonError.offline("The daemon's socket is not private to you, so the app did not use it.")) { try await client(path).ps() }
            #expect(daemon.lines.isEmpty)
        }
    }

    @Test func theDoctorHelperIsReadAndItsGapsAreShown() async throws {
        let printed = """
        {"abi_version":4,"protocol":1,"accessibility_scope":"per_app","screen_recording":"granted","direct_capture":"required","codesign_kind":"cdhash","bundle_id":"x","skylight_event_post":true,"cg_event_post_fallback":true,"virtual_display_avail":true,"displays":[]}
        """
        try await withSocketPath { path in
            let helper = URL(fileURLWithPath: path).deletingLastPathComponent().appendingPathComponent("helper")
            try "#!/bin/sh\n[ \"$*\" = \"doctor --json\" ] && echo '\(printed)'\n".write(to: helper, atomically: true, encoding: .utf8)
            try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: helper.path)
            let report = try await DaemonClient(socketPath: path, doctorHelper: helper).doctor()
            #expect(report.authorizedTargetsMissing == nil)
            #expect(PermissionsController.rows(for: report)[0].detail.contains("not reported"))

            let without = PermissionsController(client: client(path))
            await without.refresh()
            #expect(without.report == nil && without.problem?.contains("not checked") == true)
        }
    }

    @Test func missingDaemonFeaturesAreReportedAndNotFaked() async throws {
        let overlay = OverlayController()
        overlay.leaseChanged(to: CursorOwner(sessionLabel: "demo", sessionId: "s-1"))
        await overlay.takeOver()
        #expect(overlay.state == .agentDriving && overlay.problem?.contains("does not support") == true)

        let schedules = ScheduleController()
        await schedules.refresh()
        #expect(schedules.lines == ["This daemon does not support schedules."])

        let peek = PeekInController()
        await peek.start(sessionId: "s-1", windowId: 1)
        #expect(peek.state == .failed("This daemon does not support the events that hide secrets in the live view."))

        let approvals = ApprovalController()
        approvals.receive(ApprovalRequest(id: "a", sessionLabel: "demo", caller: "c", app: "x", window: "w", scope: .foregroundAction("click")))
        await approvals.decide("a", .approveOnce, origin: ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 0, inApprovalPanel: true))
        #expect(approvals.tickets[0].state == .failed("This daemon does not support approvals from the app."))
    }

    @Test func directCaptureNotDeterminedIsInformationalWhileOtherStatesStayHonest() throws {
        func parseReport(screenRecording: String, directCapture: String) throws -> DoctorReport {
            let json = """
            {"accessibility_scope":"all_apps","screen_recording":"\(screenRecording)","direct_capture":"\(directCapture)","codesign_kind":"developer_id","bundle_id":"com.dracua.app"}
            """
            return try DoctorReport.parse(Data(json.utf8))
        }

        let undetermined = PermissionsController.rows(for: try parseReport(screenRecording: "not_determined", directCapture: "not_determined"))
        #expect(undetermined[1] == PermissionsController.Row(title: "Screen Recording", detail: "not allowed yet", level: .attention))
        #expect(undetermined[2] == PermissionsController.Row(title: "Direct capture", detail: "checked on first capture (no extra setting needed)", level: .info))

        let granted = PermissionsController.rows(for: try parseReport(screenRecording: "granted", directCapture: "granted"))
        #expect(granted[2] == PermissionsController.Row(title: "Direct capture", detail: "allowed", level: .good))

        let denied = PermissionsController.rows(for: try parseReport(screenRecording: "granted", directCapture: "denied"))
        #expect(denied[2] == PermissionsController.Row(title: "Direct capture", detail: "off. Turn it on in System Settings, under Privacy & Security.", level: .attention))

        let required = PermissionsController.rows(for: try parseReport(screenRecording: "granted", directCapture: "required"))
        #expect(required[2] == PermissionsController.Row(title: "Direct capture", detail: "not allowed yet", level: .attention))

        let notApplicable = PermissionsController.rows(for: try parseReport(screenRecording: "granted", directCapture: "not_applicable"))
        #expect(notApplicable[2] == PermissionsController.Row(title: "Direct capture", detail: "not needed here", level: .good))

        let unknown = PermissionsController.rows(for: try parseReport(screenRecording: "granted", directCapture: "custom_state"))
        #expect(unknown[2] == PermissionsController.Row(title: "Direct capture", detail: "reported as custom_state", level: .attention))
    }
}
