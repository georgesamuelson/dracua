# What each app and OS really does

The record of how apps respond to each way of acting. Test once, write it down, and let the driver choose
from facts.

> **Empirical status (updated 2026-12-30 on macOS 27.2.1 / 26B131, `arm64`).**
> Tier 2 background runs have been verified via `Dracua.app`'s bundled `Contents/Helpers/dracua` for
> `dracua mcp` cold boot (5 runs), cold-to-first-confirmed E2E (`start` + `inspect` + `ax_set_value`),
> Calculator Rung 1 `ax_press`, 4-app background ping-pong (12 interleaved ops across `TextEdit`,
> `Calculator`, `Finder`, and `Outlook`), 5-step `TextEdit` edits, a 100-call mixed `TextEdit` soak
> (alongside an earlier 50-step soak), 5-run live background `dracua capture` (JPEG), 5-run Finder
> `Downloads` compact `inspect`, Microsoft Outlook background `New Mail` `ax_press` and Subject
> `ax_set_value`, in-memory `--secret-stdin` redaction, five live policy/token/destructive refusals,
> `Dracua.app` TCC inheritance and idle footprint, end-to-end isolated Chrome CDP web-form fill and
> submit, and 10-cycle isolated Chrome CDP lifecycle churn (plus earlier 5-cycle read-only churn). Every
> other macOS app (`Notes`, `Mail`, `Safari`, `System Settings`, Electron, and Catalyst), Rung 2, Rung 4,
> mid-flight window move, human takeover interruption, and Windows rows remain **`Untested`**, while live
> Linux runtime rows remain **`Not implemented`** (fail closed). "Expected" means research points that
> way; never copy an expected value into code as if it were proven.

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
| Calculator (`com.apple.calculator`) | Confirmed (`ax_press`) | Untested | N/A | Untested | `native_appkit` | 1 | `Multiply`, `6`, and `Equals` confirmed in 75.6–151.5 ms, 0 focus steals, live `AXStaticText` readback verified (prior to `#83`, the first two presses refused with `stale_element_token` on unrelated sibling and truncation churn); also verified inside 4-app background ping-pong (12/12 OK in 2.46 s total, 0 focus steals); macOS 27.2.1 (`26B131`), `arm64` | 2026-12-30, 0.1.0-dev |
| TextEdit (`com.apple.TextEdit`) | Confirmed (`inspect`, `ax_set_value`, `--secret-stdin`, and `capture`) | Untested | N/A | Untested | `native_appkit` | 1 | Cold-to-first-confirmed E2E (`start` + `inspect` + `ax_set_value`): 235.4 ms (`confirmed`, 0 focus steals); 5-step background edit: 940.1 ms total (163.3 ms median/step, 0 focus steals; earlier pre-rebuild 5-step run 679.6 ms total / 126.3 ms median/step); 100-call mixed soak (`50 inspect` + `50 act`): 50/50 (100%) `confirmed`, p50 69.4 ms, p95 128.0 ms, p99 152.7 ms, 0 focus steals, Blood daemon RSS 12.02 MB -> 14.30 MB (+2.28 MB) (earlier 50-step soak: 49/50 [98%] `confirmed`, 1 `unverifiable`, 0 errors, 11.07 s total, 192.9 ms p50, 382.9 ms p95); 5-run `dracua capture` (1280 px max edge): 103.1 ms median (80.0 ms min), 32.9 KB JPEG, 0 focus steals (earlier cold single capture 374.6 ms, 32.5 KB JPEG); in-memory `--secret-stdin` redaction: `confirmed` in 112.2 ms, 0 leaked bytes in JSON output; 4-app ping-pong participant (12/12 OK, 2.46 s total, 0 focus steals); macOS 27.2.1 (`26B131`), `arm64` | 2026-12-30, 0.1.0-dev |
| Finder (`com.apple.finder`) | Read-only `inspect` verified; actions Untested | Untested | N/A | Untested | `native_appkit` | 1 | 5-run `Downloads` compact background `inspect` (no screenshot): 135.9 ms median, 5.5–9.1 KB compact vs. 32.3 KB verbose (`surface_kind: native_appkit`, `echo_risk: false`, 0 focus steals); earlier single verbose/uncompacted Finder `inspect` run: 177.4 ms, 15 elements, 32,250 bytes verbose vs. 5,458 bytes compact; 4-app ping-pong participant (12/12 OK, 2.46 s total, 0 focus steals); all mutating actions stay Untested | 2026-12-30, 0.1.0-dev |
| Microsoft Outlook (`com.microsoft.Outlook`) | Partial (`inspect`, `ax_press`, and `ax_set_value` readback) | Untested | N/A | Untested | `unknown` | 1 | Background `New Mail` `ax_press` spawned compose window `Untitled` with 0 focus steals (prior to `#83`, `New Mail` refused in 129.6 ms before live-tree resolution landed); `ax_set_value` wrote Subject in 245 ms (`changed: true`, honestly reported `unverifiable` on unverified `unknown` bundle); 4-app ping-pong participant (12/12 OK, 2.46 s total, 0 focus steals); `surface_kind` stays `unknown` | 2026-12-30, 0.1.0-dev |
| Notes (`com.apple.Notes`) | Untested | Untested | N/A | Untested | `native_appkit` | 1 | `echo_risk` stays `true` until empirically verified live (`#88`) | Untested |
| Mail (`com.apple.mail`) | Untested | Untested | N/A | Untested | `native_appkit` | 1 | Embeds WebKit web content like Safari; `echo_risk` stays `true` until empirically verified live (`#88`) | Untested |
| System Settings | Expected: Confirmed | Untested | N/A | Untested | `native_appkit` | 1 | Check that set values stick | Untested |
| Safari | Expected: Confirmed for its toolbar | Untested | N/A | Untested | `native_appkit` | 1 | Web content needs its own test; `echo_risk` stays `true` | Untested |
| Chromium browsers | Expected: sparse until asked twice | Expected: unreliable in web content | Verified lifecycle, read, and web-form input (`open`, `dom_snapshot`, `type`, `click`, `eval_readonly`, and `close`) | Expected: Confirmed | `chromium` | 3 | 10-cycle isolated Chrome CDP churn (`open` + `dom_snapshot` + `type` + `submit` + `eval_readonly` + `close` × 10): 10/10 (100%) OK, 1,546.5 ms median (1,215.4 ms min), 2.9 KB DOM payload, 0 leaked temp dirs, 0 leaked Chrome processes; automatic destructive refusal on `"Submit Order"` (54.4 ms, `destructive_confirmation_required`); individual web-form timings: `type` #1 `confirmed` (151.2 ms), `type` #2 `confirmed` (95.5 ms), non-destructive `click 'Apply Note'` `confirmed` (128.6 ms), `eval_readonly` verified submitted DOM output (19.5 ms); earlier 5-cycle read-only churn 867.8 ms median (1,924.7 ms cold cycle 1, 827.7 ms min), 0 leftover profiles/processes; Rung 1, Rung 2, and Rung 4 remain Untested | 2026-12-30, 0.1.0-dev |
| Electron apps | Expected: Echo-risk | Expected: unreliable | Only with a debug port | Expected: Confirmed | `electron` | 3, then 1 | The tree can pause while the window is covered | Untested |
| Catalyst apps | Expected: Echo-risk | Untested | N/A | Untested | `catalyst` | 1 | A placeholder can look like a value | Untested |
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

