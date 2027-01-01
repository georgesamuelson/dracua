import Foundation

/// Authenticated human-operator channel talking to the daemon's separate owner-only human socket.
public protocol HumanControlChannel: Sendable {
    func ps() async throws -> [SessionSummary]
    func start(_ manifest: SessionManifest) async throws -> StartedSession
    func shutdown() async throws -> Bool
    func stopSession(sessionId: String) async throws -> StopResult
    func updateLimits(sessionId: String, patch: SessionLimitsPatch) async throws -> SessionSummary
    func listApprovals() async throws -> [PendingApproval]
    func decideApproval(
        approvalRequestId: String,
        approved: Bool,
        allowedDomains: [String]?,
        ttlMs: UInt64?,
        allowVisible: Bool?,
        approvedBy: String
    ) async throws -> HumanApprovalDecision
    func takeover(sessionId: String, reason: String?) async throws -> HumanTakeoverResult
    func reveal(sessionId: String, windowId: UInt64?, targetId: String?, approvedBy: String) async throws -> HumanRevealResult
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

    public func stopSession(sessionId: String) async throws -> StopResult {
        struct Params: Encodable { let sessionId: String }
        return try await call("human_stop_session", params: Params(sessionId: sessionId))
    }

    public func updateLimits(sessionId: String, patch: SessionLimitsPatch) async throws -> SessionSummary {
        struct Params: Encodable {
            let sessionId: String
            let allowApps: [String]?
            let maxActionsPerMinute, maxStepsPerBatch, idleTimeoutSeconds: UInt64?
            let allowDestructive: Bool?
        }
        return try await call("human_update_limits", params: Params(
            sessionId: sessionId, allowApps: patch.allowApps, maxActionsPerMinute: patch.maxActionsPerMinute,
            maxStepsPerBatch: patch.maxStepsPerBatch, idleTimeoutSeconds: patch.idleTimeoutSeconds,
            allowDestructive: patch.allowDestructive
        ))
    }

    public func listApprovals() async throws -> [PendingApproval] {
        try await call("human_list_approvals", params: NoParams?.none)
    }

    public func decideApproval(
        approvalRequestId: String, approved: Bool, allowedDomains: [String]? = nil,
        ttlMs: UInt64? = nil, allowVisible: Bool? = nil, approvedBy: String = NSUserName()
    ) async throws -> HumanApprovalDecision {
        struct Params: Encodable {
            let approvalRequestId: String; let approved: Bool; let source, approvedBy: String
            let allowedDomains: [String]?; let ttlMs: UInt64?; let allowVisible: Bool?
        }
        let who = approvedBy.trimmingCharacters(in: .whitespacesAndNewlines)
        return try await call("human_decide_approval", params: Params(
            approvalRequestId: approvalRequestId, approved: approved, source: "menu_bar",
            approvedBy: who.isEmpty ? "local_operator" : who, allowedDomains: allowedDomains,
            ttlMs: ttlMs, allowVisible: allowVisible
        ))
    }

    public func takeover(sessionId: String, reason: String? = nil) async throws -> HumanTakeoverResult {
        struct Params: Encodable { let sessionId: String; let reason: String? }
        return try await call("human_takeover", params: Params(sessionId: sessionId, reason: reason))
    }

    public func reveal(
        sessionId: String, windowId: UInt64? = nil, targetId: String? = nil, approvedBy: String = NSUserName()
    ) async throws -> HumanRevealResult {
        struct Params: Encodable { let sessionId: String; let windowId: UInt64?; let targetId: String?; let source, approvedBy: String }
        let who = approvedBy.trimmingCharacters(in: .whitespacesAndNewlines)
        return try await call("human_reveal", params: Params(
            sessionId: sessionId, windowId: windowId, targetId: targetId,
            source: "menu_bar", approvedBy: who.isEmpty ? "local_operator" : who
        ))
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

/// Bridges `effectiveHumanControl` into `ApprovalController`, routing decisions to `human_decide_approval`.
public struct HumanControlApprovalChannel: ApprovalChannel {
    private let approvedBy: String
    private let provider: @MainActor @Sendable () -> (any HumanControlChannel)?

    public init(approvedBy: String = NSUserName(), provider: @escaping @MainActor @Sendable () -> (any HumanControlChannel)?) {
        let who = approvedBy.trimmingCharacters(in: .whitespacesAndNewlines)
        self.approvedBy = who.isEmpty ? "local_operator" : who
        self.provider = provider
    }

    public func send(_ choice: ApprovalChoice, requestId: String) async throws {
        guard let channel = await MainActor.run(body: { provider() }) else {
            throw ChannelUnavailable("approvals from the app")
        }
        _ = try await channel.decideApproval(
            approvalRequestId: requestId, approved: choice == .approveOnce,
            allowedDomains: nil, ttlMs: nil, allowVisible: nil, approvedBy: approvedBy
        )
    }
}

/// Bridges `effectiveHumanControl` into `OverlayController`, routing pause to `human_takeover` and
/// failing closed on resume because the daemon has no resume-after-takeover RPC yet.
public struct HumanControlHandoffChannel: HandoffChannel {
    private let provider: @MainActor @Sendable () -> (any HumanControlChannel)?
    public init(provider: @escaping @MainActor @Sendable () -> (any HumanControlChannel)?) { self.provider = provider }

    public func send(_ signal: HandoffSignal) async throws {
        switch signal {
        case .pauseGuestHid(let sessionId, let reason):
            guard let channel = await MainActor.run(body: { provider() }) else {
                throw ChannelUnavailable("takeover from the app. Use panic stop")
            }
            _ = try await channel.takeover(sessionId: sessionId, reason: reason)
        case .resumeGuestHid:
            throw ChannelUnavailable("resuming after takeover (stop the session to clear)")
        }
    }
}
