# What each app and OS really does

The record of how apps respond to each way of acting. Test once, write it down, and let the driver choose
from facts.

> **Empirical status (updated 2026-12-31 on macOS 27.2.1 / 26B131, `arm64`, `dracua 0.1.2`, `macos_abi=5`).**
> Tier 2 background runs have been verified on Developer ID signed, Apple-notarized `dracua 0.1.2` for
> `dracua mcp` cold boot (5 runs), `apps.windows` and `apps.list` discovery, `computer.verify`, Messages
> (`com.apple.MobileSMS`, Mac Catalyst) Rung 1 `ax_set_value`, Rung 1 `ax_press`, and Rung 2 `Return`
> (`macos_pid_event`), Microsoft Outlook background `New Mail` compose, Subject `ax_set_value`
> (`confirmed`), and destructive `"Discard"` auto-refusal, Calculator (`7 × 6 = 42`), TextEdit
> cold-to-first-confirmed E2E, 5-step edit, 100-call mixed soak, `--secret-stdin` in-memory redaction, and
> 5-run JPEG `capture`, read-only `inspect` on Finder, Safari, and Notes, 4-app background ping-pong (12
> ops across `TextEdit`, `Calculator`, `Finder`, and `Outlook`), isolated Chrome CDP (live website and
> 10-cycle form churn), and live policy/token guardrails (plus the `2026-12-30` `Dracua.app` `40.2 MB` idle
> footprint), all with `0` focus steals. Every other macOS app (`Mail`, `System Settings`, Electron, and
> other Catalyst apps), mutating actions on `Finder`, `Safari`, and `Notes`, Rung 2 `Hover`, `Scroll`, and
> `Drag`, Rung 4 foreground actions, mid-flight window move, human takeover interruption, and Windows rows
> remain **`Untested`**, while live Linux runtime rows remain **`Not implemented`** (fail closed).
> "Expected" means research points that way; never copy an expected value into code as if it were proven.

## Words used in the tables

| Word | Meaning |
|---|---|
| Confirmed | Works, and a trustworthy read shows it |
| Echo-risk | The app may repeat a value it never applied |
| Unverifiable | Input is accepted, and nothing trustworthy can be read |
| No-op | Input is accepted and ignored |
| Foreground only | Needs real frontmost input; refused when `background_only` is true |
| Refused | Dracua's policy blocks it |
| Unresponsive | The app did not answer in time |
| N/A | The method does not apply |
| Not implemented | Runtime path is not implemented yet and fails closed |
| Untested | No evidence yet |

## macOS

