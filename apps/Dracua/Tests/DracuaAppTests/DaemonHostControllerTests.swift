import Foundation
import Testing
@testable import DracuaAppCore

/// A made-up child. It notes what was asked of it, and exits only when the test allows it.
private final class FakeChild: HostedProcess, @unchecked Sendable {
    private let lock = NSLock()
    private let ignoresTerminate: Bool
    private var running = true
    private var seen: [String] = []

    init(ignoresTerminate: Bool) { self.ignoresTerminate = ignoresTerminate }

    var calls: [String] { lock.withLock { seen } }
    var isRunning: Bool { lock.withLock { running } }
    func markExited() { lock.withLock { running = false } }
    func terminate() { lock.withLock { seen.append("term"); if !ignoresTerminate { running = false } } }
    func kill() { lock.withLock { seen.append("kill"); running = false } }
    func waitForExit(seconds: Double) -> Bool { lock.withLock { seen.append("wait \(seconds)"); return !running } }
}

private final class FakeRunner: ProcessRunner, @unchecked Sendable {
    let child: FakeChild
    private let fails: Bool
    private let lock = NSLock()
    private var starts: [[String]] = []
    private var stdins: [Data?] = []
    private var exitHandler: (@Sendable (Int32) -> Void)?

    init(ignoresTerminate: Bool = false, fails: Bool = false) {
        child = FakeChild(ignoresTerminate: ignoresTerminate)
        self.fails = fails
    }

    var launched: [[String]] { lock.withLock { starts } }
    var stdinPayloads: [Data?] { lock.withLock { stdins } }

    func run(
        _ program: URL,
        arguments: [String],
        stdinData: Data?,
        onExit: @escaping @Sendable (Int32) -> Void
    ) throws -> any HostedProcess {
        lock.withLock {
            starts.append([program.path] + arguments)
            stdins.append(stdinData)
            exitHandler = onExit
        }
        if fails { throw DaemonError.failed("No permission to run it.") }
        return child
    }

    func exit(_ status: Int32) { lock.withLock { exitHandler }?(status) }
}

@Suite @MainActor struct DaemonHostControllerTests {
    private let helper = URL(fileURLWithPath: "/fake/Dracua.app/Contents/Helpers/dracua")

    private func host(_ runner: any ProcessRunner, helper: URL?, live: Bool = false) -> DaemonHostController {
        DaemonHostController(socketPath: "/fake/d.sock", helper: helper, runner: runner) { live }
    }

