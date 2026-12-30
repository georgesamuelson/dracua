import AppKit
import DracuaAppCore

@MainActor final class AppDelegate: NSObject, NSApplicationDelegate {
    private let status: StatusItemController
    private let host: DaemonHostController

    override init() {
        let client = DaemonClient()
        status = StatusItemController(client: client)
        host = DaemonHostController(client: client)
        super.init()
        host.onChange = { [weak self] in self?.status.hostProblem = self?.host.problem }
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        status.install()
        Task { await host.start(); await status.monitor.refresh() }
    }

    func applicationWillTerminate(_ notification: Notification) {
        status.uninstall()
        host.stop()
    }
}

let app = NSApplication.shared
let delegate = AppDelegate()
app.delegate = delegate
app.setActivationPolicy(.accessory)
app.run()
