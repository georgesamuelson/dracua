# Dracua blueprint

How dracua is meant to work, and the order it gets built. `SPEC.md` tracks what exists today.

## 1. What it is

- **The engine, `dracua`** (Phases 1 to 3): a command line, local daemon, and MCP server that let any agent
  or script drive desktop apps and browsers in the background.
- **The app, `Dracua`** (Phase 4): a menu-bar companion that talks to the same daemon. It holds the macOS
  permissions once, shows live sessions, lets a person take over, and stops everything on demand. It
  contains no automation of its own.

There is no model inside. Dracua takes requests and returns results. Every request, response, outcome,
refusal code, and manifest conforms to `contract/schema.json` (`0.2.0-draft`, protocol 1), which defines
the three MCP tools (`apps`, `browser`, and `computer`), daemon RPC, C ABI, and SDK bindings.

## 2. Where the time goes

Most of the wait in computer use is the model thinking between calls, not the click. So dracua cuts the
number of calls and the size of each answer:

- Text snapshots first. An image is sent only when text is not enough.
- Batches and small bounded scripts, so a known sequence takes one call.
- A fresh view token in every result, so the next action needs no extra snapshot.
- Waits that end when the app settles, not after a fixed delay.

Speed and size targets are in `docs/RESEARCH-SYNTHESIS.md`, section 2.

## 3. The action ladder

| Rung | Method | Use it when |
|---|---|---|
| 1 `rung1_accessibility` | The app's own accessibility action | The element offers one |
| 2 `rung2_background_pixel` | An event sent to one process | There is no action, and the app is known to accept events |
| 3 `rung3_browser_cdp` | The browser's DevTools channel | The target is a web page |
| 4 `rung4_foreground_hid` | One real foreground action | Nothing else works, and the user granted it |

Dracua picks the first rung the app supports, so web content goes straight to Rung 3. It does not try a
rung that `docs/action-support.md` says will fail.

Where a session runs is a separate choice: the normal desktop, a virtual display, a second macOS login
session, or a headless virtual machine. An app that needs real input can run on one of the others without
touching the user's screen.

## 4. One action, start to finish

1. Match the caller token to a session and its manifest.
2. Spend the view or capture token.
3. Check the window's identity, bounds, display layout, and policy.
4. Choose a rung. If none is allowed, refuse before sending anything.
5. Act.
6. Read again, only the part that should have changed.
7. Classify the result, attach the evidence, and return a new view token.

If the user touches the target or switches apps during step 5, dracua stops, reports it, and leaves the
user where they are.

## 5. Sessions

- One daemon runs many labeled sessions. Each has its own allowlist, rate limit, idle limit, and tokens.
- Background sessions run side by side. Only one session at a time can hold the live cursor on a display,
  one action at a time.
- When a session ends, its tokens, browser, and virtual display end with it. `doctor` reports anything left
  behind.

## 6. Packages and boundaries

| Package | Holds | May not |
|---|---|---|
| `dracua.core` | Ladder, policy, tokens, outcomes, and coordinates | Touch any host service or FFI |
| `dracua.daemon` | Sessions, limits, the cursor lock, and the socket | Contain OS types |
| `dracua.mcp` | The stdio server, which forwards to the daemon | Add fields the contract lacks |
| `dracua.cli` | Commands, and the place where real layers are provided | Contain policy |
| `dracua.macos` | The native shim behind a pure C header | Leak an OS type |

The core defines a `PlatformBackend` made of small services: accessibility, windows, input, capture,
display, and browser. Tests provide fakes. The CLI and daemon provide the real ones.

| Layer | macOS (Phase 1) | Windows (Phase 3) | Linux (Phase 3) |
|---|---|---|---|
| Elements | Accessibility API | UI Automation | AT-SPI2 |
| Input | Background events to one process | Control patterns and `SendInput` | XTest or desktop portals |
| Capture | ScreenCaptureKit | Windows Graphics Capture | PipeWire or X11 |
| Isolation | Virtual display or second login | Remote session or virtual machine | Xvfb |

Each backend reports what it can really do. A missing feature is a clear refusal, never a guess.

## 7. Why Blood

- **Capability limits.** A package cannot provide a host service it did not declare. Together with the two
  other rules in `AGENTS.md`, that keeps the core free of OS access.
- **Linear types.** Inside the process, using a view token twice, or dropping one, is a compile error.
- **Deterministic tests.** Clocks, files, and task order can all be replaced, so locking and expiry rules
  can be tested without a desktop.
- **Pinned risk.** Blood is pre-alpha. The toolchain is pinned, and OS code sits in plain C and Objective-C.

## 8. Safety

- Deny by default. An empty allowlist allows nothing.
- `background_only` is a wall, not advice.
- Isolated browser profiles, with a separate expiring grant for a signed-in one.
- Secrets are redacted in memory. Recording is off by default, and so are recorded images.
- The daemon listens on a local socket only. Remote use goes through SSH or a private network.

## 9. Known hard cases

- **Phone mirroring and similar apps** accept only real foreground input. In a background session dracua
  refuses them. A simulator or a test runner on the device is the better route.
- **Games, 3D tools, and custom-drawn apps** expose few elements and ignore background events. They need a
  virtual display.
- **Electron and similar apps** can repeat back a value they never applied. Dracua marks them as an echo
  risk and does not confirm from that value alone.

## 10. Build order

1. **Core driver:** contract, policy, tokens, ladder, macOS shim, signing, and the Phase 1 commands
   (`doctor`, `inspect`, `act`, `capture`, `ps`, `version`, and `help`).
2. **Agent-ready:** `dracua mcp`, `dracua call`, the browser channel, batches, scripts, `dracua setup`, and
   the interactive site.
3. **Many sessions:** the full daemon, redacted recordings and replay, remote use, the C ABI, Windows, and
   Linux.
4. **`Dracua.app`:** permission host, live view, takeover, schedules, and panic stop.
