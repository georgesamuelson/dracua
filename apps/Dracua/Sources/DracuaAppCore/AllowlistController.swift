import AppKit

/// Shows and edits a session's limits. Editable fields persist via `human_update_limits` and never
/// send or loosen `background_only` or `deny_apps`.
@MainActor public final class AllowlistController {
    public static let changeNote = ChannelUnavailable("changing a running session's limits").description

    public private(set) var lastError: String?
    public private(set) var lastUpdatedSession: SessionSummary?
    public var onLimitsUpdated: (@MainActor () async -> Void)?
    private var panel: NSPanel?

    public init() {}

    /// `missingApps` is nil when nothing reported which apps lack Accessibility.
    public nonisolated static func lines(for session: SessionSummary, missingApps: [String]?) -> [String] {
        let missing = missingApps.map { $0.isEmpty ? "none" : $0.map { displaySafe($0) }.joined(separator: ", ") }
        let allowed = session.allowApps.map { $0.isEmpty ? "none" : $0.map { displaySafe($0) }.joined(separator: ", ") }
        let maxActions = session.maxActionsPerMinute.map(String.init) ?? "not reported by the daemon"
        let maxSteps = session.maxStepsPerBatch.map(String.init) ?? "not reported by the daemon"
        let idle = session.idleTimeoutSeconds.map(String.init) ?? "not reported by the daemon"
        let destructive = session.allowDestructive.map { $0 ? "yes" : "no" } ?? "not reported by the daemon"
        return [
            "Session: \(displaySafe(session.sessionLabel))",
            "Background only: \(session.backgroundOnly ? "yes" : "no")",
            "Allowed apps: \(allowed ?? "not reported by the daemon")",
            "Max actions/min: \(maxActions)",
            "Max steps/batch: \(maxSteps)",
            "Idle timeout (s): \(idle)",
            "Allow destructive: \(destructive)",
            "Denied apps: not reported by the daemon",
            "Apps without Accessibility: \(missing ?? "not reported")",
        ]
    }

    @discardableResult
    public func updateLimits(
        for session: SessionSummary, allowAppsText: String, maxActionsPerMinute: String,
        maxStepsPerBatch: String, idleTimeoutSeconds: String, allowDestructive: Bool, using channel: (any HumanControlChannel)?
    ) async -> SessionSummary? {
        guard let channel else { lastError = StatusItemController.restartForBrowserApprovalsNote; return nil }
        let allowApps = SessionStartController.parseAllowApps(allowAppsText)
        guard !allowApps.isEmpty else { lastError = "Enter at least one allowed app bundle ID."; return nil }
        func positive(_ raw: String, _ label: String) -> UInt64? {
            guard let v = UInt64(raw.trimmingCharacters(in: .whitespacesAndNewlines)), v > 0 else {
                lastError = "\(label) must be a positive integer."; return nil
            }
            return v
        }
        guard let actions = positive(maxActionsPerMinute, "Max actions/min"),
              let steps = positive(maxStepsPerBatch, "Max steps/batch"),
              let idle = positive(idleTimeoutSeconds, "Idle timeout (s)") else { return nil }
        let patch = SessionLimitsPatch(allowApps: allowApps, maxActionsPerMinute: actions, maxStepsPerBatch: steps, idleTimeoutSeconds: idle, allowDestructive: allowDestructive)
        do {
            let updated = try await channel.updateLimits(sessionId: session.sessionId, patch: patch)
            lastError = nil; lastUpdatedSession = updated; await onLimitsUpdated?(); return updated
        } catch {
            lastError = explain(error); return nil
        }
    }

