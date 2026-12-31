import AppKit

/// Manages 1-click browser handoff confirmations and persistent Chrome profile approvals over the
/// authenticated human control channel. Every mutating action is strictly gated by `ClickOrigin.isHuman`.
@MainActor public final class BrowserApprovalController: NSObject, NSWindowDelegate {
    /// Matches the daemon's `DEFAULT_PROFILE_GRANT_TTL_MS` (30 minutes).
    public nonisolated static let defaultProfileGrantTtlMs: UInt64 = 1_800_000

    /// Label for the profile approval button, naming the expiry window explicitly instead of "Approve once".
    public nonisolated static let approveProfileButtonTitle = "Approve for 30 min"

    public static let panelStyle = PanelStyle(
        hiddenFromScreenSharing: true,
        ignoresMouse: false,
        allSpacesAndFullScreen: true
    )

    private struct ActiveGrantKey: Hashable {
        let sessionId: String
        let profileName: String
        let domains: [String]
        let allowVisible: Bool
    }

    public private(set) var handoffs: [HumanHandoffEntry] = []
    public private(set) var lastGrantReceipt: ProfileGrantReceipt?
    public private(set) var lastActionError: String?
    public private(set) var lastRefreshError: String?
    public private(set) var isApprovingProfile = false
    public var lastError: String? { lastActionError ?? lastRefreshError }
    public var onChange: (() -> Void)?

    private let wallClock: MillisecondClock
    private var activeGrants: [ActiveGrantKey: ProfileGrantReceipt] = [:]
    private var profilePanel: NSPanel?

    public init(wallClock: @escaping MillisecondClock = { UInt64(Date().timeIntervalSince1970 * 1000) }) {
        self.wallClock = wallClock
        super.init()
    }

    public var waitingHandoffs: [HumanHandoffEntry] {
        handoffs.filter(\.isWaitingForHuman)
    }

    /// Clears any preserved action or confirmation error message.
    public func clearError() {
        guard lastActionError != nil else { return }
        lastActionError = nil
        onChange?()
    }

    /// Refreshes the waiting handoff list without clearing a preserved handoff confirmation error
    /// across the 2-second monitor tick.
    public func refreshHandoffs(using channel: (any HumanControlChannel)?) async {
        guard let channel else {
            if !handoffs.isEmpty || lastRefreshError != nil {
                handoffs = []
                lastRefreshError = nil
                onChange?()
            }
            return
        }
        do {
            let fresh = try await channel.listHandoffs()
            handoffs = fresh
            lastRefreshError = nil
        } catch {
            handoffs = []
            lastRefreshError = explain(error)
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
            lastActionError = "Handoff confirmation requires a direct click."
            onChange?()
            return false
        }
        guard let channel else {
            lastActionError = StatusItemController.restartForBrowserApprovalsNote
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
            lastActionError = nil
            lastRefreshError = nil
            onChange?()
            return true
        } catch {
            lastActionError = explain(error)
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
    /// Rejects any synthetic, accessibility, stale, or out-of-window click (`!origin.isHuman`),
    /// guards against concurrent in-flight submissions, and refuses accidental duplicate grants while
    /// an identical grant is still active.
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
        guard !isApprovingProfile else {
            return nil
        }
        guard origin.isHuman else {
            lastActionError = "Profile approval requires a direct click."
            onChange?()
            return nil
        }
        guard let channel else {
            lastActionError = StatusItemController.restartForBrowserApprovalsNote
            onChange?()
            return nil
        }
        let name = profileName.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty else {
            lastActionError = "Enter a profile name."
            onChange?()
            return nil
        }
        let domains = Self.parseAllowedDomains(domainsText)
        guard !domains.isEmpty else {
            lastActionError = "Enter at least one allowed domain."
            onChange?()
            return nil
        }
        let now = wallClock()
        activeGrants = activeGrants.filter { $0.value.expiresAtMs > now }
        let key = ActiveGrantKey(
            sessionId: sessionId,
            profileName: name,
            domains: domains.map { $0.lowercased() }.sorted(),
            allowVisible: allowVisible
        )
        if let existing = activeGrants[key], existing.expiresAtMs > now {
            lastActionError = "Profile \(displaySafe(name)) already has an active grant (\(displaySafe(existing.grantId)))."
            onChange?()
            return nil
        }
        let who = approvedBy.trimmingCharacters(in: .whitespacesAndNewlines)
        let actor = who.isEmpty ? "local_operator" : who
        isApprovingProfile = true
        defer { isApprovingProfile = false }
        do {
            let receipt = try await channel.grantPersistentProfile(
                sessionId: sessionId,
                profileName: name,
                allowedDomains: domains,
                allowVisible: allowVisible,
                ttlMs: ttlMs,
                approvedBy: actor
            )
            activeGrants[key] = receipt
            lastGrantReceipt = receipt
            lastActionError = nil
            onChange?()
            return receipt
        } catch {
            lastActionError = explain(error)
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

    /// Builds the profile approval panel content view without presenting a live window.
    public func makeProfileApprovalContentView(
        for session: SessionSummary,
        using channel: @escaping @MainActor () -> (any HumanControlChannel)?,
        onClose: @escaping @MainActor () -> Void = {}
    ) -> NSView {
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

        let statusLine = textLine("Grants last up to 30 minutes (or until the session's profile expiry) for this session and its allowed domains.")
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
        let approveButton = ActionButton(Self.approveProfileButtonTitle) { [weak self] in
            guard let self, let btn = approveButtonRef, btn.isEnabled else { return }
            let origin = ClickOrigin.current(in: self.profilePanel ?? btn.window, button: approveButtonRef)
            let name = profileField.stringValue
            let domains = domainsField.stringValue
            let allowVisible = visibleCheckbox.state == .on
            btn.isEnabled = false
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
                    statusLine.stringValue = "Approved profile \(displaySafe(receipt.profileName)) (valid up to 30 min)."
                    grantLine.stringValue = "grant_id: \(displaySafe(receipt.grantId))"
                    copyButton.isEnabled = true
                } else {
                    btn.isEnabled = true
                    if let err = self.lastError {
                        statusLine.stringValue = err
                    }
                }
            }
        }
        approveButtonRef = approveButton
        let closeButton = ActionButton("Close") { onClose() }

        return column([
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
    }

    /// Opens a non-activating, screen-sharing-hidden panel to approve one persistent Chrome profile grant.
    /// Neither button is default, and the approval button requires a fresh direct hardware click in the panel.
    public func presentProfileApprovalPanel(
        for session: SessionSummary,
        using channel: @escaping @MainActor () -> (any HumanControlChannel)?
    ) {
        profilePanel?.close()
        let content = makeProfileApprovalContentView(for: session, using: channel) { [weak self] in
            self?.profilePanel?.close()
        }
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
