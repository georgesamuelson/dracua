import AppKit

/// Injectable pasteboard writer so headless tests can verify one-time token copying without touching
/// the host system pasteboard.
public protocol PasteboardWriter: Sendable {
    @MainActor func copyString(_ value: String)
}

public struct SystemPasteboardWriter: PasteboardWriter {
    public init() {}

    @MainActor public func copyString(_ value: String) {
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(value, forType: .string)
    }
}

/// Manages human-gated session creation (`human_start`) over the authenticated human control socket.
/// Strictly gated by `ClickOrigin.isHuman`, validates inputs before calling the daemon, displays the
/// newly minted `caller_token` once in a screen-sharing-hidden panel with a `Copy` button, and wipes
/// the in-memory `caller_token` immediately on close or dismiss.
@MainActor public final class SessionStartController: NSObject, NSWindowDelegate {
    public nonisolated static let startButtonTitle = "Start session…"
    public nonisolated static let submitButtonTitle = "Start session"
    public nonisolated static let defaultLabel = "demo"

    public static let panelStyle = PanelStyle(
        hiddenFromScreenSharing: true,
        ignoresMouse: false,
        allSpacesAndFullScreen: true
    )

    public private(set) var lastStartedSessionId: String?
    public private(set) var lastStartedSessionLabel: String?
    public private(set) var lastError: String?
    public private(set) var isStarting = false
    public var onChange: (() -> Void)?
    public var onSessionStarted: (@MainActor () async -> Void)?

    /// One-time caller token kept strictly in memory until the panel closes or is dismissed.
    /// Never logged, written to disk, or included in `description` or `debugDescription`.
    private var oneTimeCallerToken: String?
    private let pasteboard: any PasteboardWriter
    private var panel: NSPanel?

    public init(pasteboard: any PasteboardWriter = SystemPasteboardWriter()) {
        self.pasteboard = pasteboard
        super.init()
    }

    public var hasOneTimeCallerToken: Bool {
        oneTimeCallerToken != nil
    }

    public override var description: String {
        "SessionStartController(activeSessionId: \(lastStartedSessionId ?? "none"))"
    }

    public override var debugDescription: String { description }