| App or framework | Rung 1 accessibility | Rung 2 background event | Rung 3 browser | Rung 4 foreground | Surface kind | Best route | Notes | Verified |
|---|---|---|---|---|---|---|---|---|
| Calculator (`com.apple.calculator`) | Confirmed (`ax_press`) | Untested | N/A | Untested | `native_appkit` | 1 | `7 × 6 = 42` `5/5` confirmed in 164–409 ms/step, 0 focus steals, live `AXStaticText` readback `42` (note: untitled helper strip required `--window-id` until fixed); also verified inside 4-app background ping-pong (12/12 OK in 4.47 s, 0 focus steals); macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| TextEdit (`com.apple.TextEdit`) | Confirmed (`inspect`, `ax_set_value`, `--secret-stdin`, and `capture`) | Untested | N/A | Untested | `native_appkit` | 1 | Cold-to-first-confirmed E2E: 419.8 ms (`confirmed`, 0 focus steals); 5-step background edit: 1,053.0 ms total (171.6 ms median/step, 5/5 `confirmed`, 0 focus steals); 100-call mixed soak (`50 inspect` + `50 act`): 50/50 (100%) `confirmed`, p50 108.9 ms, p95 150.9 ms, p99 189.0 ms, 0 focus steals, daemon RSS 35.97 -> 35.84 MB (zero leak); 5-run `dracua capture` (1280 px max edge): 120.6 ms median (116.0 ms min), 23.9 KB JPEG, 0 focus steals; `--secret-stdin` redaction: `confirmed` in 458.1 ms, 0 leaked bytes; 4-app ping-pong participant (12/12 OK in 4.47 s, 0 focus steals); macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| Finder (`com.apple.finder`) | Read-only `inspect` verified; mutating actions Untested | Untested | N/A | Untested | `native_appkit` | 1 | Compact vs. verbose `inspect` 9.6× smaller (`surface_kind: native_appkit`, 0 focus steals); 4-app ping-pong participant (12/12 OK in 4.47 s, 0 focus steals); all mutating actions stay Untested; macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| Microsoft Outlook (`com.microsoft.Outlook`) | Confirmed (`inspect`, `ax_press`, and Subject `ax_set_value`) | Untested | N/A | Untested | `unknown` | 1 | Live background `New Mail` spawned compose window (0 focus steals); Subject `ax_set_value` confirmed in 221 ms (235.9 ms CLI total, `surface_kind: unknown`, attribute-backed two-read verification); destructive `"Discard"` auto-refused in 36 ms; 4-app ping-pong participant (12/12 OK in 4.47 s, 0 focus steals); macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| Messages (`com.apple.MobileSMS`, Mac Catalyst) | Confirmed (`ax_set_value` and `ax_press`) | Confirmed (`Return` via `macos_pid_event`; other Rung 2 actions Untested) | N/A | Untested | `catalyst` | 1, then 2 | Live background Rung 1 `ax_set_value` (Search and message box), Rung 1 `ax_press` (focus), and Rung 2 `Return` (`macos_pid_event`) all confirmed with 0 focus steals; macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| Notes (`com.apple.Notes`) | Read-only `inspect` verified; mutating actions Untested | Untested | N/A | Untested | `native_appkit` | 1 | Read-only `inspect` verified (`native_appkit`, 0 focus steals); attribute-backed two-read verification applies (`#238`), and all mutating actions remain Untested; macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| Mail (`com.apple.mail`) | Untested | Untested | N/A | Untested | `native_appkit` | 1 | Embeds WebKit web content like Safari; attribute-backed two-read verification applies (`#238`), and live behavior remains Untested | Untested |
| System Settings | Expected: Confirmed | Untested | N/A | Untested | `native_appkit` | 1 | Check that set values stick | Untested |
| Safari (`com.apple.Safari`) | Read-only `inspect` verified; mutating actions Untested | Untested | N/A | Untested | `native_appkit` | 1 | Read-only `inspect` verified (173.2 ms, 172 elements, 0 focus steals); web content and all mutating actions remain Untested; attribute-backed two-read verification applies (`#238`); macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| Chromium browsers | Expected: sparse until asked twice | Expected: unreliable in web content | Verified lifecycle, read, and web-form input (`open`, `dom_snapshot`, `type`, `click`, `eval_readonly`, and `close`) | Expected: Confirmed | `chromium` | 3 | Live website (`https://georgesamuelson.github.io/dracua/`) `dom_snapshot` 79.5 ms + `eval_readonly` 19.3 ms; 10-cycle isolated Chrome CDP form churn 10/10 (100%) OK at 1,056.8 ms median (994.8 ms min), `type` 90–94 ms, `click 'Apply Note'` 134 ms, automatic destructive refusal on `'Submit Order'` 51.2 ms, 0 leaks (0 leaked temp dirs and 0 leaked Chrome processes); Rung 1, Rung 2, and Rung 4 remain Untested; macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| Electron apps | Expected: Echo-risk | Expected: unreliable | Only with a debug port | Expected: Confirmed | `electron` | 3, then 1 | The tree can pause while the window is covered | Untested |
| Other Catalyst apps | Expected: Echo-risk | Untested | N/A | Untested | `catalyst` | 1 | A placeholder can look like a value; see Messages (`com.apple.MobileSMS`) above for the one verified Catalyst row | Untested |
| Spreadsheet cells in office suites | Expected: No-op on direct value writes | Untested | N/A | Untested | `sparse` | 1, then keys | Only visible cells may be listed | Untested |
| Games, 3D tools, and custom-drawn apps | Expected: sparse | Expected: No-op | N/A | Expected: Unverifiable | `canvas_gpu` | Virtual display | Events are filtered by their source | Untested |
| Tk and other apps that read the real pointer | Untested | Refused (`pointer_reading_toolkit`) | N/A | Expected: Confirmed | `sparse` | 4, or a virtual display | A background click lands at the user's cursor | Untested |
| Java desktop apps | Untested | Expected: Confirmed | N/A | Untested | `unknown` | 1 | | Untested |
| Phone mirroring | Expected: No-op | Foreground only | N/A | Expected: works, and takes focus | `sparse` | Refuse | Use a simulator or an on-device test runner | Untested |
| A terminal with secure keyboard entry on | Untested | Expected: No-op for keys | N/A | Untested | `native_appkit` | Refuse keys | `unsupported_surface` | Untested |
| Locked screen or sleeping display | Refused | Refused | Refused for headed windows | Refused | | | `screen_locked` or `display_asleep` | Untested |

