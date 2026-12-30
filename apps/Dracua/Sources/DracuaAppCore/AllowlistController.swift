import AppKit

/// Shows a session's limits. The daemon reports only some of them, and it has no method to change a running
/// session, so this view has nothing to edit. It never restarts a session to get around that.
@MainActor public final class AllowlistController {
    public static let changeNote = ChannelUnavailable("changing a running session's limits").description

    private var panel: NSPanel?

    public init() {}

    /// `missingApps` is nil when nothing reported which apps lack Accessibility.
    public nonisolated static func lines(for session: SessionSummary, missingApps: [String]?) -> [String] {
        let missing = missingApps.map { $0.isEmpty ? "none" : $0.map { displaySafe($0) }.joined(separator: ", ") }
        return [
            "Session: \(displaySafe(session.sessionLabel))",
            "Background only: \(session.backgroundOnly ? "yes" : "no")",
            "Allowed apps: not reported by the daemon",
            "Denied apps: not reported by the daemon",
            "Highest rung: not reported by the daemon",
            "Apps without Accessibility: \(missing ?? "not reported")",
        ]
    }

    func show(session: SessionSummary, missingApps: [String]?) {
        panel?.close()
        let lines = Self.lines(for: session, missingApps: missingApps) + [Self.changeNote]
        panel = PanelStyle(hiddenFromScreenSharing: false, ignoresMouse: false, allSpacesAndFullScreen: false)
            .makePanel(title: "Limits (view only)", content: column(lines.map { textLine($0) }))
        panel?.center()
        panel?.orderFrontRegardless()
    }
}
