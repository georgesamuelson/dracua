import AppKit
import DracuaAppCore

@MainActor final class AppDelegate: NSObject, NSApplicationDelegate {
    private let status = StatusItemController(client: DaemonClient())

    func applicationDidFinishLaunching(_ notification: Notification) { status.install() }
    func applicationWillTerminate(_ notification: Notification) { status.uninstall() }
}

let app = NSApplication.shared
let delegate = AppDelegate()
app.delegate = delegate
app.setActivationPolicy(.accessory)
app.run()
