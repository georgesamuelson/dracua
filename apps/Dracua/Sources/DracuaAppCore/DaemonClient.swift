import Foundation

public enum DaemonError: Error, Equatable, CustomStringConvertible {
    /// Nothing was sent.
    case offline(String)
    /// The request was sent, and no whole answer came back. The daemon may have acted on it.
    case noAnswer
    case badReply(String)
    case unsupported(method: String)
    case refused(code: String, message: String, hint: String)
    case failed(String)

    public var description: String {
        switch self {
        case .offline(let why): why
        case .noAnswer: "The daemon did not answer, so the result is unknown."
        case .badReply(let why), .failed(let why): displaySafe(why)
        case .unsupported(let method): "This daemon does not support \(displaySafe(method))."
        case .refused(let code, let message, let hint): "\(displaySafe(message)) (\(displaySafe(code))). \(displaySafe(hint))"
        }
    }
}

/// Talks to the local daemon over its owner-only Unix socket, one JSON line each way.
///
/// Every call opens its own connection, because the daemon closes one that is idle for 10 seconds. A
/// restarted daemon is therefore found again by the next call.
public struct DaemonClient: Sendable {
    /// The same as the daemon's `MAX_IPC_FRAME_BYTES`.
    static let maxReplyBytes = 4_194_304

    public let socketPath: String
    public let timeoutMs: UInt64
    public let doctorHelper: URL?

    public init(socketPath: String = Self.defaultSocketPath(), timeoutMs: UInt64 = 10_000, doctorHelper: URL? = Self.bundledHelper()) {
        self.socketPath = socketPath
        self.timeoutMs = timeoutMs
        self.doctorHelper = doctorHelper
    }

    /// The same order as the daemon's `default_socket_path`.
    public static func defaultSocketPath(_ environment: [String: String] = ProcessInfo.processInfo.environment) -> String {
        func value(_ name: String) -> String? { environment[name].flatMap { $0.isEmpty ? nil : $0 } }
        func folder(_ path: String) -> String { path.hasSuffix("/") ? String(path.dropLast()) : path }
        if let path = value("DRACUA_SOCKET") { return path }
        if let path = value("TMPDIR") { return folder(path) + "/dracua.sock" }
        if let path = value("HOME") { return folder(path) + "/Library/Caches/dracua/dracua.sock" }
        return "/tmp/dracua.sock"
    }

