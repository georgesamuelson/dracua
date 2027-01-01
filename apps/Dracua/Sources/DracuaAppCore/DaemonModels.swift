import Foundation

// The wire shapes from `contract/schema.json`. Enum values stay as plain text, so a new one is shown as it is.

/// Redacted caller-facing summary of a live browser target returned inside `human_ps` and `human_reveal`.
public struct BrowserTargetSummary: Codable, Equatable, Sendable {
    public let targetId, sessionId, profileMode: String
    public let startedAtMs: UInt64
    public let allowedDomains: [String]
    public let headless: Bool

    public init(targetId: String, sessionId: String, profileMode: String, startedAtMs: UInt64, allowedDomains: [String] = [], headless: Bool = true) {
        self.targetId = targetId; self.sessionId = sessionId; self.profileMode = profileMode
        self.startedAtMs = startedAtMs; self.allowedDomains = allowedDomains; self.headless = headless
    }

    public init(from decoder: any Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        targetId = try c.decode(String.self, forKey: .targetId); sessionId = try c.decode(String.self, forKey: .sessionId)
        profileMode = try c.decode(String.self, forKey: .profileMode); startedAtMs = try c.decode(UInt64.self, forKey: .startedAtMs)
        allowedDomains = try c.decodeIfPresent([String].self, forKey: .allowedDomains) ?? []
        headless = try c.decodeIfPresent(Bool.self, forKey: .headless) ?? true
    }
}

public struct SessionSummary: Codable, Equatable, Sendable {
    public let sessionLabel, sessionId, mode, state: String
    public let backgroundOnly: Bool
    public let createdAtMs, lastActivityMs: UInt64
    public let allowApps: [String]?
    public let maxActionsPerMinute, maxStepsPerBatch, idleTimeoutSeconds: UInt64?
    public let allowDestructive: Bool?
    public let browsers: [BrowserTargetSummary]?

    public init(
        sessionLabel: String, sessionId: String, mode: String, state: String, backgroundOnly: Bool,
        createdAtMs: UInt64, lastActivityMs: UInt64, allowApps: [String]? = nil,
        maxActionsPerMinute: UInt64? = nil, maxStepsPerBatch: UInt64? = nil,
        idleTimeoutSeconds: UInt64? = nil, allowDestructive: Bool? = nil, browsers: [BrowserTargetSummary]? = nil
    ) {
        self.sessionLabel = sessionLabel; self.sessionId = sessionId; self.mode = mode; self.state = state
        self.backgroundOnly = backgroundOnly; self.createdAtMs = createdAtMs; self.lastActivityMs = lastActivityMs
        self.allowApps = allowApps; self.maxActionsPerMinute = maxActionsPerMinute; self.maxStepsPerBatch = maxStepsPerBatch
        self.idleTimeoutSeconds = idleTimeoutSeconds; self.allowDestructive = allowDestructive; self.browsers = browsers
    }

    public var isActive: Bool { state == "active" }
}

/// Editable session limits sent to `human_update_limits`. Never carries `background_only` or `deny_apps`.
public struct SessionLimitsPatch: Encodable, Equatable, Sendable {
    public let allowApps: [String]?
    public let maxActionsPerMinute, maxStepsPerBatch, idleTimeoutSeconds: UInt64?
    public let allowDestructive: Bool?

    public init(allowApps: [String]? = nil, maxActionsPerMinute: UInt64? = nil, maxStepsPerBatch: UInt64? = nil, idleTimeoutSeconds: UInt64? = nil, allowDestructive: Bool? = nil) {
        self.allowApps = allowApps; self.maxActionsPerMinute = maxActionsPerMinute
        self.maxStepsPerBatch = maxStepsPerBatch; self.idleTimeoutSeconds = idleTimeoutSeconds; self.allowDestructive = allowDestructive
    }
}

/// The limits a new session asks for. Defaults to background-only mode.
public struct SessionManifest: Encodable, Equatable, Sendable {
    public let label: String
    public let mode: String
    public let allowApps: [String]
    public let backgroundOnly: Bool

    public init(label: String, allowApps: [String], backgroundOnly: Bool = true) {
        self.label = label
        self.mode = backgroundOnly ? "background" : "live_desktop"
        self.allowApps = allowApps
        self.backgroundOnly = backgroundOnly
    }
}

/// The daemon shows the caller token once. The app keeps it in memory only, and never prints it.
public struct StartedSession: Decodable, Equatable, Sendable, CustomStringConvertible, CustomDebugStringConvertible, CustomReflectable {
    public let session: SessionSummary
    public let callerToken: String

    public var description: String { "session \(session.sessionId)" }
    public var debugDescription: String { description }
    public var customMirror: Mirror { Mirror(self, children: ["session": session]) }
}

public struct StopResult: Decodable, Equatable, Sendable {
    public let stopped: Bool
    public let sessions, tokens, leases, browsers: UInt64?
    public init(stopped: Bool, sessions: UInt64? = nil, tokens: UInt64? = nil, leases: UInt64? = nil, browsers: UInt64? = nil) {
        self.stopped = stopped; self.sessions = sessions; self.tokens = tokens; self.leases = leases; self.browsers = browsers
    }
}