    /// Builds the limits panel content view without presenting a live window.
    public func makeLimitsContentView(
        for session: SessionSummary, missingApps: [String]?,
        using channel: @escaping @MainActor () -> (any HumanControlChannel)? = { nil },
        onClose: @escaping @MainActor () -> Void = {}
    ) -> NSView {
        guard session.isActive && channel() != nil else {
            let note = session.isActive ? StatusItemController.restartForBrowserApprovalsNote : "Ended sessions are read-only."
            let views: [NSView] = (Self.lines(for: session, missingApps: missingApps) + [note]).map { textLine($0) } + [ActionButton("Close") { onClose() }]
            return column(views, width: StatusItemController.popoverWidth)
        }
        let fieldWidth = StatusItemController.popoverWidth - 24
        func makeField(_ value: String, id: String) -> NSTextField {
            let f = NSTextField(string: value); f.identifier = NSUserInterfaceItemIdentifier(id)
            f.translatesAutoresizingMaskIntoConstraints = false; f.widthAnchor.constraint(equalToConstant: fieldWidth).isActive = true
            return f
        }
        let allowField = makeField((session.allowApps ?? []).joined(separator: ", "), id: "limitsAllowAppsField")
        let actionsField = makeField(String(session.maxActionsPerMinute ?? 120), id: "limitsMaxActionsField")
        let stepsField = makeField(String(session.maxStepsPerBatch ?? 16), id: "limitsMaxStepsField")
        let idleField = makeField(String(session.idleTimeoutSeconds ?? 1800), id: "limitsIdleTimeoutField")
        let destructiveBox = NSButton(checkboxWithTitle: "Allow destructive actions (still requires approval)", target: nil, action: nil)
        destructiveBox.identifier = NSUserInterfaceItemIdentifier("limitsAllowDestructiveCheckbox")
        destructiveBox.state = (session.allowDestructive ?? false) ? .on : .off
        let missing = missingApps.map { $0.isEmpty ? "none" : $0.map { displaySafe($0) }.joined(separator: ", ") } ?? "not reported"
        let statusLine = textLine("Background only is read-only and cannot be loosened.")
        statusLine.identifier = NSUserInterfaceItemIdentifier("limitsStatusLine")
        let saveButton = ActionButton("Save limits") { [weak self] in
            guard let self else { return }
            let apps = allowField.stringValue, actions = actionsField.stringValue
            let steps = stepsField.stringValue, idle = idleField.stringValue, allowDest = destructiveBox.state == .on
            Task { @MainActor in
                if let updated = await self.updateLimits(for: session, allowAppsText: apps, maxActionsPerMinute: actions, maxStepsPerBatch: steps, idleTimeoutSeconds: idle, allowDestructive: allowDest, using: channel()) {
                    statusLine.stringValue = "Saved limits for \(displaySafe(updated.sessionLabel))."
                } else if let err = self.lastError { statusLine.stringValue = err }
            }
        }
        return column([
            textLine("Session: \(displaySafe(session.sessionLabel))", bold: true),
            textLine("Background only: \(session.backgroundOnly ? "yes" : "no") (read-only)"),
            textLine("Allowed apps (comma-separated bundle IDs)"), allowField,
            textLine("Max actions per minute"), actionsField,
            textLine("Max steps per batch"), stepsField,
            textLine("Idle timeout (seconds)"), idleField,
            destructiveBox, textLine("Apps without Accessibility: \(missing)"), statusLine,
            row([saveButton, ActionButton("Close") { onClose() }]),
        ], width: StatusItemController.popoverWidth)
    }

    func show(session: SessionSummary, missingApps: [String]?, using channel: @escaping @MainActor () -> (any HumanControlChannel)? = { nil }) {
        panel?.close()
        let content = makeLimitsContentView(for: session, missingApps: missingApps, using: channel) { [weak self] in self?.panel?.close() }
        panel = PanelStyle(hiddenFromScreenSharing: false, ignoresMouse: false, allSpacesAndFullScreen: false)
            .makePanel(title: session.isActive && channel() != nil ? "Limits" : "Limits (view only)", content: content)
        panel?.center(); panel?.orderFrontRegardless()
    }
}
