import AppKit

/// One event from a redacted session log, as `packages/core/trajectory.blood` writes it.
public struct ReplayEvent: Decodable, Equatable, Sendable {
    public let seq: UInt64
    public let monotonicOffsetMs: UInt64
    public let wallTimestampMs: UInt64
    public let sessionLabel: String
    public let sessionId: String
    public let kind: String
    public let stepSummary: String
    public let op: String?
    public let outcome: String?
    public let rung: String?
    public let refusalCode: String?
    public let imageSha256: String?
    public let redacted: Bool

    static let fields: Set<String> = [
        "seq", "monotonic_offset_ms", "wall_timestamp_ms", "session_label", "session_id", "kind", "step_summary",
        "op", "outcome", "rung", "refusal_code", "image_sha256", "redacted",
    ]
}

public enum ReplayError: Error, Equatable, CustomStringConvertible {
    case badLine(Int)
    case unknownField(line: Int)
    case outOfOrder(line: Int)
    case tooLarge

    public var description: String {
        switch self {
        case .badLine(let n): "Line \(n) is not a session event."
        // The field is not named or shown, because nothing has redacted it.
        case .unknownField(let n): "Line \(n) has a field this app does not know, so it was not shown."
        case .outOfOrder(let n): "Line \(n) is out of order."
        case .tooLarge: "The file is larger than 64 MiB."
        }
    }
}

/// A read-only timeline. It holds no daemon client, so it has nothing to run an action with.
@MainActor public final class ReplayController {
    public static let maxBytes = 64 * 1024 * 1024

    public private(set) var events: [ReplayEvent] = []
    public private(set) var position = 0
    private var panel: NSPanel?

    public init() {}

    public static func parse(_ data: Data) throws -> [ReplayEvent] {
        guard data.count <= maxBytes else { throw ReplayError.tooLarge }
        let decoder = JSONDecoder()
        decoder.keyDecodingStrategy = .convertFromSnakeCase
        var out: [ReplayEvent] = []
        for (i, line) in data.split(separator: 0x0A, omittingEmptySubsequences: false).enumerated() {
            if line.allSatisfy({ $0 == 0x20 || $0 == 0x0D || $0 == 0x09 }) { continue }
            guard let raw = try? JSONDecoder().decode([String: JSONValue].self, from: line) else { throw ReplayError.badLine(i + 1) }
            guard ReplayEvent.fields.isSuperset(of: raw.keys) else { throw ReplayError.unknownField(line: i + 1) }
            guard let event = try? decoder.decode(ReplayEvent.self, from: line) else { throw ReplayError.badLine(i + 1) }
            if let last = out.last, event.seq <= last.seq { throw ReplayError.outOfOrder(line: i + 1) }
            out.append(event)
        }
        return out
    }

    /// Loads a file for viewing. A file with one bad line shows nothing.
    public func load(_ file: URL) throws {
        events = []
        position = 0
        let handle = try FileHandle(forReadingFrom: file)
        defer { try? handle.close() }
        events = try Self.parse(try handle.read(upToCount: Self.maxBytes + 1) ?? Data())
    }

    public var current: ReplayEvent? { events.indices.contains(position) ? events[position] : nil }

    public func move(by steps: Int) { position = min(max(position + steps, 0), max(events.count - 1, 0)) }

    public func line(at i: Int) -> String {
        let e = events[i]
        let wait = i == 0 ? 0 : e.monotonicOffsetMs - min(events[i - 1].monotonicOffsetMs, e.monotonicOffsetMs)
        let facts = [e.op, e.rung, e.outcome, e.refusalCode].compactMap { $0 }.map { displaySafe($0) }
        return ("\(e.seq)  +\(wait) ms  \(displaySafe(e.kind))  " + facts.joined(separator: "  ") + (e.redacted ? "  [redacted]" : "")).trimmingCharacters(in: .whitespaces)
    }

    /// Lets a person choose a file, and shows it.
    func chooseAndShow() {
        let picker = NSOpenPanel()
        picker.allowsMultipleSelection = false
        guard picker.runModal() == .OK, let file = picker.url else { return }
        var message: String?
        do { try load(file) } catch { message = explain(error) }
        let title = textLine("", bold: true), detail = textLine("")
        let refresh = { [weak self] in
            guard let self else { return }
            title.stringValue = message ?? (events.isEmpty ? "No events" : "\(position + 1) of \(events.count): \(line(at: position))")
            detail.stringValue = current.map { displaySafe($0.stepSummary, limit: 2000) } ?? ""
        }
        let back = ActionButton("Previous") { [weak self] in self?.move(by: -1); refresh() }
        let next = ActionButton("Next") { [weak self] in self?.move(by: 1); refresh() }
        refresh()
        detail.heightAnchor.constraint(equalToConstant: 220).isActive = true
        panel?.close()
        panel = PanelStyle(hiddenFromScreenSharing: false, ignoresMouse: false, allSpacesAndFullScreen: false)
            .makePanel(title: "Replay (view only)", content: column([title, detail, row([back, next])], width: 520))
        panel?.center()
        panel?.orderFrontRegardless()
    }
}
