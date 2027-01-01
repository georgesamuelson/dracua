import AppKit
import Foundation
import Testing
@testable import DracuaAppCore

// No test here makes a window, a menu-bar item, or a real shortcut, and none asks macOS for a permission.

/// Time that moves only when a test says so.
final class FakeClock: @unchecked Sendable {
    private let lock = NSLock()
    private var ms: UInt64 = 1_000
    var now: UInt64 { lock.withLock { ms } }
    func advance(_ by: UInt64) { lock.withLock { ms += by } }
}

@MainActor final class FakeRegistrar: ShortcutRegistrar {
    var fire: (@MainActor () -> Void)?
    var accepts = true
    func register(_ fire: @escaping @MainActor () -> Void) -> Bool { self.fire = fire; return accepts }
    func unregister() { fire = nil }
}

private actor Sent<Item: Sendable> {
    private(set) var items: [Item] = []
    private var failure: DaemonError?
    func fail(_ error: DaemonError?) { failure = error }
    func add(_ item: Item) throws { if let failure { throw failure }; items.append(item) }
}

private struct FakeApprovals: ApprovalChannel {
    let sent = Sent<String>()
    func send(_ choice: ApprovalChoice, requestId: String) async throws { try await sent.add("\(choice.rawValue) \(requestId)") }
}

private struct FakeHandoff: HandoffChannel {
    let sent = Sent<HandoffSignal>()
    func send(_ signal: HandoffSignal) async throws { try await sent.add(signal) }
}

private func summary(_ id: String, state: String = "active") -> SessionSummary {
    SessionSummary(sessionLabel: "label \(id)", sessionId: id, mode: "background", state: state, backgroundOnly: true, createdAtMs: 1, lastActivityMs: 2)
}

@Suite @MainActor struct ReplyLimitTests {
    @Test(arguments: [0, 1]) func theLastPieceOfAnAnswerCountsTowardTheLimit(extra: Int) async throws {
        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path) { request in
                let reply = ok(request, "[]")
                return reply + String(repeating: " ", count: DaemonClient.maxReplyBytes + extra - reply.utf8.count)
            }
            defer { daemon.stop() }
            if extra == 0 { #expect(try await client(path).ps().isEmpty) }
            else { await #expect(throws: DaemonError.badReply("The daemon's answer is too large.")) { try await client(path).ps() } }
        }
    }
}

@Suite @MainActor struct ApprovalControllerTests {
    private let clock = FakeClock(), channel = FakeApprovals()
    private let human = ClickOrigin(isMouseOrKeyboard: true, sourceProcess: 0, ageSeconds: 0.1, inApprovalPanel: true)

    private func controller(_ ids: String...) -> ApprovalController {
        let made = ApprovalController(channel: channel, clock: { [clock] in clock.now })
        for id in ids { made.receive(ApprovalRequest(id: id, sessionLabel: "demo", caller: "c\u{202E}", app: "x", window: "w", scope: .destructiveAction("delete"))) }
        return made
    }

    @Test func aRequestExpiresAfterThirtySeconds() async {
        let approvals = controller("a")
        clock.advance(29_999)
        approvals.tick()
        #expect(approvals.pending.count == 1 && approvals.secondsLeft("a") == 1)
        clock.advance(1)
        #expect(approvals.pending.isEmpty, "it must not count as waiting, even before the next tick")
        await approvals.decide("a", .approveOnce, origin: human)
        #expect(approvals.tickets[0].state == .expired)
        #expect(await channel.sent.items.isEmpty)
    }

    @Test func eachRequestIsAnsweredOnce() async {
        let approvals = controller("a", "b", "a")
        #expect(approvals.tickets.count == 2)
        await approvals.decide("a", .approveOnce, origin: human)
        await approvals.decide("a", .approveOnce, origin: human)
        await approvals.decide("a", .deny, origin: human)
        await approvals.decide("b", .deny, origin: human)
        await approvals.decide("b", .approveOnce, origin: human)
        #expect(approvals.tickets.map(\.state) == [.approved, .denied])
        #expect(await channel.sent.items == ["Approve once a", "Deny b"])
    }

    @Test func thereIsNoStandingPermission() {
        #expect(ApprovalChoice.allCases.map(\.rawValue) == ["Approve once", "Deny"])
        #expect(ApprovalController.panelStyle.hiddenFromScreenSharing)
        #expect(!ApprovalController.lines(for: controller("a").tickets[0].request).joined().contains("\u{202E}"))
    }

    @Test func onlyAFreshHumanClickInThePanelApproves() async {
        let approvals = controller("a")
        var fromProgram = human, old = human, elsewhere = human, noEvent = human, offButton = human
        fromProgram.sourceProcess = 42
        old.ageSeconds = 2
        elsewhere.inApprovalPanel = false
        noEvent.isMouseOrKeyboard = false
        offButton.inApprovalButton = false
        for origin in [fromProgram, old, elsewhere, noEvent, offButton] { await approvals.decide("a", .approveOnce, origin: origin) }
        #expect(approvals.pending.count == 1)
        #expect(await channel.sent.items.isEmpty)
    }