public struct PanicReport: Equatable, Sendable {
    public let sessions, tokens, leases, browsers: UInt64
    /// Nil means the daemon did not say. The contract has no field for it yet.
    public let substrates: UInt64?

    public init(sessions: UInt64, tokens: UInt64, leases: UInt64, browsers: UInt64, substrates: UInt64? = nil) {
        self.sessions = sessions
        self.tokens = tokens
        self.leases = leases
        self.browsers = browsers
        self.substrates = substrates
    }
}

public struct WindowTarget: Encodable, Equatable, Sendable {
    public let kind = "window"
    public let pid: UInt64
    public let windowId: UInt64

    public init(pid: UInt64, windowId: UInt64) {
        self.pid = pid
        self.windowId = windowId
    }
}

/// The parts of a window snapshot that the app can show.
public struct WindowSnapshot: Decodable, Equatable, Sendable {
    public let viewId: String
    public let windowId: UInt64
    public let windowTitle: String?
    public let treeText: String?
    public let truncated: Bool
}

/// Facts about one capture. The image itself is left out, because the app has no use for it.
public struct CaptureFacts: Decodable, Equatable, Sendable {
    public let captureId: String
    public let mimeType: String
    public let width: UInt64
    public let height: UInt64
    public let imageSha256: String
}

/// What `dracua doctor --json` prints.
public struct DoctorReport: Decodable, Equatable, Sendable {
    public let accessibilityScope: String
    public let screenRecording: String
    public let directCapture: String
    public let codesignKind: String
    public let bundleId: String
    /// Nil means the command did not say. It never means that no app is missing.
    public let authorizedTargetsMissing: [String]?

    public static func parse(_ data: Data) throws -> DoctorReport {
        do { return try Wire.decoder.decode(DoctorReport.self, from: data) }
        catch { throw DaemonError.badReply("The permission check gave an answer this app cannot read.") }
    }
}

/// Active or completed human browser handoff returned by the authenticated human control socket.
public struct BrowserHandoff: Codable, Equatable, Sendable {
    public let handoffId: String
    public let sessionId: String
    public let targetId: String
    public let tabId: String?
    public let reason: String
    public let message: String?
    public let url: String?
    public let status: String
    public let humanConfirmed: Bool
    public let startedAtMs: UInt64
    public let confirmedAtMs: UInt64?
    public let resumedAtMs: UInt64?

    public init(
        handoffId: String,
        sessionId: String,
        targetId: String,
        tabId: String? = nil,
        reason: String,
        message: String? = nil,
        url: String? = nil,
        status: String,
        humanConfirmed: Bool = false,
        startedAtMs: UInt64 = 1,
        confirmedAtMs: UInt64? = nil,
        resumedAtMs: UInt64? = nil
    ) {
        self.handoffId = handoffId
        self.sessionId = sessionId
        self.targetId = targetId
        self.tabId = tabId
        self.reason = reason
        self.message = message
        self.url = url
        self.status = status
        self.humanConfirmed = humanConfirmed
        self.startedAtMs = startedAtMs
        self.confirmedAtMs = confirmedAtMs
        self.resumedAtMs = resumedAtMs
    }

    public var isWaitingForHuman: Bool { status == "waiting_for_human" }
}

/// One active blocking browser handoff paired with its owning session label.
public struct HumanHandoffEntry: Codable, Equatable, Sendable {
    public let sessionLabel: String
    public let handoff: BrowserHandoff

    public init(sessionLabel: String, handoff: BrowserHandoff) {
        self.sessionLabel = sessionLabel
        self.handoff = handoff
    }

    public var isWaitingForHuman: Bool { handoff.isWaitingForHuman }
}

/// Receipt returned when the daemon mints a persistent Chrome profile grant.
public struct ProfileGrantReceipt: Codable, Equatable, Sendable {
    public let grantId: String
    public let sessionId: String
    public let profileName: String
    public let allowedDomains: [String]
    public let allowVisible: Bool
    public let expiresAtMs: UInt64

    public init(
        grantId: String,
        sessionId: String,
        profileName: String,
        allowedDomains: [String],
        allowVisible: Bool,
        expiresAtMs: UInt64
    ) {
        self.grantId = grantId
        self.sessionId = sessionId
        self.profileName = profileName
        self.allowedDomains = allowedDomains
        self.allowVisible = allowVisible
        self.expiresAtMs = expiresAtMs
    }
}

/// Pending human approval kind queued by the daemon for push presentation.
public enum PendingApprovalKind: String, Codable, Equatable, Sendable {
    case foreground, destructive
    case persistentProfile = "persistent_profile"
}

/// Pending human approval ticket returned by `human_list_approvals`.
public struct PendingApproval: Codable, Equatable, Sendable {
    public let approvalRequestId, sessionId, sessionLabel: String
    public let kind: PendingApprovalKind
    public let summary: String
    public let scope, profileName: String?
    public let requestedDomains: [String]
    public let requestedVisible: Bool
    public let createdAtMs, expiresAtMs: UInt64