### What macOS ABI 4 can do

2026-12-30, macOS 27.2.1 (26B131), `arm64`, dracua 0.1.0-dev. These bullets describe the ABI 4 shim unit
checks, which used made-up elements, windows, and counters without sending live events; verified Tier 2
live macOS rows are recorded separately in the macOS table above and the Tier 2 section below.

- **A click names its window.** `window_id` picks the window, so two windows of one app that overlap are no
  longer refused. The window must belong to the process, be on screen on the normal layer, and contain the
  point.
- **Keys do not name a window.** They go to the process, and the app hands them to its own key window. For an
  app with several windows, that may not be the window that was asked for. Test this before any app row
  lists keys as working.
- **Modifiers** (Command, Shift, Option, and Control) are marked on clicks and on named keys, such as Return,
  Tab, and the arrows. Typed text takes none.
- **Letter shortcuts**, such as Command-S, use the keyboard layout in use. The shim looks up which key gives
  the letter while Command is held, so S is right on a French, Russian, or Dvorak layout too. It refuses with
  `unsupported_action` if the layout has no such key (digits on a French layout, for example), or if macOS
  gives two answers about which layout is in use. Command-Q is always refused. Untested: whether an app that
  has its own input source reads the key the same way.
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

2026-12-30, macOS 27.2.1 (`26B131`), `arm64`, via `Dracua.app`'s bundled `Contents/Helpers/dracua`
(dracua `0.1.0-dev`, macOS ABI `v4`). All app checks ran under `background_only: true` with `0` focus
steals.