    @Test func theTimeLeftShowsAtOnceAndClosingStopsTheCountdown() {
        let approvals = controller("a")
        var shown: [String] = []
        approvals.startCountdown("a") { shown.append($0) }
        #expect(shown == ["Expires in 30 s"] && approvals.isCountingDown)
        approvals.windowWillClose(Notification(name: Notification.Name("closed")))
        #expect(!approvals.isCountingDown && approvals.pending.count == 1)
    }

    @Test func failedApprovalStopsTheCountdownTimer() async {
        let approvals = controller("a")
        await channel.sent.fail(.noAnswer)
        approvals.startCountdown("a") { _ in }
        #expect(approvals.isCountingDown)
        await approvals.decide("a", .approveOnce, origin: human)
        #expect(approvals.tickets[0].state == .failed(DaemonError.noAnswer.description))
        let deadline = Date().addingTimeInterval(0.6)
        while approvals.isCountingDown && Date() < deadline {
            try? await Task.sleep(for: .milliseconds(25))
        }
        #expect(!approvals.isCountingDown)
    }

    @Test func closingPanelSurfacesNextPendingQueuedRequestImmediately() {
        let approvals = controller("a", "b", "c")
        var surfaced: [String] = []
        approvals.customPresenter = { [weak approvals] ticket in
            surfaced.append(ticket.request.id)
            approvals?.startCountdown(ticket.request.id) { _ in }
        }
        approvals.present()
        #expect(surfaced == ["a"] && approvals.activeRequestId == "a" && approvals.isCountingDown)

        // Closing "a" leaves "a" pending (unanswered) and immediately surfaces "b".
        approvals.windowWillClose(Notification(name: Notification.Name("closed")))
        #expect(surfaced == ["a", "b"] && approvals.activeRequestId == "b" && approvals.isCountingDown)
        #expect(approvals.pending.map(\.request.id) == ["a", "b", "c"])

        // Closing "b" immediately surfaces "c".
        approvals.windowWillClose(Notification(name: Notification.Name("closed")))
        #expect(surfaced == ["a", "b", "c"] && approvals.activeRequestId == "c" && approvals.isCountingDown)

        // Closing "c" leaves no remaining non-dismissed pending request, so countdown stops cleanly.
        approvals.windowWillClose(Notification(name: Notification.Name("closed")))
        #expect(surfaced == ["a", "b", "c"] && approvals.activeRequestId == nil && !approvals.isCountingDown)
        #expect(approvals.nextPendingToPresent == nil)
    }
}

@Suite @MainActor struct OverlayAndLimitsTests {
    @Test func aNewLeaseNeverCancelsATakeover() async {
        let channel = FakeHandoff(), overlay = OverlayController(channel: channel)
        let first = CursorOwner(sessionLabel: "one", sessionId: "s-1"), second = CursorOwner(sessionLabel: "two", sessionId: "s-2")
        overlay.leaseChanged(to: first)
        await overlay.takeOver()
        overlay.leaseChanged(to: second)
        overlay.leaseChanged(to: nil)
        #expect(overlay.state == .humanDriving && overlay.owner == first && overlay.badgeText.contains("You are in control"))

        await channel.sent.fail(.noAnswer)
        await overlay.handBack()
        #expect(overlay.state == .humanDriving && overlay.problem != nil, "a failed hand-back leaves the person in control")
        await channel.sent.fail(nil)
        await overlay.handBack()
        #expect(overlay.state == .agentDriving)
        // These two signals are all it can send, and neither can name an app to bring forward.
        #expect(await channel.sent.items == [.pauseGuestHid(sessionId: "s-1", reason: "user_interference"), .resumeGuestHid(sessionId: "s-1")])
        #expect(OverlayController.badgeStyle.ignoresMouse && !OverlayController.controlsStyle.ignoresMouse)
    }

    @Test func limitsAreShownAndUnknownOnesAreNotGuessed() {
        let lines = AllowlistController.lines(for: summary("s-1"), missingApps: nil)
        #expect(lines.contains("Background only: yes") && lines.contains("Allowed apps: not reported by the daemon"))
        #expect(lines.last == "Apps without Accessibility: not reported")
        #expect(AllowlistController.lines(for: summary("s-1"), missingApps: []).last == "Apps without Accessibility: none")
        #expect(AllowlistController.lines(for: summary("s-1"), missingApps: ["a", "b"]).last == "Apps without Accessibility: a, b")
        #expect(AllowlistController.changeNote.contains("does not support"))
    }
}

@MainActor private final class FakeSurface: PeekInSurface {
    var frames: [PeekInFrame] = []
    func show(_ frame: PeekInFrame) { frames.append(frame) }
    func clear() { frames = [] }
}

