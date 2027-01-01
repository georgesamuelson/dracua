import Foundation

/// One scheduled session. Each run opens its own labeled session, with its own limits.
public struct ScheduledSession: Equatable, Sendable {
    public let id: String
    public let manifest: SessionManifest
    public let cadence: String
    public let nextRunMs: UInt64?
    public let lastResult: String?
    public init(id: String, manifest: SessionManifest, cadence: String, nextRunMs: UInt64?, lastResult: String?) {
        self.id = id
        self.manifest = manifest
        self.cadence = cadence
        self.nextRunMs = nextRunMs
        self.lastResult = lastResult
    }
}

public protocol ScheduleFeed: Sendable { func list() async throws -> [ScheduledSession] }

public struct NoScheduleFeed: ScheduleFeed {
    public init() {}
    public func list() async throws -> [ScheduledSession] { throw ChannelUnavailable("schedules") }
}

/// Shows what the daemon will run. The daemon owns the timing, and the app never starts a run itself.
@MainActor public final class ScheduleController {
    public private(set) var schedules: [ScheduledSession] = []
    public private(set) var problem: String?
    private var problemIsUnavailable = false
    private let feed: any ScheduleFeed

    public init(feed: any ScheduleFeed = NoScheduleFeed()) { self.feed = feed }

    /// False when there are no schedules and no live schedule feed (or no error yet), so the popover
    /// omits an empty unsupported Schedules section.
    public var shouldDisplay: Bool {
        if !schedules.isEmpty { return true }
        guard problem != nil else { return false }
        return !problemIsUnavailable
    }

    public func refresh() async {
        do {
            schedules = try await feed.list().sorted { ($0.nextRunMs ?? .max, $0.id) < ($1.nextRunMs ?? .max, $1.id) }
            problem = nil
            problemIsUnavailable = false
        } catch {
            schedules = []
            problem = explain(error)
            if error is ChannelUnavailable {
                problemIsUnavailable = true
            } else if case DaemonError.unsupported = error {
                problemIsUnavailable = true
            } else {
                problemIsUnavailable = false
            }
        }
    }

    public var lines: [String] {
        if let problem { return [problem] }
        if schedules.isEmpty { return ["No schedules"] }
        return schedules.map { item in
            let next = item.nextRunMs.map { Date(timeIntervalSince1970: Double($0) / 1000).formatted(date: .abbreviated, time: .shortened) }
            return "\(displaySafe(item.manifest.label)):\(displaySafe(item.cadence)), next \(next ?? "not planned"), last \(displaySafe(item.lastResult ?? "never run"))"
        }
    }
}