    @Test func itStartsOneChildWithHumanControlSecretOverStdinAndEndsItOnQuit() async throws {
        let runner = FakeRunner(), host = host(runner, helper: helper)
        #expect(host.humanControl == nil)
        await host.start()
        await host.start()
        #expect(host.state == .running && host.problem == nil)
        #expect(runner.launched == [[
            helper.path,
            "daemon",
            "--socket", "/fake/d.sock",
            "--human-socket", "/fake/d-human.sock",
            "--human-token-stdin",
        ]])
        let stdinData = try #require(runner.stdinPayloads.first ?? nil)
        let stdinLine = String(decoding: stdinData, as: UTF8.self)
        #expect(stdinLine.hasSuffix("\n"))
        let token = String(stdinLine.dropLast())
        #expect(token.count == 64)
        #expect(token.allSatisfy { ($0 >= "0" && $0 <= "9") || ($0 >= "a" && $0 <= "f") })
        // Secret must NEVER appear in argv.
        #expect(!runner.launched[0].joined(separator: " ").contains(token))
        let hc = try #require(host.humanControl)
        #expect(hc.socketPath == "/fake/d-human.sock")
        #expect(!"\(hc)".contains(token) && !String(reflecting: hc).contains(token))

        host.stop()
        host.stop()
        #expect(host.humanControl == nil)
        #expect(runner.child.calls == ["term", "wait 2.0"])
        await host.start()
        #expect(host.state == .stopped && host.humanControl == nil && runner.launched.count == 1)
    }

    @Test func distinctDaemonSocketsInSameDirectoryDeriveDistinctHumanSocketPaths() {
        #expect(DaemonHostController.defaultHumanSocketPath(for: "/fake/alpha.sock") == "/fake/alpha-human.sock")
        #expect(DaemonHostController.defaultHumanSocketPath(for: "/fake/beta.sock") == "/fake/beta-human.sock")
    }

    @Test func aChildThatIgnoresTheRequestIsKilledAfterTheWait() async {
        let runner = FakeRunner(ignoresTerminate: true), host = host(runner, helper: helper)
        await host.start()
        host.stop()
        #expect(runner.child.calls == ["term", "wait 2.0", "kill", "wait 1.0"])
    }

    @Test func stopSendsAuthenticatedHumanShutdownRpcBeforeFallingBackToTerminate() async throws {
        try await withSocketPath { path in
            let humanPath = DaemonHostController.defaultHumanSocketPath(for: path)
            let runner = FakeRunner()
            let mainDaemon = try FakeDaemon(path: path) { request in
                return answerLikeTheDaemon(request)
            }
            defer { mainDaemon.stop() }

            let expectedTokenBox = NSLock()
            nonisolated(unsafe) var expectedToken = ""
            let humanDaemon = try FakeDaemon(path: humanPath) { request in
                let tok = expectedTokenBox.withLock { expectedToken }
                if request["method"] as? String == "human_shutdown",
                   request["human_token"] as? String == tok {
                    runner.child.markExited()
                    return ok(request, "{\"shutdown\":true}")
                }
                return "{\"id\":\(request["id"] ?? 0),\"ok\":false,\"error\":{\"code\":\"unauthorized_caller\",\"message\":\"Bad token\",\"hint\":{\"recommended_action\":\"abort\",\"reason\":\"Invalid\"},\"failure_stage\":\"policy\"}}"
            }
            defer { humanDaemon.stop() }

            let host = DaemonHostController(socketPath: path, humanSocketPath: humanPath, helper: helper, runner: runner) { false }
            await host.start()
            let stdinData = try #require(runner.stdinPayloads.first ?? nil)
            let token = String(decoding: stdinData, as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
            expectedTokenBox.withLock { expectedToken = token }

            #expect(host.state == .running)
            host.stop()
            #expect(host.state == .stopped)
            #expect(humanDaemon.lines.contains { $0.contains("\"method\":\"human_shutdown\"") })
            #expect(!mainDaemon.lines.contains { $0.contains("\"method\":\"shutdown\"") })
            #expect(!runner.child.calls.contains("term"))
            #expect(!runner.child.calls.contains("kill"))
        }
    }

    @Test func stopFallsBackToTerminateAndKillWhenShutdownDoesNotExitChildOrTimesOut() async throws {
        // 1. Daemon answers human_shutdown ok, but the child refuses to exit -> wait, SIGTERM, wait, SIGKILL, wait.
        try await withSocketPath { path in
            let humanPath = DaemonHostController.defaultHumanSocketPath(for: path)
            let runner = FakeRunner(ignoresTerminate: true)
            let humanDaemon = try FakeDaemon(path: humanPath) { request in
                if request["method"] as? String == "human_shutdown" {
                    return ok(request, "{\"shutdown\":true}")
                }
                return answerLikeTheDaemon(request)
            }
            defer { humanDaemon.stop() }

            let host = DaemonHostController(
                socketPath: path,
                humanSocketPath: humanPath,
                helper: helper,
                runner: runner,
                graceSeconds: 0.1,
                shutdownTimeoutMs: 500
            ) { false }
            await host.start()
            host.stop()
            #expect(humanDaemon.lines.contains { $0.contains("\"method\":\"human_shutdown\"") })
            #expect(runner.child.calls == ["wait 0.1", "term", "wait 0.1", "kill", "wait 1.0"])
        }

        // 2. Daemon drops the human_shutdown connection without replying -> falls back straight to SIGTERM -> SIGKILL.
        try await withSocketPath { path in
            let humanPath = DaemonHostController.defaultHumanSocketPath(for: path)
            let runner = FakeRunner(ignoresTerminate: true)
            let humanDaemon = try FakeDaemon(path: humanPath) { request in
                if request["method"] as? String == "human_shutdown" { return nil }
                return answerLikeTheDaemon(request)
            }
            defer { humanDaemon.stop() }

            let host = DaemonHostController(
                socketPath: path,
                humanSocketPath: humanPath,
                helper: helper,
                runner: runner,
                graceSeconds: 0.1,
                shutdownTimeoutMs: 150
            ) { false }
            await host.start()
            host.stop()
            #expect(humanDaemon.lines.contains { $0.contains("\"method\":\"human_shutdown\"") })
            #expect(runner.child.calls == ["term", "wait 0.1", "kill", "wait 1.0"])
        }
    }

    @Test func aDaemonThatAlreadyAnswersIsUsedAndNeverStopped() async throws {
        try await withSocketPath { path in
            let runner = FakeRunner()
            let daemon = try FakeDaemon(path: path, answer: answerLikeTheDaemon)
            let host = DaemonHostController(client: DaemonClient(socketPath: path, doctorHelper: helper), runner: runner)
            await host.start()
            #expect(host.state == .reusing && host.humanControl == nil)
            host.stop()
            #expect(runner.launched.isEmpty && runner.child.calls.isEmpty)
            #expect(!daemon.lines.contains { $0.contains("\"shutdown\"") })
            #expect(await DaemonHostController.answers(client(path)))
            daemon.stop()
            #expect(await DaemonHostController.answers(client(path)) == false)
        }
    }

    @Test func aDaemonThatAnswersBadlyStillHoldsTheSocket() async throws {
        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path) { _ in "not json" }
            defer { daemon.stop() }
            #expect(await DaemonHostController.answers(client(path)))
        }
    }

    @Test func aMissingHelperIsReported() async {
        let runner = FakeRunner(), host = host(runner, helper: nil)
        await host.start()
        #expect(host.state == .helperMissing && host.problem == "This copy of Dracua has no daemon inside it.")
        #expect(runner.launched.isEmpty)

        let status = StatusItemController(client: client("/fake/none.sock"), panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer })
        await status.monitor.refresh()
        status.hostProblem = host.problem
        #expect(status.healthText == "The daemon is not running. This copy of Dracua has no daemon inside it.")
    }

    @Test func aFailedStartAndASurpriseExitAreReported() async {
        let failing = host(FakeRunner(fails: true), helper: helper)
        await failing.start()
        #expect(failing.state == .failed("No permission to run it."))

        let runner = FakeRunner(), host = host(runner, helper: helper)
        await host.start()
        await withCheckedContinuation { done in
            host.onChange = { done.resume() }
            runner.exit(9)
        }
        host.onChange = nil
        #expect(host.state == .exited(9) && host.humanControl == nil && host.problem?.contains("status 9") == true)
        host.stop()
        #expect(runner.child.calls.isEmpty)
    }

    @Test func aQuitDuringTheCheckStartsNothing() async {
        final class Box: @unchecked Sendable { @MainActor var host: DaemonHostController? }
        let box = Box(), runner = FakeRunner()
        let host = DaemonHostController(socketPath: "/fake/d.sock", helper: helper, runner: runner) {
            await MainActor.run { box.host?.stop() }
            return false
        }
        box.host = host
        await host.start()
        box.host = nil
        #expect(host.state == .stopped && runner.launched.isEmpty)
    }

    /// The real runner, with a harmless system command in place of the daemon.
    @Test func theSystemRunnerPipesStdinAndEndsARealChildFromTheMainThread() throws {
        let token = DaemonHostController.generateHumanToken()
        let reader = try SystemProcessRunner().run(
            URL(fileURLWithPath: "/bin/sh"),
            arguments: ["-c", "IFS= read -r tok && [ \"${#tok}\" -eq 64 ]"],
            stdinData: Data((token + "\n").utf8)
        ) { _ in }
        #expect(reader.waitForExit(seconds: 5) && !reader.isRunning)

        let child = try SystemProcessRunner().run(URL(fileURLWithPath: "/bin/sleep"), arguments: ["30"]) { _ in }
        #expect(child.isRunning && !child.waitForExit(seconds: 0))
        child.terminate()
        #expect(child.waitForExit(seconds: 5) && !child.isRunning)
        #expect(throws: (any Error).self) { try SystemProcessRunner().run(URL(fileURLWithPath: "/nonexistent/dracua"), arguments: []) { _ in } }
    }
}