@MainActor private final class FakePeek: PeekInSource, SecretStepFeed {
    @MainActor var starts = 0
    @MainActor var frame: ((PeekInFrame) -> Void)?
    @MainActor var event: ((SecretStepEvent) -> Void)?
    @MainActor func start(windowId: UInt32, _ deliver: @escaping @MainActor @Sendable (PeekInFrame) -> Void) async throws { starts += 1; frame = deliver }
    func stop() async {}
    @MainActor func subscribe(sessionId: String, _ deliver: @escaping @MainActor @Sendable (SecretStepEvent) -> Void) async throws { event = deliver }
}

@Suite @MainActor struct PeekInTests {
    private func frame(bytes: Int = 64, bytesPerRow: Int = 16, at: UInt64 = 0) -> PeekInFrame {
        PeekInFrame(width: 4, height: 4, bytesPerRow: bytesPerRow, pixels: Array(repeating: 9, count: bytes), capturedAtMs: at)
    }

    private func masked(_ frame: PeekInFrame, _ region: MaskRegion?) -> [UInt8] {
        var mask = RedactionMask()
        mask.note(.began(stepId: "1", region: region), nowMs: 0)
        return mask.applied(to: frame).pixels
    }

    @Test func theMaskCoversItsRegionAndNothingElse() {
        let corner = masked(frame(), MaskRegion(x: 0, y: 0, width: 0.3, height: 0.25))
        #expect(Array(corner[..<8]) == [0, 0, 0, 255, 0, 0, 0, 255] && corner[8...].allSatisfy { $0 == 9 })
        for region in [nil, MaskRegion(x: .nan, y: 0, width: 1, height: 1), MaskRegion(x: 0, y: 0, width: 2, height: 1)] {
            #expect(!masked(frame(), region).contains(9), "an unknown region covers the whole window")
        }
    }

    @Test(arguments: [0, 3, 4, 20, 63]) func aFrameWithTooFewBytesIsMaskedWithoutACrash(bytes: Int) {
        let out = masked(frame(bytes: bytes), nil)
        #expect(out.count == bytes && !out[..<(bytes / 4 * 4)].contains(9))
        #expect(masked(frame(bytes: bytes, bytesPerRow: -16), nil).count == bytes)
    }

    @Test func aLateFrameStaysMaskedAndALostFeedHidesEverything() {
        var mask = RedactionMask()
        mask.note(.began(stepId: "1", region: nil), nowMs: 10)
        mask.note(.ended(stepId: "1"), nowMs: 20)
        #expect(!mask.applied(to: frame(at: 20)).pixels.contains(9))
        #expect(mask.applied(to: frame(at: 21)).pixels.allSatisfy { $0 == 9 })
        mask.note(.feedLost, nowMs: 30)
        #expect(!mask.applied(to: frame(at: 99)).pixels.contains(9))
    }

    @Test func framesReachOnlyTheOneViewAndOnlyWhileLive() async {
        let fake = FakePeek(), surface = FakeSurface(), peek = PeekInController(source: fake, feed: fake)
        peek.attach(surface)
        await peek.start(sessionId: "s-1", windowId: 1)
        #expect(peek.badge == "LIVE")
        fake.event?(.began(stepId: "1", region: nil))
        fake.frame?(frame())
        #expect(surface.frames.count == 1 && !surface.frames[0].pixels.contains(9))
        peek.pause()
        fake.frame?(frame())
        #expect(surface.frames.isEmpty && peek.badge == nil)
        await peek.stop()
        fake.frame?(frame())
        #expect(surface.frames.isEmpty && !((frame() as Any) is any Encodable))
    }

    @Test func noFeedMeansNoCapture() async {
        let fake = FakePeek(), peek = PeekInController(source: fake, feed: NoSecretStepFeed())
        await peek.start(sessionId: "s-1", windowId: 1)
        guard case .failed = peek.state else { Issue.record("it must fail closed"); return }
        #expect(fake.starts == 0)
    }
}

@Suite @MainActor struct ReplayAndScheduleTests {
    private func event(_ seq: Int, extra: String = "") -> String {
        "{\"seq\":\(seq),\"monotonic_offset_ms\":\(seq * 5),\"wall_timestamp_ms\":1,\"session_label\":\"l\",\"session_id\":\"s\",\"kind\":\"act\",\"step_summary\":\"press\",\"op\":\"ax_press\",\"outcome\":\"confirmed\",\"rung\":\"background_ax\",\"refusal_code\":null,\"image_sha256\":null,\"redacted\":true\(extra)}\n"
    }

    @Test func onlyTheThirteenKnownFieldsAreRead() throws {
        #expect(ReplayEvent.fields.count == 13)
        #expect(try ReplayController.parse(Data((event(1) + "\n" + event(4)).utf8)).map(\.seq) == [1, 4])
        let error = #expect(throws: ReplayError.unknownField(line: 2)) { try ReplayController.parse(Data((event(1) + event(2, extra: ",\"typed_text\":\"hunter\"")).utf8)) }
        #expect(error?.description.contains("typed_text") == false && error?.description.contains("hunter") == false)
        #expect(throws: ReplayError.badLine(1)) { try ReplayController.parse(Data("{\"seq\":1}".utf8)) }
    }