- **`Dracua.app` TCC inheritance and idle footprint:** Verified at `40.2 MB` combined RSS (`32.4 MB`
  AppKit UI plus `7.8 MB` Blood daemon at `0.0%` CPU), confirming child-process TCC attribution under the
  app bundle's identity.
- **`dracua mcp` cold boot (`initialize` + `tools/list`, 5 runs):** `9.0 ms` median (`5` runs); an
  earlier benchmark that also included `resources/list` recorded a `10.0 ms` median (`8.8 ms` min). It
  exposes `3` tools (`apps`, `browser`, and `computer`) with a `15,571`-byte measured `tools/list`
  schema (`15.6–17.1 KB` full cold-boot response, `~4.3k` tokens; current `tools/list` schema `16,316`
  bytes under the `18 KB` budget), compared against `~222 KB` / `60+` tools for a screenshot-first
  baseline driver (`~13×` smaller tool-schema context tax; paired baseline cold-boot latency pending a
  logged run).
- **Cold-to-first-confirmed E2E (`start` + `inspect` + `ax_set_value`):** `235.4 ms`, `outcome:
  confirmed`, and `0` focus steals.
- **Finder `Downloads` compact `inspect` (5 runs, no screenshot):** `135.9 ms` median (`5.5–9.1 KB`
  compact vs. `32.3 KB` verbose; earlier single verbose/uncompacted Finder `inspect` run: `177.4 ms`,
  `15` elements, `32,250 bytes` verbose vs. `5,458 bytes` compact), `surface_kind: native_appkit`,
  `echo_risk: false`, and `0` focus steals. All actions other than `inspect` stay `Untested`.
- **Screenshot capture (`dracua capture`, 5 runs, 1280 px max edge):** `103.1 ms` median (`80.0 ms` min),
  `32.9 KB` JPEG payload, and `0` focus steals (noting earlier cold single capture `374.6 ms`, `32.5 KB`
  JPEG).
- **4-App background ping-pong (12 interleaved ops across `TextEdit`, `Calculator` `AXPress`, `Finder`,
  and `Outlook`):** `2.46 s` total, `12/12` OK, and `0` focus steals.
- **5-Step background `TextEdit` edit:** `940.1 ms` total (`163.3 ms` median/step) and `0` focus steals
  (noting earlier pre-rebuild 5-step run `679.6 ms` total / `126.3 ms` median/step).
- **100-Call mixed `TextEdit` soak (`50 inspect` + `50 act`):** `50/50` (`100%`) `confirmed`, `p50 =
  69.4 ms`, `p95 = 128.0 ms`, `p99 = 152.7 ms`, `0` focus steals, and Blood daemon RSS `12.02 MB ->
  14.30 MB` (`+2.28 MB`), alongside the earlier 50-step soak (`49/50` `98%` `confirmed`, `1` `unverifiable`,
  `0` errors, `11.07 s` total, `192.9 ms` p50, `382.9 ms` p95).
- **In-memory `--secret-stdin` redaction:** `confirmed` in `112.2 ms` with `0` leaked bytes in JSON
  output.
- **`com.apple.calculator` background Rung 1 `ax_press` (`Multiply`, `6`, and `Equals`):** `75.6–151.5 ms`,
  `outcome: confirmed`, `0` focus steals, and live `AXStaticText` readback verified. Prior to `#83`, the
  first two Calculator presses refused with `stale_element_token` on unrelated sibling and truncation churn.
- **`com.microsoft.Outlook` background `New Mail` `ax_press` and Subject `ax_set_value`:** `New Mail`
  `ax_press` spawned compose window `Untitled` with `0` focus steals (prior to `#83`, `New Mail` refused
  in `129.6 ms` before live-tree resolution landed); `ax_set_value` wrote Subject in `245 ms`
  (`changed: true`, honestly reported `unverifiable` on unverified `unknown` bundle).
