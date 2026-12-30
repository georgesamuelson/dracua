import AppKit

/// The session that holds the real cursor on a display.
public struct CursorOwner: Equatable, Sendable {
    public let sessionLabel: String
    public let sessionId: String
    public init(sessionLabel: String, sessionId: String) {
        self.sessionLabel = sessionLabel
        self.sessionId = sessionId
    }
}

/// The only two things the overlay can ask for. Neither one can name an app or a window, so the app cannot
/// switch the person's app back.
public enum HandoffSignal: Equatable, Sendable {
    case pauseGuestHid(sessionId: String, reason: String)
    case resumeGuestHid(sessionId: String)
}

public protocol HandoffChannel: Sendable { func send(_ signal: HandoffSignal) async throws }

public struct NoHandoffChannel: HandoffChannel {
    public init() {}
    public func send(_ signal: HandoffSignal) async throws { throw ChannelUnavailable("takeover from the app. Use panic stop") }
}

@MainActor public final class OverlayController {
    public static let takeoverReason = "user_interference"
    /// The badge only shows, so clicks pass through it. The buttons are in a second panel.
    public static let badgeStyle = PanelStyle(hiddenFromScreenSharing: false, ignoresMouse: true, allSpacesAndFullScreen: true)
    public static let controlsStyle = PanelStyle(hiddenFromScreenSharing: false, ignoresMouse: false, allSpacesAndFullScreen: true)

    public enum State: Equatable { case hidden, agentDriving, pausing, humanDriving, handingBack }

    public private(set) var state: State = .hidden
    public private(set) var owner: CursorOwner?
    public private(set) var problem: String?
    private let channel: any HandoffChannel
    private var panels: [NSPanel] = []

    public init(channel: any HandoffChannel = NoHandoffChannel()) { self.channel = channel }

    /// Follows the daemon's cursor lease. A new lease never cancels a takeover: only the person hands back.
    public func leaseChanged(to next: CursorOwner?) {
        guard state == .hidden || state == .agentDriving else { return }
        owner = next
        problem = nil
        state = next == nil ? .hidden : .agentDriving
    }

    /// Asks for the pause at once. The overlay says "you are in control" only after the daemon confirms it.
    public func takeOver() async {
        guard state == .agentDriving, let owner else { return }
        state = .pausing
        problem = nil
        do { try await channel.send(.pauseGuestHid(sessionId: owner.sessionId, reason: Self.takeoverReason)); state = .humanDriving }
        catch { state = .agentDriving; problem = explain(error) }
    }

    public func handBack() async {
        guard state == .humanDriving, let owner else { return }
        state = .handingBack
        problem = nil
        do { try await channel.send(.resumeGuestHid(sessionId: owner.sessionId)); state = .agentDriving }
        catch { state = .humanDriving; problem = explain(error) }
    }

    public var badgeText: String {
        let name = owner.map { displaySafe($0.sessionLabel) } ?? ""
        return switch state {
        case .hidden: ""
        case .agentDriving: "\(name) has the cursor"
        case .pausing: "Pausing \(name)"
        case .humanDriving: "You are in control. \(name) is paused"
        case .handingBack: "Handing back to \(name)"
        }
    }

    /// Redraws both panels, without taking focus.
    func present(panic: @escaping () -> Void) {
        panels.forEach { $0.close() }
        panels = []
        guard state != .hidden else { return }
        let again: () -> Void = { [weak self] in self?.present(panic: panic) }
        let take = ActionButton("Take over") { [weak self] in Task { await self?.takeOver(); again() } }
        let back = ActionButton("Hand back") { [weak self] in Task { await self?.handBack(); again() } }
        take.isEnabled = state == .agentDriving
        back.isEnabled = state == .humanDriving
        let badge = Self.badgeStyle.makePanel(title: "", content: column([textLine(badgeText, bold: true)]))
        let controls = Self.controlsStyle.makePanel(title: "Dracua", content: column([row([take, back, ActionButton("Panic stop", panic)])] + (problem.map { [textLine($0)] } ?? [])))
        if let area = NSScreen.main?.visibleFrame {
            badge.setFrameTopLeftPoint(NSPoint(x: area.minX + 16, y: area.maxY - 16))
            controls.setFrameTopLeftPoint(NSPoint(x: area.minX + 16, y: area.maxY - 72))
        }
        panels = [badge, controls]
        panels.forEach { $0.orderFrontRegardless() }
    }
}
