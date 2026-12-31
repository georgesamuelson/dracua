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
    func run(_ program: URL, arguments: [String], stdinData: Data?, onExit: @escaping @Sendable (Int32) -> Void) throws -> any HostedProcess
}

public extension ProcessRunner {
    func run(_ program: URL, arguments: [String], onExit: @escaping @Sendable (Int32) -> Void) throws -> any HostedProcess {
        try run(program, arguments: arguments, stdinData: nil, onExit: onExit)
    }
}

/// Runs the bundled daemon as a child of this app, so macOS asks for, and checks, the app's own permissions.
/// A daemon that already answers is used as it is, and is never stopped by this app.
@MainActor public final class DaemonHostController {
    public enum State: Equatable, Sendable {
        case idle, checking, reusing, running, helperMissing, failed(String), exited(Int32), stopped
    }

    public private(set) var state: State = .idle { didSet { onChange?() } }
    public var onChange: (() -> Void)?
    public let humanSocketPath: String
    /// Only exposed when this app owns a running child daemon (`state == .running`).
    /// Returns `nil` when reusing an external daemon or when stopped, failing closed.
    public var humanControl: HumanControlClient? { state == .running ? activeHumanControl : nil }

    private let socketPath: String
    private let helper: URL?
    private let runner: any ProcessRunner
    private let graceSeconds: Double
    private let shutdownTimeoutMs: UInt64
    private let registerShared: Bool
    private let isLive: @Sendable () async -> Bool
    private var child: (any HostedProcess)?
    private var activeHumanControl: HumanControlClient?

    public static let defaultShutdownTimeoutMs: UInt64 = 2_000

    private struct ShutdownRequest: Encodable {
        let id: UInt64
        let method: String
    }

    private struct ShutdownReply: Decodable {
        let id: UInt64
        let ok: Bool
    }

    public static func defaultHumanSocketPath(for socketPath: String) -> String {
        DaemonClient.defaultHumanSocketPath(for: socketPath)
    }

    /// Generates a fresh 32-byte (64-hex-character) random in-memory capability secret with zero
    /// external dependencies. Never written to disk, argv, or the environment.
    public static func generateHumanToken() -> String {
        var rng = SystemRandomNumberGenerator()
        let hex: [UInt8] = Array("0123456789abcdef".utf8)
        var out: [UInt8] = []
        out.reserveCapacity(64)
        for _ in 0..<4 {
            let word = rng.next()
            for shift in stride(from: 60, through: 0, by: -4) {
                let nibble = Int((word >> shift) & 0x0F)
                out.append(hex[nibble])
            }
        }
        return String(decoding: out, as: UTF8.self)
    }

    init(
        socketPath: String,
        humanSocketPath: String? = nil,
        helper: URL?,
        runner: any ProcessRunner,
        graceSeconds: Double = 2,
        shutdownTimeoutMs: UInt64 = DaemonHostController.defaultShutdownTimeoutMs,
        registerShared: Bool = false,
        isLive: @escaping @Sendable () async -> Bool
    ) {
        self.socketPath = socketPath
        self.humanSocketPath = humanSocketPath ?? Self.defaultHumanSocketPath(for: socketPath)
        self.helper = helper
        self.runner = runner
        self.graceSeconds = graceSeconds
        self.shutdownTimeoutMs = shutdownTimeoutMs
        self.registerShared = registerShared
        self.isLive = isLive
    }

