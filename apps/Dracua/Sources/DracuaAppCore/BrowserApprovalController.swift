import AppKit

/// Manages 1-click browser handoff confirmations and persistent Chrome profile approvals over the
/// authenticated human control channel. Every mutating action is strictly gated by `ClickOrigin.isHuman`.
@MainActor public final class BrowserApprovalController: NSObject, NSWindowDelegate {
    public static let panelStyle = PanelStyle(
        hiddenFromScreenSharing: true,
        ignoresMouse: false,
        allSpacesAndFullScreen: true
    )

    public private(set) var handoffs: [HumanHandoffEntry] = []
    public private(set) var lastGrantReceipt: ProfileGrantReceipt?
    public private(set) var lastError: String?
    public var onChange: (() -> Void)?

    private var profilePanel: NSPanel?

    public var waitingHandoffs: [HumanHandoffEntry] {
        handoffs.filter(\.isWaitingForHuman)
    }

    public func refreshHandoffs(using channel: (any HumanControlChannel)?) async {
        guard let channel else {
            if !handoffs.isEmpty || lastError != nil {
                handoffs = []
                lastError = nil
                onChange?()
            }
            return
        }
        do {
            let fresh = try await channel.listHandoffs()
            handoffs = fresh
            lastError = nil
        } catch {
            handoffs = []
            lastError = explain(error)
        }
        onChange?()
    }

    /// Confirms a waiting browser handoff so the owning session may resume.
    /// Rejects any synthetic, accessibility, stale, or out-of-window click (`!origin.isHuman`).
    @discardableResult
    public func confirmHandoff(
        _ entry: HumanHandoffEntry,
        using channel: (any HumanControlChannel)?,
        origin: ClickOrigin,
        approvedBy: String = NSUserName()
    ) async -> Bool {
        guard origin.isHuman else {
            lastError = "Handoff confirmation requires a direct click."
            onChange?()
            return false
        }
        guard let channel else {
            lastError = StatusItemController.restartForBrowserApprovalsNote
            onChange?()
            return false
        }
        let who = approvedBy.trimmingCharacters(in: .whitespacesAndNewlines)
        let actor = who.isEmpty ? "local_operator" : who
        do {
            let confirmed = try await channel.confirmHandoff(
                sessionId: entry.handoff.sessionId,
                handoffId: entry.handoff.handoffId,
                approvedBy: actor
            )
            if let idx = handoffs.firstIndex(where: { $0.handoff.handoffId == entry.handoff.handoffId }) {
                handoffs[idx] = HumanHandoffEntry(sessionLabel: entry.sessionLabel, handoff: confirmed)
            }
            lastError = nil
            onChange?()
            return true
        } catch {
            lastError = explain(error)
            onChange?()
            return false
        }
    }

    /// Parses comma-separated domain allowlist input, trimming whitespace and deduplicating while
    /// preserving order.
    public static func parseAllowedDomains(_ raw: String) -> [String] {
        var seen: Set<String> = []
        var out: [String] = []
        for piece in raw.components(separatedBy: CharacterSet(charactersIn: ",\n\r")) {
            let cleaned = piece.trimmingCharacters(in: .whitespacesAndNewlines)
            if !cleaned.isEmpty, seen.insert(cleaned).inserted {
                out.append(cleaned)
            }
        }
        return out
    }

    /// Mints a persistent Chrome profile grant for one active session.
    /// Rejects any synthetic, accessibility, stale, or out-of-window click (`!origin.isHuman`).
    @discardableResult
    public func approvePersistentProfile(
        sessionId: String,
        profileName: String,
        domainsText: String,
        allowVisible: Bool,
        ttlMs: UInt64? = nil,
        using channel: (any HumanControlChannel)?,
        origin: ClickOrigin,
        approvedBy: String = NSUserName()
    ) async -> ProfileGrantReceipt? {
        guard origin.isHuman else {
            lastError = "Profile approval requires a direct click."
            onChange?()
            return nil
        }
        guard let channel else {
            lastError = StatusItemController.restartForBrowserApprovalsNote
            onChange?()
            return nil
        }
        let name = profileName.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty else {
            lastError = "Enter a profile name."
            onChange?()
            return nil
        }
        let domains = Self.parseAllowedDomains(domainsText)
        guard !domains.isEmpty else {
            lastError = "Enter at least one allowed domain."
            onChange?()
            return nil
        }
        let who = approvedBy.trimmingCharacters(in: .whitespacesAndNewlines)
        let actor = who.isEmpty ? "local_operator" : who
        do {
            let receipt = try await channel.grantPersistentProfile(
                sessionId: sessionId,
                profileName: name,
                allowedDomains: domains,
                allowVisible: allowVisible,
                ttlMs: ttlMs,
                approvedBy: actor
            )
            lastGrantReceipt = receipt
            lastError = nil
            onChange?()
            return receipt
        } catch {
            lastError = explain(error)
            onChange?()
            return nil
        }
    }