    /// Derives the sibling human-control Unix socket path from the main daemon socket filename
    /// (synced with `dracua.daemon.human_socket_path_for`) so two daemons in the same directory
    /// never collide on one fixed `dracua-human.sock` name.
    public static func defaultHumanSocketPath(for socketPath: String) -> String {
        let trimmed = socketPath.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return "dracua-human.sock" }
        let ns = trimmed as NSString
        let dir = ns.deletingLastPathComponent
        let base = ns.lastPathComponent
        let humanBase: String
        if base.isEmpty || base == "/" {
            humanBase = "dracua-human.sock"
        } else if base.hasSuffix(".sock"), base.count > 5 {
            humanBase = String(base.dropLast(5)) + "-human.sock"
        } else {
            humanBase = base + "-human.sock"
        }
        if dir.isEmpty { return humanBase }
        if dir == "/" { return "/" + humanBase }
        return dir + "/" + humanBase
    }

    /// The command line inside the app bundle. It is not in `Contents/MacOS`, where a disk that ignores case
    /// could confuse it with the app. There is no search of `PATH`.
    public static func bundledHelper() -> URL? {
        let file = Bundle.main.bundleURL.appendingPathComponent("Contents/Helpers/dracua")
        return FileManager.default.isExecutableFile(atPath: file.path) ? file : nil
    }

    // MARK: Methods

    public func ps() async throws -> [SessionSummary] { try await call("ps") }

    public func start(_ manifest: SessionManifest) async throws -> StartedSession {
        struct Params: Encodable { let manifest: SessionManifest }
        return try await call("start", params: Params(manifest: manifest))
    }

    public func stop(sessionId: String, callerToken: String) async throws -> StopResult {
        try await call("stop", sessionId: sessionId, callerToken: callerToken, params: StopParams(panic: false))
    }

    /// Stops every session. It needs no caller token, and gets more time, because browsers have to close.
    public func panicStop() async throws -> PanicReport {
        let done: StopResult = try await call("stop", params: StopParams(panic: true), timeoutMs: max(timeoutMs, 30_000))
        guard done.stopped, let sessions = done.sessions, let tokens = done.tokens, let leases = done.leases, let browsers = done.browsers
        else { throw DaemonError.badReply("The daemon did not confirm the panic stop.") }
        return PanicReport(sessions: sessions, tokens: tokens, leases: leases, browsers: browsers)
    }

    public func inspect(sessionId: String, callerToken: String, target: WindowTarget) async throws -> WindowSnapshot {
        struct Params: Encodable { let target: WindowTarget }
        return try await call("inspect", sessionId: sessionId, callerToken: callerToken, params: Params(target: target))
    }

    public func capture(sessionId: String, callerToken: String, target: WindowTarget, maxImageEdge: Int = 1280) async throws -> CaptureFacts {
        struct Params: Encodable { let target: WindowTarget; let maxImageEdge: Int }
        return try await call("capture", sessionId: sessionId, callerToken: callerToken, params: Params(target: target, maxImageEdge: maxImageEdge))
    }

    /// Runs `dracua doctor --json`, which only reads. The daemon has no method for this.
    public func doctor() async throws -> DoctorReport {
        guard let doctorHelper else { throw DaemonError.failed("The dracua command is not in this app, so permissions were not checked.") }
        return try DoctorReport.parse(try await offMain { try runDoctor(doctorHelper) })
    }

    // MARK: The wire

    private struct StopParams: Encodable { let panic: Bool }
    private struct NoParams: Encodable {}

    private struct Request<Params: Encodable>: Encodable {
        let id: UInt64
        let method: String
        let sessionId: String?
        let callerToken: String?
        let params: Params?
    }

    private struct Reply: Decodable {
        struct Problem: Decodable {
            struct Hint: Decodable { let reason: String }
            let code: String
            let message: String
            let hint: Hint
        }
        let id: UInt64
        let ok: Bool
        let error: Problem?
        let message: String?
    }
    private struct Payload<Result: Decodable>: Decodable { let result: Result }

    private func call<Result: Decodable & Sendable>(_ method: String) async throws -> Result {
        try await call(method, params: NoParams?.none)
    }

    private func call<Params: Encodable, Result: Decodable & Sendable>(
        _ method: String, sessionId: String? = nil, callerToken: String? = nil, params: Params?, timeoutMs: UInt64? = nil
    ) async throws -> Result {
        let id = UInt64.random(in: 1...1_000_000_000)
        var frame = try Wire.encoder.encode(Request(id: id, method: method, sessionId: sessionId, callerToken: callerToken, params: params))
        frame.append(0x0A)
        let line = frame, path = socketPath, wait = timeoutMs ?? self.timeoutMs
        let data = try await offMain { try exchange(line, path: path, deadline: monotonicMs() + wait) }

        guard let reply = try? Wire.decoder.decode(Reply.self, from: data) else { throw DaemonError.badReply("The daemon sent an answer this app cannot read.") }
        // The daemon answers with id 0 when it could not read the request at all.
        guard reply.id == id || (reply.id == 0 && !reply.ok) else { throw DaemonError.badReply("The daemon answered a different request.") }
        guard reply.ok else {
            if let problem = reply.error { throw DaemonError.refused(code: problem.code, message: problem.message, hint: problem.hint.reason) }
            if reply.message == "unknown daemon method" { throw DaemonError.unsupported(method: method) }
            throw DaemonError.failed(reply.message ?? "The daemon refused, and gave no reason.")
        }
        guard let payload = try? Wire.decoder.decode(Payload<Result>.self, from: data) else {
            throw DaemonError.badReply("The daemon's answer to \(method) is missing something.")
        }
        return payload.result
    }
}

// MARK: Blocking work, off the main thread

func offMain<T: Sendable>(_ work: @escaping @Sendable () throws -> T) async throws -> T {
    try await withCheckedThrowingContinuation { done in
        DispatchQueue.global(qos: .userInitiated).async { done.resume(with: Result(catching: work)) }
    }
}