    public convenience init(
        client: DaemonClient,
        humanSocketPath: String? = nil,
        runner: any ProcessRunner = SystemProcessRunner()
    ) {
        let probe = DaemonClient(socketPath: client.socketPath, timeoutMs: 2_000, doctorHelper: nil)
        self.init(
            socketPath: client.socketPath,
            humanSocketPath: humanSocketPath,
            helper: client.doctorHelper,
            runner: runner,
            registerShared: true
        ) { await Self.answers(probe) }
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
        clearHumanControl()
        state = .checking
        let live = await isLive()
        guard state == .checking else { return }
        if live { state = .reusing; return }
        guard let helper else { state = .helperMissing; return }
        let token = Self.generateHumanToken()
        let stdinPayload = Data((token + "\n").utf8)
        let args = [
            "daemon",
            "--socket", socketPath,
            "--human-socket", humanSocketPath,
            "--human-token-stdin",
        ]
        do {
            child = try runner.run(helper, arguments: args, stdinData: stdinPayload) { [weak self] status in
                Task { @MainActor in self?.childExited(status) }
            }
            let hc = HumanControlClient(socketPath: humanSocketPath, humanToken: token)
            activeHumanControl = hc
            state = .running
            if registerShared {
                HostedHumanControlRegistry.register(hc, for: socketPath, owner: ObjectIdentifier(self))
            }
        } catch {
            clearHumanControl()
            state = .failed(explain(error))
        }
    }

    private func clearHumanControl() {
        activeHumanControl = nil
        if registerShared {
            HostedHumanControlRegistry.unregister(for: socketPath, owner: ObjectIdentifier(self))
        }
    }

    private func childExited(_ status: Int32) {
        guard state == .running else { return }
        child = nil
        clearHumanControl()
        state = .exited(status)
    }

    private static func requestShutdown(socketPath: String, timeoutMs: UInt64) -> Bool {
        let id = UInt64.random(in: 1...1_000_000_000)
        guard var frame = try? Wire.encoder.encode(ShutdownRequest(id: id, method: "shutdown")) else { return false }
        frame.append(0x0A)
        guard let data = try? exchange(frame, path: socketPath, deadline: monotonicMs() + timeoutMs),
              let reply = try? Wire.decoder.decode(ShutdownReply.self, from: data)
        else { return false }
        return reply.id == id && reply.ok
    }

    /// Ends the child before the app quits: a short-timeout authenticated `"human_shutdown"` RPC
    /// over the human control socket (falling back to `"shutdown"` on `dracua.sock` only when no
    /// human control client exists) for clean isolated browser teardown, then SIGTERM, a short wait,
    /// and SIGKILL if it still will not exit.
    public func stop() {
        let old = child
        let hc = activeHumanControl
        child = nil
        clearHumanControl()
        state = .stopped
        guard let old, old.isRunning else { return }
        let requested: Bool
        if let hc {
            requested = hc.requestShutdown(timeoutMs: shutdownTimeoutMs)
        } else {
            requested = Self.requestShutdown(socketPath: socketPath, timeoutMs: shutdownTimeoutMs)
        }
        if requested {
            if !old.isRunning || old.waitForExit(seconds: graceSeconds) { return }
        }
        guard old.isRunning else { return }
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

    public func run(
        _ program: URL,
        arguments: [String],
        stdinData: Data?,
        onExit: @escaping @Sendable (Int32) -> Void
    ) throws -> any HostedProcess {
        let task = Process(), gone = DispatchSemaphore(value: 0)
        task.executableURL = program
        task.arguments = arguments
        var inputPipe: Pipe?
        if stdinData != nil {
            let pipe = Pipe()
            task.standardInput = pipe
            inputPipe = pipe
        } else {
            task.standardInput = FileHandle.nullDevice
        }
        task.standardOutput = FileHandle.nullDevice
        task.standardError = FileHandle.nullDevice
        task.terminationHandler = { gone.signal(); onExit($0.terminationStatus) }
        do {
            try task.run()
        } catch {
            if let pipe = inputPipe {
                try? pipe.fileHandleForReading.close()
                try? pipe.fileHandleForWriting.close()
            }
            throw error
        }
        if let pipe = inputPipe, let stdinData {
            try? pipe.fileHandleForReading.close()
            do {
                try pipe.fileHandleForWriting.write(contentsOf: stdinData)
            } catch {
                try? pipe.fileHandleForWriting.close()
                task.terminate()
                throw error
            }
            try? pipe.fileHandleForWriting.close()
        }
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