    @Test func eventsMustGoForward() {
        for second in [1, 0] {
            #expect(throws: ReplayError.outOfOrder(line: 2)) { try ReplayController.parse(Data((event(1) + event(second)).utf8)) }
        }
    }

    @Test func aBadFileShowsNothingAndMovingStaysInside() async throws {
        try await withSocketPath { path in
            let file = URL(fileURLWithPath: path), replay = ReplayController()
            try Data((event(1) + event(2)).utf8).write(to: file)
            try replay.load(file)
            replay.move(by: 9)
            #expect(replay.position == 1 && replay.line(at: 1).hasSuffix("[redacted]"))
            replay.move(by: -9)
            #expect(replay.position == 0)
            try Data((event(1) + "oops").utf8).write(to: file)
            #expect(throws: ReplayError.badLine(2)) { try replay.load(file) }
            #expect(replay.events.isEmpty && replay.current == nil)
        }
    }

    @Test func schedulesAreSortedAndAFailureClearsThem() async {
        actor Feed: ScheduleFeed {
            var fails = false
            func breakIt() { fails = true }
            func list() throws -> [ScheduledSession] {
                if fails { throw DaemonError.noAnswer }
                return [("late", 9_000), ("never", nil), ("soon", 1_000)].map {
                    ScheduledSession(id: $0.0, manifest: SessionManifest(label: $0.0, allowApps: []), cadence: "daily", nextRunMs: $0.1, lastResult: nil)
                }
            }
        }
        let feed = Feed(), schedules = ScheduleController(feed: feed)
        #expect(schedules.lines == ["No schedules"])
        await schedules.refresh()
        #expect(schedules.schedules.map(\.id) == ["soon", "late", "never"])
        #expect(schedules.lines[2] == "never:daily, next not planned, last never run")
        await feed.breakIt()
        await schedules.refresh()
        #expect(schedules.schedules.isEmpty && schedules.lines == [DaemonError.noAnswer.description])
    }
}

@Suite @MainActor struct PanicAndStatusTests {
    @Test func aStopThatWasDeliveredSaysWhatStopped() async {
        let panic = GlobalPanicController(registrar: FakeRegistrar()) { PanicReport(sessions: 2, tokens: 3, leases: 1, browsers: 0) }
        await panic.panic()
        #expect(panic.text == "Stopped 2 sessions, 3 tokens, 1 leases, 0 browsers, and an unreported number of substrates.")
        panic.acknowledge()
        #expect(panic.phase == .ready)
    }

    @Test(arguments: [DaemonError.offline("The daemon is not running."), .noAnswer]) func aStopThatFailedOrIsUnknownNeverSaysStopped(error: DaemonError) async {
        let panic = GlobalPanicController(registrar: FakeRegistrar()) { throw error }
        await panic.panic()
        #expect(panic.phase == .failed(error.description))
        #expect(panic.text == "Panic stop did not finish. \(error.description)")
        #expect(BadgeState.derive(panic: panic.phase, approvals: 0, sessions: []) == .panic)
    }

    @Test func theShortcutReportsWhetherItWorks() {
        let registrar = FakeRegistrar(), panic = GlobalPanicController(registrar: registrar) { throw DaemonError.noAnswer }
        registrar.accepts = false
        panic.enableShortcut()
        #expect(!panic.shortcutActive)
        registrar.accepts = true
        panic.enableShortcut()
        #expect(panic.shortcutActive)
        panic.disableShortcut()
        #expect(!panic.shortcutActive && registrar.fire == nil)
    }

    @Test func theBadgeShowsTheMostUrgentThing() {
        let sessions = [summary("s-1"), summary("s-2", state: "stopped")]
        #expect(BadgeState.derive(panic: .stopping, approvals: 1, sessions: sessions) == .panic)
        #expect(BadgeState.derive(panic: .ready, approvals: 1, sessions: sessions) == .approvalPending(1))
        #expect(BadgeState.derive(panic: .ready, approvals: 0, sessions: sessions) == .active(1))
        #expect(BadgeState.derive(panic: .ready, approvals: 0, sessions: [sessions[1]]) == .idle)
    }