    public static func handoffHeadline(for entry: HumanHandoffEntry) -> String {
        "\(displaySafe(entry.sessionLabel)) · \(displaySafe(entry.handoff.reason))"
    }

    public static func handoffDetail(for entry: HumanHandoffEntry) -> String? {
        let parts = [entry.handoff.message, entry.handoff.url]
            .compactMap { $0?.trimmingCharacters(in: .whitespacesAndNewlines) }
            .filter { !$0.isEmpty }
            .map { displaySafe($0) }
        return parts.isEmpty ? nil : parts.joined(separator: " — ")
    }

    /// Opens a non-activating, screen-sharing-hidden panel to approve one persistent Chrome profile grant.
    /// Neither button is default, and "Approve once" requires a fresh direct hardware click in the panel.
    public func presentProfileApprovalPanel(
        for session: SessionSummary,
        using channel: @escaping @MainActor () -> (any HumanControlChannel)?
    ) {
        profilePanel?.close()

        let profileField = NSTextField(string: "")
        profileField.placeholderString = "work"
        profileField.translatesAutoresizingMaskIntoConstraints = false
        profileField.widthAnchor.constraint(equalToConstant: 336).isActive = true

        let domainsField = NSTextField(string: "")
        domainsField.placeholderString = "example.com, *.example.com"
        domainsField.translatesAutoresizingMaskIntoConstraints = false
        domainsField.widthAnchor.constraint(equalToConstant: 336).isActive = true

        let visibleCheckbox = NSButton(checkboxWithTitle: "Allow visible window", target: nil, action: nil)
        visibleCheckbox.state = .off

        let statusLine = textLine("A grant applies only to this session and its allowed domains.")
        let grantLine = textLine("")
        grantLine.isSelectable = true

        var latestGrantId: String?
        let copyButton = ActionButton("Copy") {
            guard let grantId = latestGrantId, !grantId.isEmpty else { return }
            NSPasteboard.general.clearContents()
            NSPasteboard.general.setString(grantId, forType: .string)
        }
        copyButton.isEnabled = false

        weak var approveButtonRef: NSButton?
        let approveButton = ActionButton("Approve once") { [weak self] in
            guard let self else { return }
            let origin = ClickOrigin.current(in: self.profilePanel, button: approveButtonRef)
            let name = profileField.stringValue
            let domains = domainsField.stringValue
            let allowVisible = visibleCheckbox.state == .on
            Task { @MainActor in
                if let receipt = await self.approvePersistentProfile(
                    sessionId: session.sessionId,
                    profileName: name,
                    domainsText: domains,
                    allowVisible: allowVisible,
                    using: channel(),
                    origin: origin
                ) {
                    latestGrantId = receipt.grantId
                    statusLine.stringValue = "Approved profile \(displaySafe(receipt.profileName))."
                    grantLine.stringValue = "grant_id: \(displaySafe(receipt.grantId))"
                    copyButton.isEnabled = true
                } else if let err = self.lastError {
                    statusLine.stringValue = err
                }
            }
        }
        approveButtonRef = approveButton
        let closeButton = ActionButton("Close") { [weak self] in self?.profilePanel?.close() }

        let content = column([
            textLine("Approve Chrome profile", bold: true),
            textLine("Session: \(displaySafe(session.sessionLabel))"),
            textLine("Profile name"),
            profileField,
            textLine("Allowed domains (comma-separated)"),
            domainsField,
            visibleCheckbox,
            statusLine,
            grantLine,
            row([approveButton, copyButton, closeButton]),
        ])
        let made = Self.panelStyle.makePanel(title: "Approve Chrome Profile", content: content)
        profilePanel = made
        made.delegate = self
        made.center()
        made.orderFrontRegardless()
    }

    public func windowWillClose(_ notification: Notification) {
        profilePanel = nil
    }
}
