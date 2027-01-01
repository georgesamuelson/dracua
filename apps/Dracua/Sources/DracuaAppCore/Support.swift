import AppKit

// MARK: Time and text

public typealias MillisecondClock = @Sendable () -> UInt64

/// Keeps counting while the Mac sleeps, so a request cannot outlive its deadline that way.
public let monotonicMs: MillisecondClock = { clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) / 1_000_000 }

/// Makes text from an app or an agent safe to show: one line, no control or direction-changing characters,
/// and a length limit.
public func displaySafe(_ text: String, limit: Int = 200) -> String {
    var out = ""
    for scalar in text.unicodeScalars.prefix(limit) {
        switch scalar.properties.generalCategory {
        case .control, .format, .lineSeparator, .paragraphSeparator, .surrogate, .privateUse, .unassigned: out += " "
        default: out.unicodeScalars.append(scalar)
        }
    }
    return text.unicodeScalars.count > limit ? out + "…" : out
}

// MARK: Errors

/// The daemon has no method for this, so the app does nothing and says so.
public struct ChannelUnavailable: Error, Equatable, CustomStringConvertible {
    public let feature: String
    public init(_ feature: String) { self.feature = feature }
    public var description: String { "This daemon does not support \(feature)." }
}

public func explain(_ error: any Error) -> String {
    switch error {
    case let error as ChannelUnavailable: error.description
    case let error as DaemonError: error.description
    case let error as ReplayError: error.description
    default: displaySafe(error.localizedDescription)
    }
}

/// Any JSON value. It is used to look at field names before trusting a line.
public enum JSONValue: Decodable, Equatable, Sendable {
    case null, bool(Bool), number(Double), string(String), array([JSONValue]), object([String: JSONValue])

    public init(from decoder: any Decoder) throws {
        let box = try decoder.singleValueContainer()
        if box.decodeNil() { self = .null }
        else if let value = try? box.decode(Bool.self) { self = .bool(value) }
        else if let value = try? box.decode(Double.self) { self = .number(value) }
        else if let value = try? box.decode(String.self) { self = .string(value) }
        else if let value = try? box.decode([JSONValue].self) { self = .array(value) }
        else { self = .object(try box.decode([String: JSONValue].self)) }
    }
}

// MARK: Panels

/// How a panel behaves. No panel ever activates the app or takes focus by itself.
public struct PanelStyle: Equatable, Sendable {
    public let hiddenFromScreenSharing: Bool
    public let ignoresMouse: Bool
    public let allSpacesAndFullScreen: Bool

    @MainActor func makePanel(title: String, content: NSView) -> NSPanel {
        let mask: NSWindow.StyleMask = ignoresMouse ? [.borderless, .nonactivatingPanel] : [.titled, .closable, .nonactivatingPanel]
        let panel = NSPanel(contentRect: NSRect(origin: .zero, size: content.fittingSize), styleMask: mask, backing: .buffered, defer: true)
        panel.title = title
        panel.contentView = content
        panel.isReleasedWhenClosed = false
        panel.hidesOnDeactivate = false
        panel.becomesKeyOnlyIfNeeded = true
        panel.ignoresMouseEvents = ignoresMouse
        panel.sharingType = hiddenFromScreenSharing ? .none : .readOnly
        panel.level = allSpacesAndFullScreen ? .statusBar : .floating
        if allSpacesAndFullScreen { panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary] }
        return panel
    }
}

@MainActor func textLine(_ text: String, bold: Bool = false) -> NSTextField {
    let field = NSTextField(wrappingLabelWithString: text)
    field.font = bold ? .boldSystemFont(ofSize: NSFont.systemFontSize) : .systemFont(ofSize: NSFont.systemFontSize)
    field.isSelectable = false
    return field
}

@MainActor func row(_ views: [NSView]) -> NSStackView {
    let stack = NSStackView(views: views)
    stack.orientation = .horizontal
    return stack
}

@MainActor func column(_ views: [NSView], width: CGFloat = 400) -> NSStackView {
    let stack = NSStackView(views: views)
    stack.orientation = .vertical
    stack.alignment = .leading
    stack.edgeInsets = NSEdgeInsets(top: 12, left: 12, bottom: 12, right: 12)
    stack.widthAnchor.constraint(equalToConstant: width).isActive = true
    return stack
}

@MainActor final class ActionButton: NSButton {
    private let run: () -> Void

    init(_ title: String, _ run: @escaping () -> Void) {
        self.run = run
        super.init(frame: .zero)
        self.title = title
        bezelStyle = .rounded
        setButtonType(.momentaryPushIn)
        target = self
        action = #selector(clicked)
    }

    @available(*, unavailable) required init?(coder: NSCoder) { fatalError("not used") }

    @objc private func clicked() { run() }
}
