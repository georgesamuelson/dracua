import Foundation

/// A child process that this app started.
public protocol HostedProcess: AnyObject, Sendable {
    var isRunning: Bool { get }
    /// Sends SIGTERM.
    func terminate()
    /// Sends SIGKILL.
    func kill()
    /// Blocks until the child exits, or the time is up. Returns whether it exited.
    func waitForExit(seconds: Double) -> Bool
}

public protocol ProcessRunner: Sendable {
    func run(_ program: URL, arguments: [String], onExit: @escaping @Sendable (Int32) -> Void) throws -> any HostedProcess
}

/// Runs the bundled daemon as a child of this app, so macOS asks for, and checks, the app's own permissions.
/// A daemon that already answers is used as it is, and is never stopped by this app.
@MainActor public final class DaemonHostController {
    public enum State: Equatable, Sendable {
        case idle, checking, reusing, running, helperMissing, failed(String), exited(Int32), stopped
    }

    public private(set) var state: State = .idle { didSet { onChange?() } }
    public var onChange: (() -> Void)?
    private let socketPath: String
    private let helper: URL?
    private let runner: any ProcessRunner
    private let graceSeconds: Double
    private let isLive: @Sendable () async -> Bool
    private var child: (any HostedProcess)?

    init(socketPath: String, helper: URL?, runner: any ProcessRunner, graceSeconds: Double = 2, isLive: @escaping @Sendable () async -> Bool) {
        self.socketPath = socketPath
        self.helper = helper
        self.runner = runner
        self.graceSeconds = graceSeconds
        self.isLive = isLive
    }

    public convenience init(client: DaemonClient, runner: any ProcessRunner = SystemProcessRunner()) {
        let probe = DaemonClient(socketPath: client.socketPath, timeoutMs: 2_000, doctorHelper: nil)
        self.init(socketPath: client.socketPath, helper: client.doctorHelper, runner: runner) { await Self.answers(probe) }
    }

    /// Only "nothing was sent" means that no daemon is there. A daemon that answers badly still holds the socket.
    static func answers(_ client: DaemonClient) async -> Bool {
        do { _ = try await client.ps() } catch DaemonError.offline { return false } catch {}
        return true
    }

    /// Starts the bundled daemon, unless one already answers. A quit is final, even during the check.
    public func start() async {
        switch state {
        case .idle, .helperMissing, .failed, .exited: break
        case .checking, .reusing, .running, .stopped: return
        }
        state = .checking
        let live = await isLive()
        guard state == .checking else { return }
        if live { state = .reusing; return }
        guard let helper else { state = .helperMissing; return }
        do {
            child = try runner.run(helper, arguments: ["daemon", "--socket", socketPath]) { [weak self] status in
                Task { @MainActor in self?.childExited(status) }
            }
            state = .running
        } catch { state = .failed(explain(error)) }
    }

    private func childExited(_ status: Int32) {
        guard state == .running else { return }
        child = nil
        state = .exited(status)
    }

    /// Ends the child before the app quits: SIGTERM, a short wait, and then SIGKILL.
    public func stop() {
        let old = child
        child = nil
        state = .stopped
        guard let old, old.isRunning else { return }
        old.terminate()
        if !old.waitForExit(seconds: graceSeconds) {
            old.kill()
            _ = old.waitForExit(seconds: 1)
        }
    }

    /// Why this app is not running a daemon, or nil when nothing is wrong.
    public var problem: String? {
        switch state {
        case .idle, .checking, .reusing, .running, .stopped: nil
        case .helperMissing: "This copy of Dracua has no daemon inside it."
        case .failed(let why): "The daemon could not start. \(why)"
        case .exited(let status): "The daemon stopped with status \(status). Quit and open Dracua to start it again."
        }
    }
}

public struct SystemProcessRunner: ProcessRunner {
    public init() {}

    public func run(_ program: URL, arguments: [String], onExit: @escaping @Sendable (Int32) -> Void) throws -> any HostedProcess {
        let task = Process(), gone = DispatchSemaphore(value: 0)
        task.executableURL = program
        task.arguments = arguments
        task.standardInput = FileHandle.nullDevice
        task.standardOutput = FileHandle.nullDevice
        task.standardError = FileHandle.nullDevice
        task.terminationHandler = { gone.signal(); onExit($0.terminationStatus) }
        try task.run()
        return SystemChild(task, gone)
    }
}

private final class SystemChild: HostedProcess, @unchecked Sendable {
    private let task: Process
    private let gone: DispatchSemaphore

    init(_ task: Process, _ gone: DispatchSemaphore) {
        self.task = task
        self.gone = gone
    }

    var isRunning: Bool { task.isRunning }
    func terminate() { task.terminate() }
    func kill() { if task.isRunning { Darwin.kill(task.processIdentifier, SIGKILL) } }
    func waitForExit(seconds: Double) -> Bool { gone.wait(timeout: .now() + seconds) == .success || !task.isRunning }
}
