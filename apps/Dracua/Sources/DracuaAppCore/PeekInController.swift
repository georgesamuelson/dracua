import AppKit
import CoreMedia
import ScreenCaptureKit

// A live view for the person at this Mac. Frames go from the stream, through the mask, to one view, and
// nowhere else. This file must not name the daemon client, the clipboard, or a file writer.

/// One BGRA frame in memory. It is not Codable, on purpose.
struct PeekInFrame: Equatable, Sendable {
    var width: Int
    var height: Int
    var bytesPerRow: Int
    var pixels: [UInt8]
    /// Host uptime, in milliseconds, when the frame was captured.
    var capturedAtMs: UInt64
}

/// Part of the window, as fractions from its top-left corner.
struct MaskRegion: Equatable, Sendable { var x, y, width, height: Double }

/// What the daemon says about steps that handle a secret. No region means the whole window.
enum SecretStepEvent: Equatable, Sendable {
    case began(stepId: String, region: MaskRegion?)
    case ended(stepId: String)
    case feedLost
}

struct RedactionMask: Equatable {
    private struct Entry: Equatable { var region: MaskRegion?; var endedAtMs: UInt64? }
    private var entries: [String: Entry] = [:]
    private(set) var feedLost = false

    mutating func note(_ event: SecretStepEvent, nowMs: UInt64) {
        switch event {
        case .began(let id, let region): entries[id] = Entry(region: region)
        // A frame captured before the end can still arrive later, so the mask remembers when it ended.
        case .ended(let id): entries[id]?.endedAtMs = nowMs
        case .feedLost: feedLost = true
        }
    }

    func applied(to frame: PeekInFrame) -> PeekInFrame {
        var out = frame
        if feedLost { Self.black(&out, nil); return out }
        for entry in entries.values where entry.endedAtMs.map({ frame.capturedAtMs <= $0 }) ?? true { Self.black(&out, entry.region) }
        return out
    }

    private static func black(_ frame: inout PeekInFrame, _ region: MaskRegion?) {
        guard frame.width > 0, frame.height > 0 else { return }
        var columns = 0..<frame.width, rows = 0..<frame.height
        if let r = region, [r.x, r.y, r.width, r.height].allSatisfy({ $0.isFinite && $0 >= 0 && $0 <= 1 }) {
            // Round outward, so an edge pixel is never left showing.
            func span(_ start: Double, _ length: Double, _ size: Int) -> Range<Int> {
                let low = Int((start * Double(size)).rounded(.down)), high = Int(((start + length) * Double(size)).rounded(.up))
                return min(low, size)..<min(max(high, low), size)
            }
            columns = span(r.x, r.width, frame.width)
            rows = span(r.y, r.height, frame.height)
        }
        for y in rows {
            for x in columns {
                let at = y * frame.bytesPerRow + x * 4
                // A malformed frame can hold fewer bytes than its size says.
                guard at >= 0, at + 3 < frame.pixels.count else { continue }
                frame.pixels[at] = 0
                frame.pixels[at + 1] = 0
                frame.pixels[at + 2] = 0
                frame.pixels[at + 3] = 255
            }
        }
    }
}

/// The daemon's secret-step events. Without them the view cannot be masked, so it does not open.
protocol SecretStepFeed: Sendable { func subscribe(sessionId: String, _ deliver: @escaping @MainActor @Sendable (SecretStepEvent) -> Void) async throws }

struct NoSecretStepFeed: SecretStepFeed {
    func subscribe(sessionId: String, _ deliver: @escaping @MainActor @Sendable (SecretStepEvent) -> Void) async throws {
        throw ChannelUnavailable("the events that hide secrets in the live view")
    }
}

protocol PeekInSource: Sendable {
    func start(windowId: UInt32, _ deliver: @escaping @MainActor @Sendable (PeekInFrame) -> Void) async throws
    func stop() async
}

@MainActor protocol PeekInSurface: AnyObject {
    func show(_ frame: PeekInFrame)
    func clear()
}

@MainActor public final class PeekInController {
    public enum State: Equatable { case stopped, starting, live, paused, failed(String) }

    public private(set) var state: State = .stopped { didSet { onChange?() } }
    public var badge: String? { state == .live ? "LIVE" : nil }
    public var onChange: (() -> Void)?
    private(set) var mask = RedactionMask()
    private let source: any PeekInSource
    private let feed: any SecretStepFeed
    private let clock: MillisecondClock
    private weak var surface: (any PeekInSurface)?
    private var run = 0
    private var window: PeekInWindow?

    init(source: any PeekInSource, feed: any SecretStepFeed, clock: @escaping MillisecondClock = hostUptimeMs) {
        self.source = source
        self.feed = feed
        self.clock = clock
    }

    public convenience init() { self.init(source: WindowStreamSource(), feed: NoSecretStepFeed()) }

    func attach(_ surface: any PeekInSurface) { self.surface = surface }

    /// The mask is subscribed before the first frame is asked for.
    public func start(sessionId: String, windowId: UInt32) async {
        guard state != .live, state != .paused, state != .starting else { return }
        run += 1
        let mine = run
        mask = RedactionMask()
        state = .starting
        do {
            try await feed.subscribe(sessionId: sessionId) { [weak self] event in
                guard let self, self.run == mine else { return }
                self.mask.note(event, nowMs: self.clock())
            }
            guard run == mine else { return }
            try await source.start(windowId: windowId) { [weak self] frame in
                guard let self, self.run == mine, self.state == .live else { return }
                self.surface?.show(self.mask.applied(to: frame))
            }
            guard run == mine else { await source.stop(); return }
            state = .live
        } catch {
            guard run == mine else { return }
            state = .failed(explain(error))
        }
    }