/// Sends one line and reads one line, on a new connection, before the deadline.
func exchange(_ line: Data, path: String, deadline: UInt64) throws -> Data {
    var address = sockaddr_un()
    address.sun_family = sa_family_t(AF_UNIX)
    let bytes = Array(path.utf8)
    guard !bytes.isEmpty, !bytes.contains(0), bytes.count < MemoryLayout.size(ofValue: address.sun_path)
    else { throw DaemonError.offline("The daemon's socket path is empty or too long.") }
    withUnsafeMutableBytes(of: &address.sun_path) { $0.copyBytes(from: bytes) }

    // Only this user's own, private socket is trusted.
    var info = stat()
    guard lstat(path, &info) == 0 else { throw DaemonError.offline("The daemon is not running.") }
    guard info.st_mode & S_IFMT == S_IFSOCK, info.st_uid == geteuid(), info.st_mode & 0o077 == 0
    else { throw DaemonError.offline("The daemon's socket is not private to you, so the app did not use it.") }

    let fd = socket(AF_UNIX, SOCK_STREAM, 0)
    guard fd >= 0 else { throw DaemonError.offline("The app could not open a socket.") }
    defer { close(fd) }
    var on: Int32 = 1
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, socklen_t(MemoryLayout<Int32>.size))
    guard fcntl(fd, F_SETFL, O_NONBLOCK) == 0, fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 else { throw DaemonError.offline("The app could not set up its socket.") }

    let status = withUnsafePointer(to: &address) {
        $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { connect(fd, $0, socklen_t(MemoryLayout<sockaddr_un>.size)) }
    }
    if status != 0 {
        guard errno == EINPROGRESS, ready(fd, POLLOUT, deadline) else { throw DaemonError.offline("The daemon is not running.") }
        var problem: Int32 = 0, size = socklen_t(MemoryLayout<Int32>.size)
        guard getsockopt(fd, SOL_SOCKET, SO_ERROR, &problem, &size) == 0, problem == 0 else { throw DaemonError.offline("The daemon is not running.") }
    }
    var peer = uid_t(), group = gid_t()
    guard getpeereid(fd, &peer, &group) == 0, peer == geteuid() else { throw DaemonError.offline("The daemon belongs to another user, so the app did not use it.") }

    var sent = 0
    while sent < line.count {
        guard ready(fd, POLLOUT, deadline) else { throw DaemonError.noAnswer }
        let n = line.withUnsafeBytes { write(fd, $0.baseAddress! + sent, line.count - sent) }
        if n > 0 { sent += n } else if errno != EAGAIN && errno != EINTR { throw DaemonError.noAnswer }
    }

    var reply = Data()
    var chunk = [UInt8](repeating: 0, count: 65_536)
    while true {
        guard ready(fd, POLLIN, deadline) else { throw DaemonError.noAnswer }
        let n = read(fd, &chunk, chunk.count)
        if n == 0 { throw DaemonError.noAnswer }
        if n < 0 {
            if errno == EAGAIN || errno == EINTR { continue }
            throw DaemonError.noAnswer
        }
        let end = chunk[..<n].firstIndex(of: 0x0A)
        guard reply.count + (end ?? n) <= DaemonClient.maxReplyBytes else { throw DaemonError.badReply("The daemon's answer is too large.") }
        reply.append(contentsOf: chunk[..<(end ?? n)])
        if end != nil { return reply }
    }
}

/// Waits until the socket is ready, or the deadline passes.
private func ready(_ fd: Int32, _ events: Int32, _ deadline: UInt64) -> Bool {
    while true {
        let now = monotonicMs()
        guard now < deadline else { return false }
        var item = pollfd(fd: fd, events: Int16(events), revents: 0)
        let n = poll(&item, 1, Int32(min(deadline - now, 60_000)))
        if n > 0 { return true }
        if n < 0 && errno != EINTR { return false }
    }
}

private func runDoctor(_ helper: URL) throws -> Data {
    let task = Process(), output = Pipe()
    task.executableURL = helper
    task.arguments = ["doctor", "--json"]
    task.standardInput = FileHandle.nullDevice
    task.standardOutput = output
    task.standardError = FileHandle.nullDevice
    do { try task.run() } catch { throw DaemonError.failed("The permission check could not start.") }
    let limit = DispatchWorkItem { [task] in task.terminate() }
    DispatchQueue.global().asyncAfter(deadline: .now() + 10, execute: limit)
    let data = output.fileHandleForReading.readDataToEndOfFile()
    task.waitUntilExit()
    limit.cancel()
    guard task.terminationReason == .exit, task.terminationStatus == 0 else { throw DaemonError.failed("The permission check did not finish.") }
    return data
}

// MARK: Watching the daemon

/// Asks the daemon for its sessions again and again, and notices when it goes away or comes back.
@MainActor public final class DaemonMonitor {
    public enum Link: Equatable, Sendable { case unknown, connected, offline(String) }

    public private(set) var link: Link = .unknown
    public private(set) var sessions: [SessionSummary] = []
    public private(set) var reconnects = 0
    public var onChange: (() -> Void)?
    /// Optional provider supplying the authenticated human-control channel when this app owns the
    /// daemon. When present, `refresh()` queries `human_ps` instead of unauthenticated `ps`.
    public var humanControlProvider: (() -> (any HumanControlChannel)?)?
    private let client: DaemonClient
    var socketPath: String { client.socketPath }
    private var wasConnected = false
    private var refreshing = false
    private var timer: Timer?

    public init(client: DaemonClient) { self.client = client }

    public func refresh() async {
        guard !refreshing else { return }
        refreshing = true
        defer { refreshing = false }
        do {
            if let hc = humanControlProvider?() {
                sessions = try await hc.ps()
            } else {
                sessions = try await client.ps()
            }
            if wasConnected, link != .connected { reconnects += 1 }
            wasConnected = true
            link = .connected
        } catch {
            // An old list would claim more than the app knows.
            sessions = []
            link = .offline(explain(error))
        }
        onChange?()
    }

    public func startWatching(every seconds: TimeInterval = 2) {
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: seconds, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { _ = Task { await self?.refresh() } }
        }
        Task { await refresh() }
    }

    public func stopWatching() {
        timer?.invalidate()
        timer = nil
    }
}
