import Carbon.HIToolbox
import Foundation

/// Registers one system-wide shortcut.
@MainActor public protocol ShortcutRegistrar: AnyObject {
    func register(_ fire: @escaping @MainActor () -> Void) -> Bool
    func unregister()
}

@MainActor public final class GlobalPanicController {
    public enum Phase: Equatable { case ready, stopping, stopped(PanicReport), failed(String) }
    public static let shortcutText = "⌃⌥⌘."

    public private(set) var phase: Phase = .ready { didSet { onChange?() } }
    public private(set) var shortcutActive = false
    public var onChange: (() -> Void)?
    private let stop: @Sendable () async throws -> PanicReport
    private let registrar: any ShortcutRegistrar

    public init(registrar: any ShortcutRegistrar, stop: @escaping @Sendable () async throws -> PanicReport) {
        self.registrar = registrar
        self.stop = stop
    }

    public convenience init(client: DaemonClient) {
        self.init(registrar: CarbonShortcut()) { try await client.panicStop() }
    }

    public func enableShortcut() {
        shortcutActive = registrar.register { [weak self] in Task { await self?.panic() } }
        onChange?()
    }

    public func disableShortcut() {
        registrar.unregister()
        shortcutActive = false
    }

    /// The shortcut, the menu, and the overlay all end up here. A press while one is on its way adds
    /// nothing. A press after a failure tries again.
    public func panic() async {
        guard phase != .stopping else { return }
        phase = .stopping
        do { phase = .stopped(try await stop()) } catch { phase = .failed(explain(error)) }
    }

    public func acknowledge() { if phase != .stopping { phase = .ready } }

    public var text: String {
        switch phase {
        case .ready: "Ready"
        case .stopping: "Stopping everything"
        case .stopped(let r): "Stopped \(r.sessions) sessions, \(r.tokens) tokens, \(r.leases) leases, \(r.browsers) browsers, and \(r.substrates.map(String.init) ?? "an unreported number of") substrates."
        case .failed(let why): "Panic stop did not finish. \(why)"
        }
    }
}

/// Control, Option, Command, and Period, through Carbon. It works with no window open, and needs no
/// Accessibility permission.
@MainActor public final class CarbonShortcut: ShortcutRegistrar {
    private var hotKey: EventHotKeyRef?
    private var handler: EventHandlerRef?
    private var fire: (@MainActor () -> Void)?

    public init() {}

    public func register(_ fire: @escaping @MainActor () -> Void) -> Bool {
        unregister()
        self.fire = fire
        var kind = EventTypeSpec(eventClass: OSType(kEventClassKeyboard), eventKind: UInt32(kEventHotKeyPressed))
        let installed = InstallEventHandler(GetEventDispatcherTarget(), { _, _, context in
            guard let context else { return OSStatus(eventNotHandledErr) }
            let owner = Unmanaged<CarbonShortcut>.fromOpaque(context).takeUnretainedValue()
            // Carbon calls this on the main thread.
            MainActor.assumeIsolated { owner.fire?() }
            return noErr
        }, 1, &kind, Unmanaged.passUnretained(self).toOpaque(), &handler)
        let id = EventHotKeyID(signature: OSType(0x4452_4341), id: 1)
        guard installed == noErr,
              RegisterEventHotKey(UInt32(kVK_ANSI_Period), UInt32(controlKey | optionKey | cmdKey), id, GetEventDispatcherTarget(), 0, &hotKey) == noErr
        else { unregister(); return false }
        return true
    }

    public func unregister() {
        if let hotKey { UnregisterEventHotKey(hotKey) }
        if let handler { RemoveEventHandler(handler) }
        hotKey = nil
        handler = nil
        fire = nil
    }
}