    public init(
        approvalRequestId: String, sessionId: String, sessionLabel: String, kind: PendingApprovalKind,
        summary: String, scope: String? = nil, profileName: String? = nil,
        requestedDomains: [String] = [], requestedVisible: Bool = false, createdAtMs: UInt64, expiresAtMs: UInt64
    ) {
        self.approvalRequestId = approvalRequestId; self.sessionId = sessionId; self.sessionLabel = sessionLabel
        self.kind = kind; self.summary = summary; self.scope = scope; self.profileName = profileName
        self.requestedDomains = requestedDomains; self.requestedVisible = requestedVisible
        self.createdAtMs = createdAtMs; self.expiresAtMs = expiresAtMs
    }

    public init(from decoder: any Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        approvalRequestId = try c.decode(String.self, forKey: .approvalRequestId); sessionId = try c.decode(String.self, forKey: .sessionId)
        sessionLabel = try c.decode(String.self, forKey: .sessionLabel); kind = try c.decode(PendingApprovalKind.self, forKey: .kind)
        summary = try c.decode(String.self, forKey: .summary); scope = try c.decodeIfPresent(String.self, forKey: .scope)
        profileName = try c.decodeIfPresent(String.self, forKey: .profileName)
        requestedDomains = try c.decodeIfPresent([String].self, forKey: .requestedDomains) ?? []
        requestedVisible = try c.decodeIfPresent(Bool.self, forKey: .requestedVisible) ?? false
        createdAtMs = try c.decode(UInt64.self, forKey: .createdAtMs); expiresAtMs = try c.decode(UInt64.self, forKey: .expiresAtMs)
    }
}

/// Decision returned by `human_decide_approval`.
public struct HumanApprovalDecision: Decodable, Equatable, Sendable {
    public let approvalRequestId, sessionId: String
    public let kind: PendingApprovalKind
    public let approved: Bool
    public let foregroundGrantId, confirmToken: String?
    public let profileGrant: ProfileGrantReceipt?
    public let expiresAtMs: UInt64?

    public init(
        approvalRequestId: String, sessionId: String, kind: PendingApprovalKind, approved: Bool,
        foregroundGrantId: String? = nil, confirmToken: String? = nil, profileGrant: ProfileGrantReceipt? = nil, expiresAtMs: UInt64? = nil
    ) {
        self.approvalRequestId = approvalRequestId; self.sessionId = sessionId; self.kind = kind; self.approved = approved
        self.foregroundGrantId = foregroundGrantId; self.confirmToken = confirmToken
        self.profileGrant = profileGrant; self.expiresAtMs = expiresAtMs
    }
}

/// Result returned by `human_takeover`.
public struct HumanTakeoverResult: Decodable, Equatable, Sendable {
    public let sessionId, sessionLabel: String
    public let paused: Bool
    public let revokedViews, revokedCaptures, revokedForegroundGrants, revokedLeases, clearedPendingApprovals: UInt64

    public init(
        sessionId: String, sessionLabel: String, paused: Bool, revokedViews: UInt64 = 0,
        revokedCaptures: UInt64 = 0, revokedForegroundGrants: UInt64 = 0, revokedLeases: UInt64 = 0, clearedPendingApprovals: UInt64 = 0
    ) {
        self.sessionId = sessionId; self.sessionLabel = sessionLabel; self.paused = paused
        self.revokedViews = revokedViews; self.revokedCaptures = revokedCaptures
        self.revokedForegroundGrants = revokedForegroundGrants; self.revokedLeases = revokedLeases
        self.clearedPendingApprovals = clearedPendingApprovals
    }
}

/// Result returned by `human_reveal`.
public struct HumanRevealResult: Decodable, Equatable, Sendable {
    public let kind, sessionId: String
    public let revealed: Bool
    public let windowId: UInt64?
    public let browser: BrowserTargetSummary?
    public let urls: [String]

    public init(kind: String, sessionId: String, revealed: Bool, windowId: UInt64? = nil, browser: BrowserTargetSummary? = nil, urls: [String] = []) {
        self.kind = kind; self.sessionId = sessionId; self.revealed = revealed
        self.windowId = windowId; self.browser = browser; self.urls = urls
    }

    private enum CodingKeys: String, CodingKey { case kind, sessionId, revealed, windowId, browser, urls }

    public init(from decoder: any Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        kind = try c.decode(String.self, forKey: .kind); sessionId = try c.decode(String.self, forKey: .sessionId)
        revealed = try c.decode(Bool.self, forKey: .revealed); windowId = try c.decodeIfPresent(UInt64.self, forKey: .windowId)
        browser = try c.decodeIfPresent(BrowserTargetSummary.self, forKey: .browser)
        urls = try c.decodeIfPresent([String].self, forKey: .urls) ?? []
    }
}

enum Wire {
    static var decoder: JSONDecoder {
        let decoder = JSONDecoder()
        decoder.keyDecodingStrategy = .convertFromSnakeCase
        return decoder
    }

    static var encoder: JSONEncoder {
        let encoder = JSONEncoder()
        encoder.keyEncodingStrategy = .convertToSnakeCase
        return encoder
    }
}