    @Test func theMenuFollowsTheDaemon() async throws {
        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path, answer: answerLikeTheDaemon)
            let status = StatusItemController(client: client(path), panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer })
            #expect(status.healthText == "Checking the daemon" && status.badge == .idle)
            await status.monitor.refresh()
            status.hostProblem = "old news"
            #expect(status.healthText == "Daemon connected" && status.badge == .active(1))
            status.select(sessionId: "not there")
            #expect(status.selectedSessionId == nil && status.selected?.sessionId == "s-1")
            daemon.stop()
            await status.monitor.refresh()
            #expect(status.selected == nil && status.badge == .idle)
        }
    }

    private func rasterizeMenuBarIcon(_ image: NSImage) -> [UInt8] {
        let rep = NSBitmapImageRep(
            bitmapDataPlanes: nil,
            pixelsWide: 36,
            pixelsHigh: 36,
            bitsPerSample: 8,
            samplesPerPixel: 4,
            hasAlpha: true,
            isPlanar: false,
            colorSpaceName: .deviceRGB,
            bytesPerRow: 0,
            bitsPerPixel: 0
        )!
        rep.size = NSSize(width: 18, height: 18)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
        image.draw(in: NSRect(x: 0, y: 0, width: 18, height: 18))
        NSGraphicsContext.restoreGraphicsState()
        let byteCount = rep.bytesPerRow * rep.pixelsHigh
        return Array(UnsafeBufferPointer(start: rep.bitmapData!, count: byteCount))
    }

    @Test func customMenuBarTemplateIconsAreValidAndPairwiseDistinct() {
        let states: [BadgeState] = [.idle, .active(1), .approvalPending(1), .panic]
        var buffers: [[UInt8]] = []

        for state in states {
            let image = state.makeMenuBarImage()
            #expect(image.size == NSSize(width: 18, height: 18))
            #expect(image.isTemplate)
            #expect(image.accessibilityDescription == state.label)

            let pixels = rasterizeMenuBarIcon(image)
            var opaqueCount = 0
            var transparentCount = 0
            for offset in stride(from: 3, to: pixels.count, by: 4) {
                if pixels[offset] > 0 { opaqueCount += 1 }
                else { transparentCount += 1 }
            }
            #expect(opaqueCount > 0, "rendered icon for \(state.label) must draw visible template ink")
            #expect(transparentCount > 0, "rendered icon for \(state.label) must preserve transparent cutouts")
            buffers.append(pixels)
        }

        for i in 0..<buffers.count {
            for j in (i + 1)..<buffers.count {
                #expect(
                    buffers[i] != buffers[j],
                    "menu-bar icons for \(states[i].label) and \(states[j].label) must be visually distinct"
                )
            }
        }
    }

    private func allViews(in root: NSView) -> [NSView] {
        var result: [NSView] = [root]
        for child in root.subviews { result.append(contentsOf: allViews(in: child)) }
        return result
    }

    private func isDescendant(_ view: NSView, of ancestor: NSView) -> Bool {
        var current = view.superview
        while let parent = current {
            if parent === ancestor { return true }
            current = parent.superview
        }
        return false
    }

    private func sessionJSON(
        id: String,
        label: String,
        state: String,
        createdAtMs: UInt64,
        lastActivityMs: UInt64
    ) -> String {
        let escapedLabel = label.replacingOccurrences(of: "\"", with: "\\\"")
        return "{\"session_label\":\"\(escapedLabel)\",\"session_id\":\"\(id)\",\"mode\":\"background\",\"state\":\"\(state)\",\"background_only\":true,\"created_at_ms\":\(createdAtMs),\"last_activity_ms\":\(lastActivityMs)}"
    }

    @Test func popoverBoundsMoreThanTwentySessionsOrdersActiveFirstAndTruncatesLongLabels() async throws {
        let longLabel = "long-label-" + String(repeating: "segment-", count: 14) + "tail"
        #expect(longLabel.count >= 120)

        // Mix 22 inactive sessions (ended / idle_expired / panic_stopped) BEFORE and AFTER 3 active sessions
        // so the test proves active-first ordering and most-recent-5 capping are not accidental.
        var entries: [String] = []
        let inactiveStates = ["ended", "idle_expired", "panic_stopped"]
        for idx in 1...11 {
            let state = inactiveStates[(idx - 1) % inactiveStates.count]
            entries.append(sessionJSON(
                id: "ended-\(idx)",
                label: idx == 11 ? longLabel : "ended-session-\(idx)",
                state: state,
                createdAtMs: UInt64(idx * 10),
                lastActivityMs: UInt64(idx * 100)
            ))
        }
        for idx in 1...3 {
            entries.append(sessionJSON(
                id: "active-\(idx)",
                label: idx == 2 ? longLabel : "active-session-\(idx)",
                state: "active",
                createdAtMs: UInt64(500 + idx),
                lastActivityMs: UInt64(5_000 + idx)
            ))
        }
        for idx in 12...22 {
            let state = inactiveStates[(idx - 1) % inactiveStates.count]
            entries.append(sessionJSON(
                id: "ended-\(idx)",
                label: "ended-session-\(idx)",
                state: state,
                createdAtMs: UInt64(idx * 10),
                lastActivityMs: UInt64(idx * 100)
            ))
        }
        let psArray = "[\(entries.joined(separator: ","))]"

        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path) { request in
                if request["method"] as? String == "ps" { return ok(request, psArray) }
                return answerLikeTheDaemon(request)
            }
            defer { daemon.stop() }

            let status = StatusItemController(
                client: client(path),
                panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer }
            )
            await status.monitor.refresh()
            #expect(status.monitor.sessions.count == 25)
            #expect(status.orderedSessions.prefix(3).map(\.sessionId) == ["active-1", "active-2", "active-3"])
            #expect(status.orderedSessions.dropFirst(3).allSatisfy { !$0.isActive })
            #expect(status.orderedSessions.dropFirst(3).prefix(5).map(\.sessionId) == ["ended-22", "ended-21", "ended-20", "ended-19", "ended-18"])

            // 1. Collapsed default view: 3 active + 5 most recent ended = 8 visible rows + disclosure toggle.
            let collapsedRoot = status.makePopoverContentView()
            let collapsedViews = allViews(in: collapsedRoot)
            let collapsedScroll = try #require(collapsedViews.compactMap { $0 as? NSScrollView }.first)
            let collapsedDoc = try #require(collapsedScroll.documentView)
            #expect(collapsedDoc.isFlipped)
            #expect(collapsedScroll.frame.height > 0 && collapsedScroll.frame.height <= StatusItemController.maxSessionsListHeight)
            #expect(collapsedRoot.frame.width <= StatusItemController.popoverWidth)

            let collapsedRowButtons = allViews(in: collapsedDoc).compactMap { $0 as? NSButton }.filter { $0.identifier?.rawValue.hasPrefix("sessionSelectButton-") == true }
            #expect(collapsedRowButtons.count == 8)
            #expect(collapsedRowButtons[0].title == "active-session-1")
            #expect(collapsedRowButtons[1].title == longLabel)
            #expect(collapsedRowButtons[2].title == "active-session-3")
            #expect(collapsedRowButtons[3].title == "ended-session-22")

            let showAllButton = try #require(
                collapsedViews.compactMap { $0 as? NSButton }.first { $0.title == "Show all 22 ended" }
            )
            #expect(!isDescendant(showAllButton, of: collapsedScroll))

            // Panic stop and Quit must sit outside the scroll view and stay reachable.
            let collapsedPanic = try #require(
                collapsedViews.compactMap { $0 as? NSButton }.first { $0.title.hasPrefix("Panic stop") }
            )
            let collapsedQuit = try #require(
                collapsedViews.compactMap { $0 as? NSButton }.first { $0.title == "Quit" }
            )
            #expect(!isDescendant(collapsedPanic, of: collapsedScroll))
            #expect(!isDescendant(collapsedQuit, of: collapsedScroll))

            // 2. Toggle showAllEnded via disclosure button: all 25 rows appear inside bounded NSScrollView.
            showAllButton.performClick(nil)
            #expect(status.showAllEnded)
            let expandedRoot = status.makePopoverContentView()
            let expandedViews = allViews(in: expandedRoot)
            let expandedScroll = try #require(expandedViews.compactMap { $0 as? NSScrollView }.first)
            let expandedDoc = try #require(expandedScroll.documentView)
            #expect(expandedDoc.isFlipped)
            #expect(expandedScroll.frame.height <= StatusItemController.maxSessionsListHeight)
            #expect(expandedDoc.frame.height > StatusItemController.maxSessionsListHeight)
            #expect(expandedRoot.frame.width <= StatusItemController.popoverWidth)
            #expect(expandedRoot.frame.height < 800, "total popover height must stay bounded even with 25 sessions")

            let expandedRowButtons = allViews(in: expandedDoc).compactMap { $0 as? NSButton }.filter { $0.identifier?.rawValue.hasPrefix("sessionSelectButton-") == true }
            #expect(expandedRowButtons.count == 25)
            #expect(expandedRowButtons.prefix(3).allSatisfy { ($0.accessibilityLabel() ?? "").contains("  active  ") })
            #expect(expandedRowButtons.dropFirst(3).allSatisfy { !($0.accessibilityLabel() ?? "").contains("  active  ") })

            let expectedLabels = status.visibleSessions.map { displaySafe($0.sessionLabel) }
            for (button, expectedLabel) in zip(expandedRowButtons, expectedLabels) {
                #expect(button.lineBreakMode == .byTruncatingMiddle)
                #expect(button.usesSingleLineMode)
                #expect(button.toolTip == expectedLabel)
                #expect(button.frame.width <= StatusItemController.popoverWidth)
            }

            let hideOlderButton = try #require(
                expandedViews.compactMap { $0 as? NSButton }.first { $0.title == "Hide older ended" }
            )
            #expect(!isDescendant(hideOlderButton, of: expandedScroll))

            let expandedPanic = try #require(
                expandedViews.compactMap { $0 as? NSButton }.first { $0.title.hasPrefix("Panic stop") }
            )
            let expandedQuit = try #require(
                expandedViews.compactMap { $0 as? NSButton }.first { $0.title == "Quit" }
            )
            #expect(!isDescendant(expandedPanic, of: expandedScroll))
            #expect(!isDescendant(expandedQuit, of: expandedScroll))

            // Verify top-to-bottom stack placement: Panic stop above scroll view, Quit below it.
            let rootStack = try #require(expandedRoot as? NSStackView)
            let scrollIdx = try #require(rootStack.arrangedSubviews.firstIndex { $0 === expandedScroll })
            let panicIdx = try #require(rootStack.arrangedSubviews.firstIndex { $0 === expandedPanic })
            let quitIdx = try #require(rootStack.arrangedSubviews.firstIndex { isDescendant(expandedQuit, of: $0) || $0 === expandedQuit })
            #expect(panicIdx < scrollIdx && scrollIdx < quitIdx)

            // 3. Selection stays intact across expanded and collapsed states.
            status.select(sessionId: "ended-1")
            #expect(status.selected?.sessionId == "ended-1")
            hideOlderButton.performClick(nil)
            #expect(!status.showAllEnded)
            #expect(status.selected?.sessionId == "ended-1")
            status.select(sessionId: "active-2")
            #expect(status.selected?.sessionId == "active-2")
        }
    }

    @Test func popoverClampsScrollHeightToContentAndOmitsDisclosureWhenFewEndedSessions() async throws {
        let entries = [
            sessionJSON(id: "active-1", label: "active-only", state: "active", createdAtMs: 1, lastActivityMs: 20),
            sessionJSON(id: "ended-1", label: "ended-one", state: "ended", createdAtMs: 1, lastActivityMs: 10),
        ]
        let psArray = "[\(entries.joined(separator: ","))]"

        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path) { request in
                if request["method"] as? String == "ps" { return ok(request, psArray) }
                return answerLikeTheDaemon(request)
            }
            defer { daemon.stop() }

            let status = StatusItemController(
                client: client(path),
                panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer }
            )
            await status.monitor.refresh()
            let root = status.makePopoverContentView()
            let views = allViews(in: root)
            let scroll = try #require(views.compactMap { $0 as? NSScrollView }.first)
            #expect(scroll.frame.height > 0 && scroll.frame.height < StatusItemController.maxSessionsListHeight)
            let disclosure = views.compactMap { $0 as? NSButton }.first { $0.title.contains("ended") && ($0.title.hasPrefix("Show all") || $0.title.hasPrefix("Hide older")) }
            #expect(disclosure == nil)
        }
    }

    @Test func popoverPreservesScrollOffsetGuardsHiddenSelectedLimitsAndBoundsSchedules() async throws {
        struct ManySchedulesFeed: ScheduleFeed {
            let count: Int
            func list() async throws -> [ScheduledSession] {
                (1...count).map { idx in
                    ScheduledSession(
                        id: "sched-\(idx)",
                        manifest: SessionManifest(label: "nightly-job-\(idx)", allowApps: ["com.apple.TextEdit"]),
                        cadence: "daily",
                        nextRunMs: UInt64(idx * 1_000),
                        lastResult: "confirmed"
                    )
                }
            }
        }

        var entries: [String] = []
        for idx in 1...20 {
            entries.append(sessionJSON(
                id: "ended-\(idx)",
                label: "ended-session-\(idx)",
                state: "ended",
                createdAtMs: UInt64(idx * 10),
                lastActivityMs: UInt64(idx * 100)
            ))
        }
        let psArray = "[\(entries.joined(separator: ","))]"

        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path) { request in
                if request["method"] as? String == "ps" { return ok(request, psArray) }
                return answerLikeTheDaemon(request)
            }
            defer { daemon.stop() }

            let schedules = ScheduleController(feed: ManySchedulesFeed(count: 25))
            await schedules.refresh()
            let status = StatusItemController(
                client: client(path),
                panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer },
                schedules: schedules
            )
            await status.monitor.refresh()
            status.toggleShowAllEnded()
            status.select(sessionId: "ended-1")

            // 1. Scroll offset must survive redraws for both Sessions and Schedules.
            let firstRoot = status.makePopoverContentView()
            let firstScrollViews = allViews(in: firstRoot).compactMap { $0 as? NSScrollView }
            #expect(firstScrollViews.count == 2)
            let firstSessionsScroll = try #require(firstScrollViews.first)
            let firstSchedulesScroll = try #require(firstScrollViews.last)
            firstSessionsScroll.contentView.scroll(to: NSPoint(x: 0, y: 110))
            firstSessionsScroll.reflectScrolledClipView(firstSessionsScroll.contentView)
            firstSchedulesScroll.contentView.scroll(to: NSPoint(x: 0, y: 60))
            firstSchedulesScroll.reflectScrolledClipView(firstSchedulesScroll.contentView)
            #expect(firstSessionsScroll.contentView.bounds.origin.y == 110)
            #expect(firstSchedulesScroll.contentView.bounds.origin.y == 60)

            let secondRoot = status.makePopoverContentView()
            let secondViews = allViews(in: secondRoot)
            let secondScrollViews = secondViews.compactMap { $0 as? NSScrollView }
            #expect(secondScrollViews.count == 2)
            let secondSessionsScroll = try #require(secondScrollViews.first)
            let secondSchedulesScroll = try #require(secondScrollViews.last)
            #expect(secondSessionsScroll.contentView.bounds.origin.y == 110)
            #expect(secondSchedulesScroll.contentView.bounds.origin.y == 60)

            // 2. Schedules must be bounded in their own capped scroll view so Replay… and Quit stay reachable.
            let schedulesDoc = try #require(secondSchedulesScroll.documentView)
            #expect(schedulesDoc.isFlipped)
            #expect(secondSchedulesScroll.frame.height > 0 && secondSchedulesScroll.frame.height <= StatusItemController.maxSchedulesListHeight)
            #expect(schedulesDoc.frame.height > StatusItemController.maxSchedulesListHeight)
            #expect(secondRoot.frame.height < 850)
            let replayButton = try #require(secondViews.compactMap { $0 as? NSButton }.first { $0.title == "Replay…" })
            let quitButton = try #require(secondViews.compactMap { $0 as? NSButton }.first { $0.title == "Quit" })
            #expect(!isDescendant(replayButton, of: secondSchedulesScroll) && !isDescendant(quitButton, of: secondSchedulesScroll))
            let rootStack = try #require(secondRoot as? NSStackView)
            let schedIdx = try #require(rootStack.arrangedSubviews.firstIndex { $0 === secondSchedulesScroll })
            let quitRowIdx = try #require(rootStack.arrangedSubviews.firstIndex { isDescendant(quitButton, of: $0) || $0 === quitButton })
            #expect(schedIdx < quitRowIdx)

            // 3. Collapsing ended sessions while an older ended session is selected must guard and clarify Limits…
            status.toggleShowAllEnded()
            #expect(!status.showAllEnded && status.selected?.sessionId == "ended-1")
            #expect(status.isSelectedSessionHidden)
            let collapsedRoot = status.makePopoverContentView()
            let collapsedViews = allViews(in: collapsedRoot)
            let limitsButton = try #require(
                collapsedViews.compactMap { $0 as? NSButton }.first { $0.title == "Limits…" }
            )
            #expect(!limitsButton.isEnabled)
            let hiddenNote = collapsedViews.compactMap { $0 as? NSTextField }.first { $0.stringValue.contains("is hidden") }
            #expect(hiddenNote != nil)

            // Selecting a visible session re-enables Limits… and removes the hidden-session note.
            status.select(sessionId: "ended-20")
            #expect(!status.isSelectedSessionHidden)
            let visibleRoot = status.makePopoverContentView()
            let visibleViews = allViews(in: visibleRoot)
            let visibleLimits = try #require(visibleViews.compactMap { $0 as? NSButton }.first { $0.title == "Limits…" })
            #expect(visibleLimits.isEnabled)
            #expect(visibleViews.compactMap { $0 as? NSTextField }.first { $0.stringValue.contains("is hidden") } == nil)
        }
    }

    @Test func summaryIncludesHiddenEndedCountWhenOlderEndedSessionsChangeWhileCollapsed() async throws {
        func makeArray(_ count: Int) -> String {
            // Keep the 5 most recent sessions ("ended-top-1".."ended-top-5") identical while adding older ones.
            var entries: [String] = []
            for idx in 1...5 {
                entries.append(sessionJSON(
                    id: "ended-top-\(idx)",
                    label: "recent-\(idx)",
                    state: "ended",
                    createdAtMs: UInt64(1_000 + idx),
                    lastActivityMs: UInt64(10_000 + idx)
                ))
            }
            for idx in 1...(count - 5) {
                entries.append(sessionJSON(
                    id: "ended-old-\(idx)",
                    label: "old-\(idx)",
                    state: "ended",
                    createdAtMs: UInt64(idx),
                    lastActivityMs: UInt64(idx)
                ))
            }
            return "[\(entries.joined(separator: ","))]"
        }

        let psSix = makeArray(6)
        let psSeven = makeArray(7)
        let state = NSLock()
        nonisolated(unsafe) var useSeven = false

        try await withSocketPath { path in
            let daemon = try FakeDaemon(path: path) { request in
                if request["method"] as? String == "ps" {
                    let payload = state.withLock { useSeven ? psSeven : psSix }
                    return ok(request, payload)
                }
                return answerLikeTheDaemon(request)
            }
            defer { daemon.stop() }

            let status = StatusItemController(
                client: client(path),
                panic: GlobalPanicController(registrar: FakeRegistrar()) { throw DaemonError.noAnswer }
            )
            await status.monitor.refresh()
            #expect(!status.showAllEnded)
            #expect(status.hiddenEndedCount == 1)
            let visibleBefore = status.visibleSessions.map(\.sessionId)
            let summaryBefore = status.summary

            state.withLock { useSeven = true }
            await status.monitor.refresh()
            #expect(status.hiddenEndedCount == 2)
            #expect(status.visibleSessions.map(\.sessionId) == visibleBefore)
            #expect(status.summary != summaryBefore)
            #expect(status.summary.contains("hidden-ended:2"))
        }
    }
}