- **10-Cycle isolated Chrome CDP churn (`open` + `dom_snapshot` + `type` + `submit` + `eval_readonly` +
  `close` × 10):** `10/10` (`100%`) OK, `1,546.5 ms` median (`1,215.4 ms` min), `2.9 KB` DOM payload, `0`
  leaked temp dirs, and `0` leaked Chrome processes, plus automatic destructive-button refusal on
  `"Submit Order"` in `54.4 ms` (`destructive_confirmation_required`), individual web-form timings
  (`type` #1 `confirmed` in `151.2 ms`, `type` #2 `confirmed` in `95.5 ms`, non-destructive `click 'Apply
  Note'` `confirmed` in `128.6 ms`, and `eval_readonly` in `19.5 ms`), and the earlier 5-cycle read-only
  churn (`867.8 ms` median, `1,924.7 ms` cold cycle 1, `827.7 ms` min).
- **Policy and token guardrails (five verified live refusals, `#88`):** stale `view_id` replay refused in
  `16.2 ms` (`stale_view_id`), disallowed app refused in `11.5 ms` (`app_not_allowlisted`), Rung 4
  coordinate click under `background_only: true` refused in `33.2 ms` (`background_unavailable`),
  `capture` without Screen Recording refused in `17.0 ms` (`screen_recording_missing`), and destructive
  Chrome CDP `click 'Submit Order'` refused automatically in `54.4 ms`
  (`destructive_confirmation_required`).
- **Untested and unimplemented surfaces:** `Notes` (`com.apple.Notes`), `Mail` (`com.apple.mail`),
  `Safari`, `System Settings`, Electron, Catalyst, Rung 2, Rung 4, mid-flight window move (`window_changed`
  halt), human takeover interruption (`user_interference`), and Windows rows remain `Untested`; live Linux
  runtime rows remain `Not implemented` (fail closed).

### Rung 3 browser CDP (Lifecycle, read, and web-form input verified; Electron and screen-point mapping Untested)

2026-12-30, dracua 0.1.0-dev on macOS 27.2.1 (`26B131`), `arm64`. Live 10-cycle isolated Chrome CDP churn
(`open`, `dom_snapshot`, `type`, `submit`, `eval_readonly`, and `close` × 10) verified `10/10` (`100%`) OK
at `1,546.5 ms` median (`1,215.4 ms` min), `2.9 KB` DOM payload, `0` leaked temp dirs, and `0` leaked
Chrome processes. End-to-end web-form fill and submit verified `type` #1 `confirmed` (`151.2 ms`), `type`
#2 `confirmed` (`95.5 ms`), automatic destructive refusal on `click 'Submit Order'` (`54.4 ms`,
`destructive_confirmation_required`), non-destructive `click 'Apply Note'` `confirmed` (`128.6 ms`), and
`eval_readonly` output verification (`19.5 ms`), alongside the earlier 5-cycle read-only churn (`867.8 ms`
median, `1,924.7 ms` cold cycle 1, `827.7 ms` min). Tier 1 deterministic tests also cover pure CDP JSON-RPC
framing, ARIA tree redaction, loopback-only RFC 6455 WebSocket handshake, isolated job-root launch policy,
and marker-verified profile cleanup.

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

2026-12-31, dracua 0.1.0-dev, Windows ABI v1 (`ffi/windows`). **All live Windows behavior remains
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
| GTK 4 | X11 or Wayland | Wire mock-verified; GI bridge Untested | Live Xvfb verified | Mock-verified (Portal EIS); live compositor Untested | `atspi_gtk4` | `at-spi-bus-launcher` and `gir1.2-gtk-4.0` are not installed in this VM | 2026-12-31, 0.1.2 (wire/Xvfb only) |
| GTK 3 | X11 | Wire mock-verified; GI bridge Untested | Live Xvfb verified | Live Xvfb verified | `atspi_gtk3` | Chunked BFS fallback (4 to 8 children per chunk) verified on live `dbus-run-session` wire; GI bridge Untested | 2026-12-31, 0.1.2 (wire/Xvfb only) |
| Qt | X11 or Wayland | Wire mock-verified; live Qt Untested | Untested | Untested | `atspi_qt` | `echo_risk: false` for native AT-SPI2 toolkits; live Qt app Untested | Untested |
| Chromium and Electron | Any | Cache skipped by design | Untested | Untested | `chromium` | Use Rung 3 CDP; `echo_risk: true` for web content | Untested |
| GNOME Mutter | Wayland | Wire mock-verified | Refused (`background_unavailable`) | Mock-verified (Portal EIS) | `portal` | Handshake, `0700`/`0600` restore-token vault, and `EI_EVENT_DEVICE_PAUSED` verified in POSIX mocks; live compositor Untested | Untested (mock-verified) |
| KDE KWin | Wayland | Wire mock-verified | Refused (`background_unavailable`) | Mock-verified (Portal EIS) | `portal` | Restore tokens stay redacted and never cross the C ABI; live compositor Untested | Untested (mock-verified) |
| wlroots compositors | Wayland | Wire mock-verified | Refused | Refused (`ERR_UNSUPPORTED` / `background_unavailable`) | `portal` | ScreenCast-only fallback verified in POSIX mocks when both RemoteDesktop and ScreenCast are requested; live compositor Untested | Untested (mock-verified) |
| Any app | Xvfb (non-`:0`) | Wire mock-verified | Confirmed (smoke harness) | Confirmed (smoke harness) | | Isolated `:101+` Xvfb with `0700` dir, `0600` MIT-MAGIC-COOKIE-1 auth, and SIGTERM zero-orphan reap verified in `scripts/test-linux-xvfb.sh`; host `:0` is never treated as isolated Xvfb | 2026-12-31, 0.1.2 |

