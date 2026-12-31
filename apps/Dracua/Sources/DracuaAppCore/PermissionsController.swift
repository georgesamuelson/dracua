import Foundation

/// Shows what macOS allows. It reads only: it never asks macOS for a permission.
@MainActor public final class PermissionsController {
    public enum Level: Equatable, Sendable { case good, attention, info }
    public struct Row: Equatable, Sendable {
        public let title: String
        public let detail: String
        public let level: Level
    }

    public private(set) var report: DoctorReport?
    public private(set) var problem: String?
    private let client: DaemonClient

    public init(client: DaemonClient) { self.client = client }

    public func refresh() async {
        do { report = try await client.doctor(); problem = nil }
        catch { report = nil; problem = explain(error) }
    }

    public nonisolated static func rows(for report: DoctorReport) -> [Row] {
        [
            accessibility(report),
            consent("Screen Recording", report.screenRecording),
            directCapture(report.directCapture),
            signing(report.codesignKind),
            Row(title: "Checked as", detail: "\(report.bundleId.isEmpty ? "an unreported program" : displaySafe(report.bundleId)). A daemon started somewhere else can have different permissions.", level: .info),
        ]
    }

    private nonisolated static func accessibility(_ report: DoctorReport) -> Row {
        let title = "Accessibility"
        switch report.accessibilityScope {
        case "all_apps": return Row(title: title, detail: "allowed for every app", level: .good)
        case "per_app":
            let missing = report.authorizedTargetsMissing.map { $0.isEmpty ? "none missing" : "missing: " + $0.map { displaySafe($0) }.joined(separator: ", ") }
            return Row(title: title, detail: "allowed for some apps, \(missing ?? "and the missing ones were not reported")", level: .attention)
        case "none": return Row(title: title, detail: "off. Turn it on in System Settings, under Privacy & Security.", level: .attention)
        default: return other(title, report.accessibilityScope)
        }
    }

    private nonisolated static func directCapture(_ state: String) -> Row {
        if state == "not_determined" {
            return Row(
                title: "Direct capture",
                detail: "checked on first capture (no extra setting needed)",
                level: .info
            )
        }
        return consent("Direct capture", state)
    }

    private nonisolated static func consent(_ title: String, _ state: String) -> Row {
        switch state {
        case "granted": Row(title: title, detail: "allowed", level: .good)
        case "denied": Row(title: title, detail: "off. Turn it on in System Settings, under Privacy & Security.", level: .attention)
        case "required", "not_determined": Row(title: title, detail: "not allowed yet", level: .attention)
        default: other(title, state)
        }
    }

    private nonisolated static func signing(_ kind: String) -> Row {
        switch kind {
        case "developer_id", "certificate_leaf": Row(title: "Signing", detail: "stable, so permissions last after an update", level: .good)
        case "cdhash", "unsigned": Row(title: "Signing", detail: "changes with each build, so permissions can be lost", level: .attention)
        default: other("Signing", kind)
        }
    }

    private nonisolated static func other(_ title: String, _ value: String) -> Row {
        value == "not_applicable"
            ? Row(title: title, detail: "not needed here", level: .good)
            : Row(title: title, detail: "reported as \(displaySafe(value))", level: .attention)
    }
}