    /// Pausing clears the picture, so nothing old stays on screen.
    public func pause() {
        guard state == .live else { return }
        state = .paused
        surface?.clear()
    }

    public func resume() { if state == .paused { state = .live } }

    public func stop() async {
        run += 1
        state = .stopped
        surface?.clear()
        await source.stop()
    }

    func showWindow(sessionId: String, windowId: UInt32) {
        let window = window ?? PeekInWindow(controller: self)
        self.window = window
        attach(window)
        window.open()
        Task { await start(sessionId: sessionId, windowId: windowId) }
    }
}

/// The clock that screen frames are stamped with.
let hostUptimeMs: MillisecondClock = { clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1_000_000 }

/// One window through ScreenCaptureKit. It refuses when Screen Recording is off, and never asks for it.
final class WindowStreamSource: NSObject, PeekInSource, SCStreamOutput, @unchecked Sendable {
    private let queue = DispatchQueue(label: "com.dracua.app.peek")
    private let lock = NSLock()
    private var stream: SCStream?
    private var deliver: (@MainActor @Sendable (PeekInFrame) -> Void)?

    func start(windowId: UInt32, _ deliver: @escaping @MainActor @Sendable (PeekInFrame) -> Void) async throws {
        guard CGPreflightScreenCaptureAccess() else { throw DaemonError.failed("Screen Recording is not allowed for Dracua.") }
        let content = try await SCShareableContent.excludingDesktopWindows(false, onScreenWindowsOnly: false)
        guard let window = content.windows.first(where: { $0.windowID == windowId }) else { throw DaemonError.failed("That window is gone.") }
        let setup = SCStreamConfiguration()
        let scale = min(1, 1280 / max(window.frame.width, window.frame.height, 1))
        setup.width = max(1, Int(window.frame.width * scale))
        setup.height = max(1, Int(window.frame.height * scale))
        setup.pixelFormat = kCVPixelFormatType_32BGRA
        setup.minimumFrameInterval = CMTime(value: 1, timescale: 10)
        let made = SCStream(filter: SCContentFilter(desktopIndependentWindow: window), configuration: setup, delegate: nil)
        try made.addStreamOutput(self, type: .screen, sampleHandlerQueue: queue)
        lock.withLock { stream = made; self.deliver = deliver }
        try await made.startCapture()
    }

    func stop() async {
        let old = lock.withLock { let old = stream; stream = nil; deliver = nil; return old }
        try? await old?.stopCapture()
    }

    func stream(_ stream: SCStream, didOutputSampleBuffer sample: CMSampleBuffer, of type: SCStreamOutputType) {
        guard type == .screen, let image = sample.imageBuffer, let deliver = lock.withLock({ deliver }) else { return }
        CVPixelBufferLockBaseAddress(image, .readOnly)
        defer { CVPixelBufferUnlockBaseAddress(image, .readOnly) }
        guard let base = CVPixelBufferGetBaseAddress(image) else { return }
        let bytesPerRow = CVPixelBufferGetBytesPerRow(image), height = CVPixelBufferGetHeight(image)
        let captured = sample.presentationTimeStamp.seconds
        let frame = PeekInFrame(
            width: CVPixelBufferGetWidth(image), height: height, bytesPerRow: bytesPerRow,
            pixels: Array(UnsafeRawBufferPointer(start: base, count: bytesPerRow * height)),
            // An unknown time counts as old, so a mask that just ended still covers the frame.
            capturedAtMs: captured.isFinite && captured > 0 ? UInt64(captured * 1000) : 0)
        DispatchQueue.main.async { MainActor.assumeIsolated { deliver(frame) } }
    }
}

@MainActor final class PeekInWindow: NSObject, PeekInSurface, NSWindowDelegate {
    private let picture = NSView()
    private let status = textLine("", bold: true)
    private let controller: PeekInController
    private var panel: NSPanel?

    init(controller: PeekInController) {
        self.controller = controller
        super.init()
        picture.wantsLayer = true
        picture.layer?.contentsGravity = .resizeAspect
        picture.widthAnchor.constraint(equalToConstant: 640).isActive = true
        picture.heightAnchor.constraint(equalToConstant: 400).isActive = true
        controller.onChange = { [weak self] in self?.update() }
    }

    func open() {
        if panel == nil {
            let pause = ActionButton("Pause or resume") { [controller] in controller.state == .paused ? controller.resume() : controller.pause() }
            let stop = ActionButton("Stop") { [weak self] in self?.panel?.close() }
            panel = PanelStyle(hiddenFromScreenSharing: true, ignoresMouse: false, allSpacesAndFullScreen: false)
                .makePanel(title: "Live view", content: column([row([status, pause, stop]), picture], width: 664))
            panel?.delegate = self
            panel?.center()
        }
        update()
        panel?.orderFrontRegardless()
    }

    func windowWillClose(_ notification: Notification) { Task { await controller.stop() } }

    func show(_ frame: PeekInFrame) {
        guard let provider = CGDataProvider(data: Data(frame.pixels) as CFData) else { return clear() }
        let info = CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
        picture.layer?.contents = CGImage(
            width: frame.width, height: frame.height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: frame.bytesPerRow,
            space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: info, provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
    }

    func clear() { picture.layer?.contents = nil }

    private func update() {
        status.stringValue = switch controller.state {
        case .live: "● LIVE"
        case .paused: "Paused"
        case .starting: "Starting"
        case .stopped: "Stopped"
        case .failed(let why): why
        }
    }
}
