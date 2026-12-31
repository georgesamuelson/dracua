import Foundation

// The wire shapes from `contract/schema.json`. Enum values stay as plain text, so a new one is shown as it is.

public struct SessionSummary: Codable, Equatable, Sendable {
    public let sessionLabel: String
    public let sessionId: String
    public let mode: String
    public let state: String
    public let backgroundOnly: Bool
    public let createdAtMs: UInt64
    public let lastActivityMs: UInt64

    public var isActive: Bool { state == "active" }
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
    public let sessions: UInt64?
    public let tokens: UInt64?
    public let leases: UInt64?
    public let browsers: UInt64?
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