### Measured on this Mac

2026-12-29, macOS 27.2.1 (26B131), `arm64`, one Retina display, dracua 0.1.0-dev with macOS ABI 2.
These are read-only system probes. No app was read, clicked, typed into, or captured. `dracua doctor`
reported the sizes, the scale, and the signing. The `CGDisplayPixelsWide` value and the two missing symbols
were also looked up directly, outside dracua.

- **Points and pixels:** `CGDisplayPixelsWide` returned 1440 on a display with 2880 real pixels across, so
  on a Retina display it reports logical points. The shim takes physical pixels from
  `CGDisplayCopyDisplayMode`: 2880x1800 pixels, 1440x900 points, and a scale of 2.0.
- **App-by-app accessibility:** `kAXTrustedCheckTargetAllApplications` and
  `kAXTrustedCheckOptionTargetBundleIdentifier` are absent on this build. They are expected from macOS 27.3.
  The shim looks them up at run time, so here it can report only `all_apps` or `none`.
- **Password fields:** the shim recognizes `AXSecureTextField` by subrole (or role) and never asks for the
  value. This is what the code does. No real password field has been read yet, so the app result is
  untested.
- **`doctor` on a local build:** signing is `cdhash`, so a permission given to one build is not expected
  to carry over to the next (not tested). `direct_capture` is always `not_determined`, because only a real capture can tell.

### What macOS ABI 5 can do

2026-12-31, macOS 27.2.1 (`26B131`), `arm64`, `dracua 0.1.2` (`macos_abi=5`, `12` symbols, `851` ASan/UBSan
shim checks). These bullets describe the ABI 5 shim unit checks, which used made-up elements, windows, and
counters without sending live events; verified Tier 2 live macOS rows are recorded separately in the macOS
table above and the Tier 2 section below.

- **A click names its window.** `window_id` picks the window, so two windows of one app that overlap are no
  longer refused. The window must belong to the process, be on screen on the normal layer, and contain the
  point (with inclusive right and bottom edge tolerance clamped inside the window). Window lookup resolves
  `_AXUIElementGetWindow` dynamically with a 1 pt frame fallback.
- **Hover, Scroll, and Drag (ABI v5, live behavior Untested):** ABI v5 adds `Hover`
  (`DRACUA_MACOS_EVENT_MOUSE_HOVER`), `Scroll` (`DRACUA_MACOS_EVENT_MOUSE_SCROLL`), and `Drag`
  (`DRACUA_MACOS_EVENT_MOUSE_DRAG`) event builders for both background and foreground calls, with 5 ms pacing
  between multi-event posts. `Scroll` uses CDP-aligned pixel delta signs (`extra_x` positive right,
  `extra_y` positive down) and negates both axes when posting the native macOS scroll-wheel event. Live
  Rung 2 `Hover`, `Scroll`, and `Drag` and all foreground scroll runs remain **Untested**.
- **Keys do not name a window.** They go to the process, and the app hands them to its own key window. For an
  app with several windows, that may not be the window that was asked for. Live Rung 2 `Return`
  (`macos_pid_event`) is verified in Messages (`com.apple.MobileSMS`), while other apps remain Untested.
- **Modifiers** (Command, Shift, Option, and Control) are marked on clicks and on named keys, such as Return,
  Tab, navigation keys, function keys (`F1` through `F12`), and the arrows. Typed text takes none.
