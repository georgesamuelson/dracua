import Foundation

/// Authenticated human-operator channel talking to the daemon's separate owner-only human socket.
public protocol HumanControlChannel: Sendable {
    func ps() async throws -> [SessionSummary]
    func start(_ manifest: SessionManifest) async throws -> StartedSession
    func shutdown() async throws -> Bool
    func listHandoffs() async throws -> [HumanHandoffEntry]
    func confirmHandoff(sessionId: String, handoffId: String, approvedBy: String) async throws -> BrowserHandoff
    func grantPersistentProfile(
        sessionId: String,
        profileName: String,
        allowedDomains: [String],
        allowVisible: Bool,
        ttlMs: UInt64?,
        approvedBy: String
    ) async throws -> ProfileGrantReceipt
}

/// Owner-only (`0600`, `getpeereid == geteuid()`) Unix socket client for the daemon's separate
/// capability-authenticated human control socket. Holds the random capability secret in memory only
/// and omits it from `description`, `debugDescription`, and `Mirror`.
public struct HumanControlClient: HumanControlChannel, Sendable, CustomStringConvertible, CustomDebugStringConvertible, CustomReflectable {
    public let socketPath: String
    public let timeoutMs: UInt64
    private let humanToken: String

    public init(socketPath: String, humanToken: String, timeoutMs: UInt64 = 10_000) {
        self.socketPath = socketPath
        self.humanToken = humanToken
        self.timeoutMs = timeoutMs
    }

    public var description: String { "human control (\(socketPath))" }
    public var debugDescription: String { description }
    public var customMirror: Mirror { Mirror(self, children: ["socketPath": socketPath]) }

    public func ps() async throws -> [SessionSummary] {
        try await call("human_ps", params: NoParams?.none)
    }

    public func start(_ manifest: SessionManifest) async throws -> StartedSession {
        struct Params: Encodable { let manifest: SessionManifest }
        return try await call("human_start", params: Params(manifest: manifest))
    }

    public func shutdown() async throws -> Bool {
        struct Ack: Decodable { let shutdown: Bool }
        let ack: Ack = try await call("human_shutdown", params: NoParams?.none)
        return ack.shutdown
    }

    /// Sends a synchronous short-timeout authenticated `human_shutdown` RPC over the human control
    /// socket during app termination, returning `true` only when the daemon confirms `ok: true`.
    public func requestShutdown(timeoutMs: UInt64? = nil) -> Bool {
        let id = UInt64.random(in: 1...1_000_000_000)
        guard var frame = try? Wire.encoder.encode(
            Request<NoParams>(id: id, humanToken: humanToken, method: "human_shutdown", params: nil)
        ) else { return false }
        frame.append(0x0A)
        let wait = timeoutMs ?? self.timeoutMs
        guard let data = try? exchange(frame, path: socketPath, deadline: monotonicMs() + wait),
              let reply = try? Wire.decoder.decode(Reply.self, from: data)
        else { return false }
        return reply.id == id && reply.ok
    }

    public func listHandoffs() async throws -> [HumanHandoffEntry] {
        try await call("human_list_handoffs", params: NoParams?.none)
    }

    public func confirmHandoff(
        sessionId: String,
        handoffId: String,
        approvedBy: String = NSUserName()
    ) async throws -> BrowserHandoff {
        struct Params: Encodable {
            let sessionId: String
            let handoffId: String
            let source: String
            let approvedBy: String
        }
        return try await call(
            "human_confirm_handoff",
            params: Params(
                sessionId: sessionId,
                handoffId: handoffId,
                source: "menu_bar",
                approvedBy: approvedBy
            )
        )
    }

    public func grantPersistentProfile(
        sessionId: String,
        profileName: String,
        allowedDomains: [String],
        allowVisible: Bool,
        ttlMs: UInt64? = nil,
        approvedBy: String = NSUserName()
    ) async throws -> ProfileGrantReceipt {
        struct Params: Encodable {
            let sessionId: String
            let profileName: String
            let allowedDomains: [String]
            let allowVisible: Bool
            let ttlMs: UInt64?
            let source: String
            let approvedBy: String
        }
        return try await call(
            "human_grant_persistent_profile",
            params: Params(
                sessionId: sessionId,
                profileName: profileName,
                allowedDomains: allowedDomains,
                allowVisible: allowVisible,
                ttlMs: ttlMs,
                source: "menu_bar",
                approvedBy: approvedBy
            )
        )
    }

    // MARK: The wire

    private struct NoParams: Encodable {}

    private struct Request<Params: Encodable>: Encodable {
        let id: UInt64
        let humanToken: String
        let method: String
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

    private func call<Params: Encodable, Result: Decodable & Sendable>(
        _ method: String,
        params: Params?
    ) async throws -> Result {
        let id = UInt64.random(in: 1...1_000_000_000)
        var frame = try Wire.encoder.encode(
            Request(id: id, humanToken: humanToken, method: method, params: params)
        )
        frame.append(0x0A)
        let line = frame, path = socketPath, wait = timeoutMs
        let data = try await offMain { try exchange(line, path: path, deadline: monotonicMs() + wait) }

        guard let reply = try? Wire.decoder.decode(Reply.self, from: data) else {
            throw DaemonError.badReply("The daemon sent an answer this app cannot read.")
        }
        guard reply.id == id || (reply.id == 0 && !reply.ok) else {
            throw DaemonError.badReply("The daemon answered a different request.")
        }
        guard reply.ok else {
            if let problem = reply.error {
                throw DaemonError.refused(code: problem.code, message: problem.message, hint: problem.hint.reason)
            }
            if reply.message == "unknown human control method" {
                throw DaemonError.unsupported(method: method)
            }
            throw DaemonError.failed(reply.message ?? "The daemon refused, and gave no reason.")
        }
        guard let payload = try? Wire.decoder.decode(Payload<Result>.self, from: data) else {
            throw DaemonError.badReply("The daemon's answer to \(method) is missing something.")
        }
        return payload.result
    }
}

/// Process-local in-memory bridge connecting a running `DaemonHostController` to the app's
/// `StatusItemController` for the same daemon socket path, cleared immediately on stop or exit.
@MainActor final class HostedHumanControlRegistry {
    private struct Entry {
        let owner: ObjectIdentifier
        let client: HumanControlClient
    }

    private static var active: [String: Entry] = [:]
    private static var observers: [ObjectIdentifier: (socketPath: String, notify: @MainActor () -> Void)] = [:]

    static func register(_ client: HumanControlClient, for socketPath: String, owner: ObjectIdentifier) {
        active[socketPath] = Entry(owner: owner, client: client)
        notifyObservers(for: socketPath)
    }

    static func unregister(for socketPath: String, owner: ObjectIdentifier) {
        guard active[socketPath]?.owner == owner else { return }
        active.removeValue(forKey: socketPath)
        notifyObservers(for: socketPath)
    }

    static func client(for socketPath: String) -> HumanControlClient? {
        active[socketPath]?.client
    }

    static func observe(socketPath: String, owner: ObjectIdentifier, notify: @escaping @MainActor () -> Void) {
        observers[owner] = (socketPath, notify)
    }

    static func stopObserving(owner: ObjectIdentifier) {
        observers.removeValue(forKey: owner)
    }

    private static func notifyObservers(for socketPath: String) {
        for entry in observers.values where entry.socketPath == socketPath {
            entry.notify()
        }
    }
}