    /// Parses comma- or newline-separated bundle IDs, trimming whitespace and deduplicating while
    /// preserving order.
    public static func parseAllowApps(_ raw: String) -> [String] {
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

    /// Starts one session through the authenticated human control channel.
    /// Rejects synthetic, accessibility, stale, or out-of-button clicks (`!origin.isHuman`) and
    /// validates non-empty label and allowlist before calling the daemon.
    @discardableResult
    public func startSession(
        label: String,
        allowAppsText: String,
        backgroundOnly: Bool = true,
        using channel: (any HumanControlChannel)?,
        origin: ClickOrigin
    ) async -> StartedSession? {
        guard !isStarting else { return nil }
        guard origin.isHuman else {
            lastError = "Starting a session requires a direct click."
            onChange?()
            return nil
        }
        guard let channel else {
            lastError = StatusItemController.restartForBrowserApprovalsNote
            onChange?()
            return nil
        }
        let trimmedLabel = label.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmedLabel.isEmpty else {
            lastError = "Enter a session label."
            onChange?()
            return nil
        }
        let allowApps = Self.parseAllowApps(allowAppsText)
        guard !allowApps.isEmpty else {
            lastError = "Enter at least one allowed app bundle ID."
            onChange?()
            return nil
        }

        isStarting = true
        defer { isStarting = false }
        do {
            let manifest = SessionManifest(
                label: trimmedLabel,
                allowApps: allowApps,
                backgroundOnly: backgroundOnly
            )
            let started = try await channel.start(manifest)
            lastStartedSessionId = started.session.sessionId
            lastStartedSessionLabel = started.session.sessionLabel
            oneTimeCallerToken = started.callerToken
            lastError = nil
            onChange?()
            if let onSessionStarted {
                await onSessionStarted()
            }
            return started
        } catch {
            lastError = explain(error)
            onChange?()
            return nil
        }
    }

    /// Copies the currently held one-time caller token to the configured pasteboard.
    @discardableResult
    public func copyCallerToken() -> Bool {
        guard let token = oneTimeCallerToken, !token.isEmpty else { return false }
        pasteboard.copyString(token)
        return true
    }

    /// Wipes the one-time caller token and session display state from memory immediately.
    public func clearOneTimeToken() {
        let hadState = oneTimeCallerToken != nil || lastStartedSessionId != nil || lastStartedSessionLabel != nil
        oneTimeCallerToken = nil
        lastStartedSessionId = nil
        lastStartedSessionLabel = nil
        if hadState { onChange?() }
    }

    /// Closes any open start-session panel and wipes the in-memory caller token.
    public func dismissPanel() {
        if let active = panel {
            active.close()
        } else {
            clearOneTimeToken()
        }
    }

    /// Builds the start-session panel content view without presenting a live window.
    public func makeStartSessionContentView(
        using channel: @escaping @MainActor () -> (any HumanControlChannel)?,
        onClose: @escaping @MainActor () -> Void = {}
    ) -> NSView {
        let labelField = NSTextField(string: Self.defaultLabel)
        labelField.identifier = NSUserInterfaceItemIdentifier("sessionStartLabelField")
        labelField.placeholderString = Self.defaultLabel
        labelField.translatesAutoresizingMaskIntoConstraints = false
        labelField.widthAnchor.constraint(equalToConstant: 336).isActive = true

        let allowAppsField = NSTextField(string: "")
        allowAppsField.identifier = NSUserInterfaceItemIdentifier("sessionStartAllowAppsField")
        allowAppsField.placeholderString = "com.apple.TextEdit"
        allowAppsField.translatesAutoresizingMaskIntoConstraints = false
        allowAppsField.widthAnchor.constraint(equalToConstant: 336).isActive = true

        let backgroundOnlyCheckbox = NSButton(
            checkboxWithTitle: "Background only (never steal focus)",
            target: nil,
            action: nil
        )
        backgroundOnlyCheckbox.identifier = NSUserInterfaceItemIdentifier("sessionStartBackgroundOnlyCheckbox")
        backgroundOnlyCheckbox.state = .on

        let statusLine = textLine("Enter a label and allowed bundle IDs. The caller token is shown once and cleared when you close this window.")
        statusLine.identifier = NSUserInterfaceItemIdentifier("sessionStartStatusLine")

        let sessionIdLine = textLine("")
        sessionIdLine.identifier = NSUserInterfaceItemIdentifier("sessionStartSessionIdLine")
        sessionIdLine.isSelectable = true

        let tokenLine = textLine("")
        tokenLine.identifier = NSUserInterfaceItemIdentifier("sessionStartTokenLine")
        tokenLine.isSelectable = true

        let copyButton = ActionButton("Copy") { [weak self] in
            guard let self else { return }
            if self.copyCallerToken() {
                statusLine.stringValue = "Caller token copied. Close this window when done."
            }
        }
        copyButton.isEnabled = false

        weak var startButtonRef: NSButton?
        let startButton = ActionButton(Self.submitButtonTitle) { [weak self] in
            guard let self, let btn = startButtonRef, btn.isEnabled else { return }
            let origin = ClickOrigin.current(in: self.panel ?? btn.window, button: startButtonRef)
            let label = labelField.stringValue
            let allowApps = allowAppsField.stringValue
            let backgroundOnly = backgroundOnlyCheckbox.state == .on
            btn.isEnabled = false
            Task { @MainActor in
                if let started = await self.startSession(
                    label: label,
                    allowAppsText: allowApps,
                    backgroundOnly: backgroundOnly,
                    using: channel(),
                    origin: origin
                ) {
                    sessionIdLine.stringValue = "session_id: \(displaySafe(started.session.sessionId))"
                    tokenLine.stringValue = "caller_token: \(displaySafe(started.callerToken))"
                    copyButton.isEnabled = true
                    statusLine.stringValue = "Session \(displaySafe(started.session.sessionLabel)) started. Copy the caller token now; it is cleared on close."
                } else {
                    btn.isEnabled = true
                    if let err = self.lastError {
                        statusLine.stringValue = err
                    }
                }
            }
        }
        startButtonRef = startButton

        let closeButton = ActionButton("Close") { [weak self] in
            sessionIdLine.stringValue = ""
            tokenLine.stringValue = ""
            copyButton.isEnabled = false
            self?.clearOneTimeToken()
            onClose()
        }

        return column([
            textLine("Start session", bold: true),
            textLine("Session label"),
            labelField,
            textLine("Allowed apps (comma- or newline-separated bundle IDs)"),
            allowAppsField,
            backgroundOnlyCheckbox,
            statusLine,
            sessionIdLine,
            tokenLine,
            row([startButton, copyButton, closeButton]),
        ])
    }

    /// Opens a non-activating, screen-sharing-hidden panel to create one allowlisted session.
    /// Neither button is default, and the submit button requires a fresh direct hardware click.
    public func presentStartSessionPanel(
        using channel: @escaping @MainActor () -> (any HumanControlChannel)?
    ) {
        panel?.close()
        clearOneTimeToken()
        let content = makeStartSessionContentView(using: channel) { [weak self] in
            self?.panel?.close()
        }
        let made = Self.panelStyle.makePanel(title: "Start Session", content: content)
        panel = made
        made.delegate = self
        made.center()
        made.orderFrontRegardless()
    }

    public func windowWillClose(_ notification: Notification) {
        if let closed = notification.object as? NSWindow, let current = panel, closed !== current {
            return
        }
        panel = nil
        clearOneTimeToken()
    }
}