- **Letter, digit, and symbol shortcuts**, such as Command-S or unshifted punctuation symbols
  (``, . / ; ' [ ] \ - = ` ``), use the keyboard layout in use. The shim looks up which key gives the
  character while Command is held, so S is right on a French, Russian, or Dvorak layout too. It refuses with
  `unsupported_action` if the layout has no such key (digits on a French layout, for example), or if macOS
  gives two answers about which layout is in use. Command-Q is always refused. Untested: whether an app that
  has its own input source reads the key the same way.
- **Event posting permission probe (`post_event_access`):** `dracua_macos_doctor_probe` checks
  `CGPreflightPostEventAccess` without prompting and surfaces `post_event_access` through `PermissionReport`
  and `dracua doctor`.
- **A person's input** comes from the counters macOS keeps for key and mouse-button presses. Reading them
  raises no prompt. They cover the whole Mac, so dracua credits a press to a window only while that window's
  app is in front. Pointer movement and scrolling do not count.
- **Dracua's own presses are not a person's.** Every event carries dracua's mark, but the counters do not show
  it. So for up to half a second from the first unsettled send, dracua holds back a rise that its own presses
  explain. If they do not all show up, macOS does not count that way of sending: the held presses are given
  back, and nothing is held for that way again. Untested: which way macOS behaves. If a person presses the
  same kind of button or key right after dracua, that press can be reported up to half a second late, or
  missed if there are at least as many as dracua sent. Later sends never make that time longer.
- **One foreground action** (Rung 4) needs a spent one-shot grant. The shim brings the window forward, checks
  that it is in front and that nothing covers the point, and only then sends. It waits at most 2 seconds, stops
  with `user_interference` if a person presses anything, and never brings the old app back. A see-through
  overlay on top counts as covering the point, and the answer is then `focus_not_confirmed`. Untested in every
  app.
- **Foreground-requiring accessibility actions:** `AXShowMenu` (alongside `AXRaise`) now requires foreground
  authorization rather than background Rung 1; both pure policy and the macOS platform layer enforce this
  gate (live foreground runs remain Untested).
- **Moving and resizing** goes through accessibility and does not raise the window. A window that does not allow
  it is refused with `unsupported_action`. The result is judged by the window list, not by the app's answer.
  Untested in every app.
- **Elements keep their id.** `element_id` is a fingerprint of the parent, role, subrole, and identifier (or
  title), plus a number that tells twins apart. An inserted or removed element changes no other id, and a
  new element gets an id that was never used. Right before an action, the shim reads the element again and refuses
  with `stale_element_token` if it is gone or no longer matches.
- **Limits of the id.** Some apps may build new elements for every read. Their ids stay in place while the
  whole read is unchanged. Once anything visible changes, every rebuilt element gets a new id and counts as
  added, so more is reported as changed than a person would see. A reused list row with the same identifier or
  title and a different value keeps its id. All of this is untested in real apps.
- **Settings names:** in the text files of this build, the Accessibility page is called "Device Control and
  Data Access", and the capture page is "Screen & System Audio Recording". Nobody has checked the screen
  itself. "System & App Protection Override" is expected from macOS 27.3 and has not been seen here.

### Tier 2 live macOS 27.2.1 (`26B131`) results

2026-12-31, macOS 27.2.1 (`26B131`), `arm64`, `dracua 0.1.2` (`macos_abi=5`). Built as a Developer ID
signed, Apple-notarized release (zero Gatekeeper warnings, persistent Accessibility and Screen Recording
grants, and zero-friction default `dracua start`). All app checks ran under `background_only: true` with
`0` focus steals across every single run.

- **`dracua mcp` cold boot (5 runs):** `8.5 ms` median (`8.1 ms` min). Exposes `3` tools (`apps`, `browser`,
  and `computer`) with a `16,318`-byte schema (`16,352`-byte full `tools/list` response under the `18 KB`
  ceiling), compared against `~222 KB` / `60+` tools for a screenshot-first baseline driver (`~13×` smaller
  tool-schema context tax; paired baseline cold-boot latency pending a logged run).
- **Window discovery and verification (`apps.windows`, `apps.list`, and `computer.verify`):** `apps.windows`
  `2.8 ms` MCP / `10.2 ms` CLI, `apps.list` `14.8 ms`, and `computer.verify` `60 ms` (`satisfied`), all with
  `0` focus steals.
- **Messages (`com.apple.MobileSMS`, Mac Catalyst):** Live background Rung 1 `ax_set_value` (Search and
  message box), Rung 1 `ax_press` (focus), and **Rung 2 `Return` (`macos_pid_event`)** all `confirmed` with
  `0` focus steals.
- **Microsoft Outlook (`com.microsoft.Outlook`):** Live background `New Mail` spawned a compose window with
  `0` focus steals; Subject `ax_set_value` `confirmed` in `221 ms` (`235.9 ms` CLI total,
  `surface_kind: unknown`, attribute-backed two-read verification); destructive `"Discard"` auto-refused in
  `36 ms`.
- **Calculator (`com.apple.calculator`, `7 × 6 = 42`):** `5/5` `confirmed` (`164–409 ms`/step, live
  `AXStaticText` readback `42`, and `0` focus steals; note untitled helper strip required `--window-id`
  until fixed).
- **TextEdit (`com.apple.TextEdit`):**
  - Cold-to-first-confirmed E2E: `419.8 ms` (`confirmed`, `0` focus steals).
  - 5-Step background edit: `1,053.0 ms` total (`171.6 ms` median/step, `5/5` `confirmed`, and `0` focus
    steals).
  - 100-Call mixed soak (`50 inspect` + `50 act`): `50/50` (`100%`) `confirmed`, `p50 = 108.9 ms`,
    `p95 = 150.9 ms`, `p99 = 189.0 ms`, `0` focus steals, and daemon RSS `35.97 -> 35.84 MB` (zero leak).
  - In-memory `--secret-stdin` redaction: `confirmed` in `458.1 ms` with `0` leaked bytes.
  - Screenshot capture (`TextEdit`, 5 runs, 1280 px max edge): `120.6 ms` median (`116.0 ms` min),
    `23.9 KB` JPEG, and `0` focus steals.
- **Read-only `inspect` on Finder (`com.apple.finder`), Safari (`com.apple.Safari`), and Notes
  (`com.apple.Notes`):** `Safari` `173.2 ms` (`172` elements), `Notes` `native_appkit`, and `Finder` compact
  vs. verbose `9.6×` smaller, all with `0` focus steals; mutating actions on those three remain `Untested`.
- **4-App background ping-pong (`TextEdit`, `Calculator`, `Finder`, and `Outlook`):** `12/12` OK in
  `4.47 s` with `0` focus steals.
- **Isolated Chrome CDP (Rung 3):** Live website (`https://georgesamuelson.github.io/dracua/`)
  `dom_snapshot` `79.5 ms` + `eval_readonly` `19.3 ms`; 10-cycle form churn `10/10` (`100%`) OK at
  `1,056.8 ms` median (`994.8 ms` min), `type` `90–94 ms`, `click 'Apply Note'` `134 ms`, automatic
  destructive refusal on `'Submit Order'` `51.2 ms`, and `0` leaks (`0` leaked temp dirs and `0` leaked
  Chrome processes).
- **Policy and token guardrails (live refusals):** Password manager (`com.apple.Passwords`) hard-denied on
  `start` in `10.8 ms`, disallowed app refused in `14.8 ms`, stale `view_id` refused in `22.3 ms`, Outlook
  destructive `"Discard"` auto-refused in `36 ms`, and Chrome CDP `'Submit Order'` auto-refused in
  `51.2 ms`.
- **`Dracua.app` TCC inheritance and idle footprint (logged `2026-12-30`):** Verified `2026-12-30` at
  `40.2 MB` combined RSS (`32.4 MB` AppKit UI plus `7.8 MB` Blood daemon at `0.0%` CPU), confirming
  child-process TCC attribution under the app bundle's identity.
- **Untested and unimplemented surfaces:** `Mail` (`com.apple.mail`), `System Settings`, Electron, other
  Catalyst apps, mutating actions on `Finder`, `Safari`, and `Notes`, Rung 2 `Hover`, `Scroll`, and `Drag`,
  Rung 4 foreground actions, mid-flight window move (`window_changed` halt), human takeover interruption
  (`user_interference`), and Windows rows remain `Untested`; live Linux runtime rows remain
  `Not implemented` (fail closed).

### Rung 3 browser CDP (Lifecycle, read, and web-form input verified; Electron and screen-point mapping Untested)

2026-12-31, `dracua 0.1.2` (`macos_abi=5`) on macOS 27.2.1 (`26B131`), `arm64`. Live website
(`https://georgesamuelson.github.io/dracua/`) runs verified `dom_snapshot` in `79.5 ms` and `eval_readonly`
in `19.3 ms`. Live 10-cycle isolated Chrome CDP form churn verified `10/10` (`100%`) OK at `1,056.8 ms`
median (`994.8 ms` min), with `type` in `90–94 ms`, non-destructive `click 'Apply Note'` in `134 ms`,
automatic destructive refusal on `'Submit Order'` in `51.2 ms`, and `0` leaks (`0` leaked temp dirs and `0`
leaked Chrome processes). Tier 1 deterministic tests also cover pure CDP JSON-RPC framing, ARIA tree
redaction, loopback-only RFC 6455 WebSocket handshake, isolated job-root launch policy, and marker-verified
profile cleanup.

- **Isolated launches** require loopback-only debugging (`127.0.0.1` or `::1`), all safe flags (`headless`,
  `mute_audio`, `use_mock_keychain`, and `password_store_basic`), and a normalized path strictly inside a
  `dracua-cdp-job-*` directory with a `.dracua-isolated-job` marker and no symlinks escaping the root.
- **Coordinates and input:** element-targeted actions resolve viewport centers via `DOM.getBoxModel` with
  scroll-into-view and `DOM.getContentQuads` fallback (`#85`). Unmapped screen-point coordinates and drags
  are refused with `invalid_coordinates` until screen-to-viewport mapping is implemented and measured.
  Electron web-content actions remain `Untested`.

### macOS 27 behavior to test first

- Accessibility permission can apply app by app on newer 27 releases (`ax_not_authorized_for_target`). A
  helper inside an app can count as a separate app.
- A plain executable may not appear in the Screen Recording list. Use a signed app bundle.
- Direct screen capture can ask for its own consent (`direct_capture_consent_required`); it is separate
  from Screen Recording and Remote Desktop.
- Missing runtime-resolved private background symbols refuse cleanly with `background_unavailable`.
- The system's "time since last input" value can lag by about half a second. Do not use it alone to decide
  whether a person is active.
- Window-local event points outside the window's edge can start a resize. Send only points you mean.
- A virtual display can outlive its owner. Confirm removal against the list of online displays.
- macOS 26 and 27 guests in a virtual machine may not draw app windows.
- **Multi-window `ax_press` diff scope (`#117`):** macOS layer-0 on-screen window listing omits floating
  and modal panels (non-zero window layers) as well as dialogs owned by helper processes (different PID or
  bundle ID), so presses that spawn only those surfaces return `suspected_noop` or `unverifiable`
  (avoiding false `confirmed`, though an agent should inspect before retrying a press that may have opened
  a panel). An existing minimized or other-Space window of the same PID and bundle that reappears on
  screen during post-action readback counts as newly visible.

## Windows (Phase 3)

2026-12-31, `dracua 0.1.2`, Windows ABI v1 (`ffi/windows`). **All live Windows behavior remains
Untested.** The pure-C11 ABI header, portable C11 core (`#49` non-overlapping Per-Monitor V2 transforms,
UIPI RID matrix, secure-desktop and WTS session gate, low-level human-event hook gate, `PostMessageW`
surface allowlist, modifier and UIA action validators, and UIA password redaction), portable C++17 UIA
worker pool (`dracua_windows_worker.hpp`), and Blood `dracua.windows` platform decoders compile and pass
ASan/UBSan and Tier 1 tests on macOS (`arm64`). Full Win32 COM/WGC compilation (`dracua_windows_win32.cpp`)
and live Windows desktop runs require Windows CI and remain Untested.

| App or framework | Rung 1 UI Automation | Rung 2 background event | Rung 3 browser | Rung 4 foreground | Surface kind | Notes | Verified |
|---|---|---|---|---|---|---|---|
| Classic Win32 | Expected: Confirmed | Expected: mixed | N/A | Expected: Confirmed | `uia_win32` | Window messages work only for classic controls (`[-32768, 32767]`) | Untested |
| WPF | Expected: Confirmed | Refused (`background_unavailable`) | N/A | Untested | `uia_wpf` | `PostMessageW` refused by allowlist; UIA `AutoSetFocus = FALSE` | Untested |
| WinUI and packaged apps | Expected: Confirmed | Refused (`background_unavailable`) | N/A | Untested | `uia_xaml` | `PostMessageW` refused by allowlist; 2,000 ms UIA watchdog | Untested |
| Chrome and Edge | Expected: sparse | Refused (`background_unavailable`) | Expected: Confirmed | Expected: Confirmed | `chromium` | Use Rung 3 CDP for web content | Untested |
| Elevated windows | Refused | Refused | N/A | Refused | | `integrity_level_mismatch` (`ERR_WIN_UIPI_BLOCKED`) | Untested |
| Secure desktop or locked session | Refused | Refused | N/A | Refused | | `screen_locked` (`ERR_WIN_SECURE_DESKTOP` / `ERR_SCREEN_LOCKED`) | Untested |
| Minimized or cloaked windows | Untested | Untested | N/A | Untested | | No capture: `capture_unavailable` | Untested |

## Linux (Phase 3)

| App or framework | Desktop | Rung 1 AT-SPI2 | Rung 2 background event | Rung 4 foreground | Surface kind | Notes | Verified |
|---|---|---|---|---|---|---|---|
| GTK 4 | X11 or Wayland | Not implemented | Not implemented | Not implemented | `atspi_gtk4` | Live AT-SPI2 walk and human-event monitor are not implemented yet | Not implemented |
| GTK 3 | X11 | Not implemented | Not implemented | Not implemented | `atspi_gtk3` | Chunked BFS budget helpers are tested in C11; live AT-SPI2 walk is not implemented yet | Not implemented |
| Qt | X11 or Wayland | Not implemented | Not implemented | Not implemented | `atspi_qt` | Live AT-SPI2 walk and human-event monitor are not implemented yet | Not implemented |
| Chromium and Electron | Any | Not implemented | Not implemented | Not implemented | `chromium` | Use Rung 3 | Not implemented |
| GNOME Mutter | Wayland | Not implemented | Refused (`background_unavailable`) | Not implemented (Portal EIS) | `portal` | Portal grant state machine is tested in C11; live EIS input and PipeWire capture are not implemented yet | Not implemented |
| KDE KWin | Wayland | Not implemented | Refused (`background_unavailable`) | Not implemented (Portal EIS) | `portal` | Restore tokens stay redacted; live EIS input and PipeWire capture are not implemented yet | Not implemented |
| wlroots compositors | Wayland | Not implemented | Refused | Refused (`background_unavailable`) | `portal` | ScreenCast only; no RemoteDesktop input | Not implemented |
| Any app | Xvfb (non-`:0`) | Not implemented | Not implemented (requires live human-event monitor) | Not implemented (requires live human-event monitor) | | Host display `:0` is never treated as isolated Xvfb; live input fails closed without a monitor | Not implemented |

### What Linux ABI 1 implements today (Untested on live Linux)

2026-12-31, `dracua 0.1.2`, Linux ABI 1 (`ffi/linux`). **Untested on real Linux:** real Linux CI
compilation and live desktop runs have not happened yet. Live AT-SPI2 tree walks and actions, PipeWire
and X11 window capture, Wayland RemoteDesktop v2 EIS input, and live XInput2 or EIS human-event
monitoring remain **Not implemented** and fail closed. On X11 and Xvfb, `dracua_linux_set_window_frame`
ships with a live human-event monitor gate, 32-bit `_NET_WM_PID` ownership check, C `int` frame bounds
validation, `XMoveResizeWindow`, and 250 ms post-move geometry readback (accounting for 32-bit
`_NET_FRAME_EXTENTS` borders on decorated windows, mock-verified on macOS), so live calls fail closed
with `DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE` (`-46`) until a live human-event monitor ships (and always
refuse Wayland and headless Wayland); real Linux remains **Untested**.

- **Implemented and verified in portable C11 (`dracua_linux_core.c`) and `dracua.linux`:** the pure C11
  header (`dracua_linux_abi.h`), session classifier (including rejecting `:0` and `:0.0` as isolated Xvfb),
  AT-SPI2 password role (`40`, distinct from `ATSPI_ROLE_ICON = 26`) and sensitive-descendant redaction,
  GTK3 chunk, depth, and time budgets, Wayland portal grant state machine, opaque restore-token redaction,
  input route selector, C `int` frame bounds validation, and monotonic 53-bit element ID table. All are
  built and verified on macOS (`arm64`) under AddressSanitizer, UndefinedBehaviorSanitizer
  (`ffi/linux/shim_unit_test.c`), and Tier 1 Blood tests.
- **Mock-verified POSIX runtime (`dracua_linux_posix.c`):** compiled and tested on macOS under
  AddressSanitizer and UndefinedBehaviorSanitizer against in-memory fake `dlopen` and `dlsym` handles for
  `libdbus-1.so.3`, `libX11.so.6`, `libXtst.so.6`, and `libXi.so.6` (`ffi/linux/posix_mock_test.c`, run
  inside `scripts/gate/ffi-linux.sh`). Verified behavior includes non-activating D-Bus `NameHasOwner` probes
  for `org.a11y.Bus` and `org.freedesktop.portal.Desktop` (never `StartServiceByName`), portal version
  propagation in `dracua_linux_doctor_probe` for both present and absent portals with call-counter and
  zero-leak assertions, lazy `dlopen` loading with zero `$ORIGIN` flags (`dl` and `pthread` only), 32-bit
  `_NET_WM_PID` and `_NET_ACTIVE_WINDOW` format, PID, and focus checks (including 8-bit and 16-bit
  non-32-bit property rejection under AddressSanitizer), root-screen coordinate translation via
  `XTranslateCoordinates`, modifier press and reverse-order release tracking with fail-closed cleanup and
  `DRACUA_LINUX_ERR_ACTION_FAILED` reporting on mid-input X11 errors, `dracua_linux_set_window_frame`
  enforcing a live human-event monitor gate, 32-bit `_NET_WM_PID` ownership verification,
  `XMoveResizeWindow`, and 250 ms post-move geometry readback (including 32-bit `_NET_FRAME_EXTENTS`
  decorated-window offsets) on X11 and Xvfb while refusing Wayland and headless Wayland with
  `DRACUA_LINUX_ERR_UNSUPPORTED` (`-14`), and fail-closed refusal of `dracua_linux_human_events`,
  `dracua_linux_bg_event`, `dracua_linux_foreground_event`, and `dracua_linux_set_window_frame` with
  `DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE` (`-46`) when no live human-event monitor is active.
- **Not implemented on live Linux yet (fail closed):** live AT-SPI2 tree walk (`dracua_linux_ax_snapshot_json`)
  and action execution (`dracua_linux_ax_perform`), Wayland ScreenCast / PipeWire MemFd and X11 window
  capture (`dracua_linux_capture_window_jpeg`), Wayland RemoteDesktop v2 EIS input
  (`dracua_linux_foreground_event` on Wayland), and the live XInput2 and EIS human-event monitor
  (`dracua_linux_human_events`). Because no live human-event monitor is active yet, live
  `dracua_linux_bg_event`, `dracua_linux_foreground_event`, and `dracua_linux_set_window_frame` fail closed
  with `DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE` (`-46`) so user-interference detection is never blinded.
- **Untested on real Linux:** native Linux CI compilation of `dracua_linux_posix.c` and all live desktop
  runs on X11, Xvfb, and Wayland compositors (including live `dracua_linux_set_window_frame`,
  `dracua_linux_doctor_probe`, `dracua_linux_list_displays`, `dracua_linux_list_windows_json`, and
  `dracua_linux_frontmost_pid`).

## Pacing

These are upper limits for a wait that ends early once the state is right. They are not sleeps.

| Profile | Focus wait, at most | Extra wait between paired events, at most | Rule |
|---|---|---|---|
| Native AppKit | 50 ms | 0 ms | |
| Java desktop | 50 ms | 0 ms | |
| Chromium or Electron, not web content | 250 ms | 60 ms | Use Rung 3 for web content |
| Tk, games, and pointer readers | | | Refuse Rung 2 |

## Trust and permissions

| System | Control | Capture | Report as | Watch for |
|---|---|---|---|---|
| macOS | Accessibility | Screen Recording, plus direct-capture consent | `all_apps`, `per_app`, or `none` | Permission follows the signed app, not the terminal |
| Windows | No prompt | No prompt | `not_applicable` | Elevated windows and the secure desktop are off-limits |
| Linux, X11 | Accessibility bus | None | `not_applicable` | Any client can see input |
| Linux, Wayland | Portal grant | Portal grant | `portal_grant_required` until approved | Consent can end with the session |

## Never confirm from these alone

| Surface | False signal | Evidence needed instead |
|---|---|---|
| Electron text | The value equals what was sent | DOM read, or a visible change |
| Catalyst text | A placeholder reads as the value | Selection or another element that changed |
| Office cells | The write call succeeds | The cell read again after focus moves |
| Custom-drawn apps | The event call succeeds | A file, a window change, or an image a person or model checked |
| GTK actions | The action call returns true | A fresh tree read |

## Adding a result

Run it at least 5 times. Record the window's state (front, covered, on another Space, or minimized), the
display scale and layout, the permission scope, and the dracua build.

```markdown
| <app and version> | <rung 1> | <rung 2> | <rung 3> | <rung 4> | <surface kind> | <best route> | <what happened, OS build, chip, window state, p50 and p95 ms, evidence> | <YYYY-MM-DD, dracua version> |
```