### What Linux ABI 2 implements and verifies today

2026-12-31, Ubuntu 24.04 (`x86_64`), dracua `0.1.2`, Linux ABI 2 (`ffi/linux`, `15` ABI symbols). The native
shared library `libdracua_linux.so` compiles under `clang -std=c11 -Wall -Wextra -Werror`, links strictly
`dl` and `pthread` (zero `-lm`, zero `$ORIGIN`, and zero `RPATH`/`RUNPATH`), and passes `G2-FFI-LINUX`
under AddressSanitizer and UndefinedBehaviorSanitizer.

- **Verified in portable C11 (`dracua_linux_core.c`) and `dracua_linux_capture.c`:** pure C11 header
  discipline, session classifier rejecting `:0` as isolated Xvfb, AT-SPI2 password role (`40`, distinct from
  icon `26`), sensitive-descendant redaction without treating `ATSPI_STATE_SENSITIVE` as secret,
  monotonic 4,096-entry element ID table, pure-C11 baseline sRGB JPEG encoder (zero `libm`) and bilinear
  `max_edge` downscaler, and `764` ASan/UBSan shim checks (`0` failed).
- **Verified in POSIX mocks (`ffi/linux/posix_mock_test.c`):** `313` ASan/UBSan checks (`0` failed)
  covering dedicated XInput2 raw input monitoring (excluding XTEST slaves, `XI_HierarchyChanged` refresh,
  and 64-slot `_NET_ACTIVE_WINDOW` attribution), full X11 metadata and bare-Xvfb `XQueryTree` fallback,
  strict UTF-8 `EVENT_TEXT_UNICODE`, Hover/Scroll/Drag events, non-activating `org.a11y.Bus` discovery,
  `Cache.GetItems` (`a(so)` and `ii` layouts) and chunked BFS fallback, live role/parent revalidation
  returning `-13` on drift, `Action.DoAction`, `EditableText.SetTextContents` with `dracua_secure_zero`,
  X11 `XComposite`+`XShm` and bare-Xvfb `XGetImage` capture, PipeWire `MemFd` capture refusing
  `DMA-BUF`-only streams with `-8`, Wayland `xdg-desktop-portal` handshake with `Request.Response`
  subscribed before portal calls, atomic `0700`/`0600` restore-token vault (`O_CREAT|O_EXCL|O_NOFOLLOW`),
  wlroots ScreenCast-only fallback, and `libei.so.1` EIS `EI_EVENT_DEVICE_PAUSED` (`-16`) and
  `EI_EVENT_DISCONNECT` (`-40`) handling.
- **Verified live on Ubuntu 24.04 (`scripts/test-linux-xvfb.sh`):** live Xvfb smoke harness with
  `DRACUA_XVFB=1`, XInput2 monitor, XTest dispatch, frame move and readback, live Xvfb JPEG capture with
  SOF0 dimension check, live `dbus-run-session` AT-SPI2 wire checks (`Cache.GetItems`, BFS fallback,
  password sentinel redaction, `DoAction`, `SetTextContents` readback, and live stale `-13`), and live
  `:101+` Xvfb spawn with `0700` runtime directory, `0600` MIT-MAGIC-COOKIE-1 auth, monotonic readiness,
  `/proc/<pid>/stat` start-ticks check, and zero-orphan SIGTERM reap.
- **Untested in this VM (deferred to host/CI):** `blood --json check`, `blood lint`, `blood test`,
  `G4-CABI`, and live `dracua` binary Xvfb panic-reap (Blood `0.0.26` is not installed in this VM); live GI
  GTK 3/4 AT-SPI2 bridge (`at-spi-bus-launcher` and `gir1.2-gtk-*` are not installed in this VM); and
  live GNOME Mutter, KDE KWin, and wlroots Wayland compositors (`Mock-verified; live compositor Untested`).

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
