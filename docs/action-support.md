# What each app and OS really does

The record of how apps respond to each way of acting. Test once, write it down, and let the driver choose
from facts.

> **Empirical status (updated 2027-01-01 on macOS 27.2.1 / 26B131, `arm64`, `dracua 0.2.0`, `500623b1`, `macos_abi=8`, `Dracua.app` build `5`, Apple Notary ID `81239861-656b-4997-ad1a-dff325bca521`).**
> Tier 2 background runs have been verified on Developer ID signed, Apple-notarized `dracua 0.2.0`
> (`2027-01-01`, `500623b1`, `macos_abi=8`, `background_only: true`, `3.1 s` total, `0` focus steals) for
> the live Chrome ship-gate: editable form typing `confirmed`, rejected input honesty `suspected_noop` in
> `221 ms`, native `<select>` choice `confirmed` in `87 ms`, 520-node deep DOM click `confirmed` in
> `201 ms`, compact `aria_yaml` snapshot `~322 tokens` in `117 ms`, `browser.set_input_files` safe upload
> `confirmed` and `.env` `refused` in `186 ms`, and DNS failure (`nonexistent.invalid`) `refused` (`#354`
> `browser.console`, `browser.network`, `browser.dialog`, and `browser.download` are parked for `v0.2.1`,
> deferred from the default `v0.2.0` ship-gate). These build on historical `2027-01-01` `dracua 0.1.3`
> (`macos_abi=6`, `0` focus steals) Tier 2 runs for read-only Finder AX inspect (`150.6 ms` MCP / `151.6 ms`
> CLI across `270` elements, `3.8×` faster than `v0.1.2` `572.3 ms`), ScreenCaptureKit JPEG capture
> (`75.2 ms` Calculator / `89.4 ms` TextEdit vs. logged `v0.1.2` TextEdit 5-run median `120.6 ms`),
> Calculator default window selection (`window_id=761`, `70.6 ms`) and case-insensitive bundle matching
> (`49.0 ms`), `computer.wait` (`99 ms` confirmed without `view_id` on `AXButton` predicate),
> `browser.set_input_files` (safe PNG `confirmed` in `226 ms`, `.env` path refused in `0.2 ms`, and `0`
> leaked Chrome processes), Rex (`com.superlogical.rex`) Metal/Ghostty background `type` (`252 ms`, honest
> `unverifiable`), and `v0.1.3` `dracua mcp` cold boot (`13.8 ms` median, `16,588` wire bytes, and `8.7 MB`
> daemon RSS), as well as the `2026-12-31` `v0.1.2` (`macos_abi=5`) Tier 2 background runs for
> `apps.windows` and `apps.list` discovery, `computer.verify`, Messages (`com.apple.MobileSMS`, Mac
> Catalyst) Rung 1 `ax_set_value`, Rung 1 `ax_press`, and Rung 2 `Return` (`macos_pid_event`), Microsoft
> Outlook background `New Mail` compose, Subject `ax_set_value` (`confirmed`), and destructive `"Discard"`
> auto-refusal, Calculator (`7 × 6 = 42`), TextEdit cold-to-first-confirmed E2E, 5-step edit, 100-call mixed
> soak, `--secret-stdin` in-memory redaction, and 5-run JPEG `capture` (`120.6 ms` median), read-only
> `inspect` on Finder, Safari, and Notes, 4-app background ping-pong (12 ops across `TextEdit`,
> `Calculator`, `Finder`, and `Outlook`), isolated Chrome CDP (live website and 10-cycle form churn), and
> live policy/token guardrails (plus the `2026-12-30` `Dracua.app` `40.2 MB` idle footprint), all with `0`
> focus steals. Windows and Linux are **Preview for `v0.2.1`**: no live Windows runs exist, and no live
> Linux desktop runs were executed on macOS (Cloud Ubuntu 24.04 `x86_64` verified the C harness in
> `scripts/test-linux-xvfb.sh` — live `:101+` Xvfb smoke and `dbus-run-session` AT-SPI2 wire checks, not
> the `dracua` binary — on `2027-01-01`). Every other macOS app (`Mail`, `System Settings`, Electron, and
> other Catalyst apps), mutating actions on `Finder`, `Safari`, and `Notes`, Rung 2 `Hover`, `Scroll`, and
> `Drag`, live Rung 4 foreground actions (`#355` closed `#340` tokenless one-shot grant redemption in daemon
> and core while `#359` tracks foreground session grant terms), live `apps.focus` / `human_reveal` (`#326`),
> live `apps.launch` (`#345`), live Apple Vision OCR (`#316`), live `Dracua.app` `#327` GUI popover
> interaction, mid-flight window move, human takeover interruption, live Windows 11 desktop runs, live Linux
> GI GTK 3/4 bridge, live host X11 apps, and live GNOME/KDE/wlroots Wayland compositors remain
> **`Untested`**, while production Wayland RemoteDesktop v2 EIS input sending, production Wayland PipeWire
> MemFd capture, daemon-side `--substrate xvfb` display routing, and Windows local daemon IPC transport
> remain **`Not implemented`** (fail closed).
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
| Calculator (`com.apple.calculator`) | Confirmed (`inspect`, `ax_press`, `computer.wait`, and `capture`) | Untested | N/A | Untested | `native_appkit` | 1 | `v0.1.3` (`2027-01-01`, `macos_abi=6`): default window ranking (`#288`) picked `window_id=761` (`37` elements, `70.6 ms`) without `--window-id`, case-insensitive `COM.APPLE.CALCULATOR` (`#256`) matched in `49.0 ms`, `computer.wait` (`#287`) returned `confirmed` in `99 ms` (`103.7 ms` round-trip) without `view_id` on `AXButton` predicate, and cached JPEG `capture` (`#286`) hit `75.2 ms` warm median (`44.0 KB` JPEG; no separate `v0.1.2` Calculator capture baseline was logged); `v0.1.2` (`2026-12-31`): `7 × 6 = 42` `5/5` confirmed in 164–409 ms/step with live `AXStaticText` readback `42`, plus 4-app ping-pong (12/12 OK in 4.47 s); all with `0` focus steals on macOS 27.2.1 (`26B131`), `arm64` | 2027-01-01, 0.1.3 |
| TextEdit (`com.apple.TextEdit`) | Confirmed (`inspect`, `ax_set_value`, `--secret-stdin`, and `capture`) | Untested | N/A | Untested | `native_appkit` | 1 | `v0.1.3` (`2027-01-01`, `macos_abi=6`): cached JPEG `capture` (`#286`) hit `89.4 ms` warm median (`104.4 KB` JPEG, beating logged `v0.1.2` TextEdit 5-run median `120.6 ms`, `0` focus steals); `v0.1.2` (`2026-12-31`, `macos_abi=5`): cold-to-first-confirmed E2E 419.8 ms, 5-step background edit 1,053.0 ms total (171.6 ms median/step, 5/5 `confirmed`), 100-call mixed soak (`50 inspect` + `50 act`) 50/50 (100%) `confirmed` (p50 108.9 ms, p95 150.9 ms, p99 189.0 ms, daemon RSS 35.97 -> 35.84 MB, zero leak), 5-run `dracua capture` (1280 px max edge) 120.6 ms median (116.0 ms min, 23.9 KB JPEG), `--secret-stdin` redaction `confirmed` in 458.1 ms (0 leaked bytes), and 4-app ping-pong participant (12/12 OK in 4.47 s); all with `0` focus steals on macOS 27.2.1 (`26B131`), `arm64` | 2027-01-01, 0.1.3 |
| Finder (`com.apple.finder`) | Read-only `inspect` verified; mutating actions Untested | Untested | N/A | Untested | `native_appkit` | 1 | `v0.1.3` (`2027-01-01`, `macos_abi=6`, `#285`): `150.6 ms` MCP warm median (`148.5 ms` min) / `151.6 ms` CLI median (`147.7 ms` min) across `270` elements (`truncated: false`) — `3.8×` faster than `v0.1.2` (`572.3 ms`), `0` focus steals; `v0.1.2` (`2026-12-31`): compact vs. verbose `inspect` 9.6× smaller (`surface_kind: native_appkit`) and 4-app ping-pong participant (12/12 OK in 4.47 s); all mutating actions stay Untested; macOS 27.2.1 (`26B131`), `arm64` | 2027-01-01, 0.1.3 |
| Microsoft Outlook (`com.microsoft.Outlook`) | Confirmed (`inspect`, `ax_press`, and Subject `ax_set_value`) | Untested | N/A | Untested | `unknown` | 1 | Live background `New Mail` spawned compose window (0 focus steals); Subject `ax_set_value` confirmed in 221 ms (235.9 ms CLI total, `surface_kind: unknown`, attribute-backed two-read verification); destructive `"Discard"` auto-refused in 36 ms; 4-app ping-pong participant (12/12 OK in 4.47 s, 0 focus steals); macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| Messages (`com.apple.MobileSMS`, Mac Catalyst) | Confirmed (`ax_set_value` and `ax_press`) | Confirmed (`Return` via `macos_pid_event`; other Rung 2 actions Untested) | N/A | Untested | `catalyst` | 1, then 2 | Live background Rung 1 `ax_set_value` (Search and message box), Rung 1 `ax_press` (focus), and Rung 2 `Return` (`macos_pid_event`) all confirmed with 0 focus steals; macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| Rex (`com.superlogical.rex`) | Untested | Unverifiable (`type` delivered via `rung2_background_pixel` / `macos_pid_event`) | N/A | Untested | `canvas_gpu` (inferred) | 2 (honest unverifiable) | `v0.1.3` (`2027-01-01`, `macos_abi=6`): background `type` via `rung2_background_pixel` (`macos_pid_event`) delivered in `252 ms` with `activation_detected: false` and `pointer_moved: false`, returning honest `unverifiable` on the Metal/Ghostty GPU canvas (`canvas_gpu` inferred; `#335` did not log a raw `surface_kind` reading); macOS 27.2.1 (`26B131`), `arm64` | 2027-01-01, 0.1.3 |
| Notes (`com.apple.Notes`) | Read-only `inspect` verified; mutating actions Untested | Untested | N/A | Untested | `native_appkit` | 1 | Read-only `inspect` verified (`native_appkit`, 0 focus steals); attribute-backed two-read verification applies (`#238`), and all mutating actions remain Untested; macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| Mail (`com.apple.mail`) | Untested | Untested | N/A | Untested | `native_appkit` | 1 | Embeds WebKit web content like Safari; attribute-backed two-read verification applies (`#238`), and live behavior remains Untested | Untested |
| System Settings | Expected: Confirmed | Untested | N/A | Untested | `native_appkit` | 1 | Check that set values stick | Untested |
| Safari (`com.apple.Safari`) | Read-only `inspect` verified; mutating actions Untested | Untested | N/A | Untested | `native_appkit` | 1 | Read-only `inspect` verified (173.2 ms, 172 elements, 0 focus steals); web content and all mutating actions remain Untested; attribute-backed two-read verification applies (`#238`); macOS 27.2.1 (`26B131`), `arm64`, `macos_abi=5` | 2026-12-31, 0.1.2 |
| Chromium browsers | Expected: sparse until asked twice | Expected: unreliable in web content | Verified lifecycle, compact `aria_yaml` read, web-form input, native `<select>`, 520-node deep DOM click, file upload, and DNS refusal (`open`, `dom_snapshot`, `type`, `select`, `click`, `set_input_files`, `eval_readonly`, and `close`; `#354` console/network/dialog/download parked for `v0.2.1`) | Expected: Confirmed | `chromium` | 3 | `v0.2.0` (`2027-01-01`, `500623b1`, `macos_abi=8`, `3.1 s` ship-gate, `0` focus steals): editable form typing `confirmed`, rejected input honesty `suspected_noop` in `221 ms`, native `<select>` choice `confirmed` in `87 ms`, 520-node deep DOM click `confirmed` in `201 ms`, compact `aria_yaml` snapshot `~322 tokens` in `117 ms`, `browser.set_input_files` safe upload `confirmed` and `.env` `refused` in `186 ms`, and DNS failure (`nonexistent.invalid`) `refused`; `v0.1.3` (`2027-01-01`, `macos_abi=6`, `#289`): `browser.set_input_files` safe PNG `confirmed` in `226 ms` (`dom_diff`, `trustworthy: true`), `.env` path refused in `0.2 ms`, and `0` leaked Chrome processes; `v0.1.2` (`2026-12-31`, `macos_abi=5`): live website (`https://georgesamuelson.github.io/dracua/`) `dom_snapshot` 79.5 ms + `eval_readonly` 19.3 ms, 10-cycle isolated Chrome CDP form churn 10/10 (100%) OK at 1,056.8 ms median (994.8 ms min), `type` 90–94 ms, `click 'Apply Note'` 134 ms, automatic destructive refusal on `'Submit Order'` 51.2 ms, and 0 leaks (0 leaked temp dirs and 0 leaked Chrome processes); Rung 1, Rung 2, and Rung 4 remain Untested; macOS 27.2.1 (`26B131`), `arm64` | 2027-01-01, 0.2.0 |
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

### What macOS ABI 8 can do (`dracua 0.2.0`, `macos_abi=8`)

2027-01-01, macOS 27.2.1 (`26B131`), `arm64`, `dracua 0.2.0` (`500623b1`, `macos_abi=8`, `15` symbols,
`1,105` ASan/UBSan shim checks; release `v0.1.3` shipped `macos_abi=6` with `13` symbols and `1,039`
checks). These bullets describe the ABI 8 shim unit checks, which used made-up elements, windows, and
counters without sending live events; verified Tier 2 live macOS rows are recorded separately in the macOS
table above and the Tier 2 sections below.

- **ABI v7 Apple Vision OCR fallback (`#316`, live behavior Untested):** `dracua_macos_ocr_window` captures
  a background window via ScreenCaptureKit and runs on-device Apple Vision text recognition for
  `canvas_gpu` and sparse-AX windows (with in-memory redaction, `echo_risk: true`, and `ocr` element
  provenance). Live macOS Vision OCR against real desktop windows remains **Untested**.

- **ABI v6 performance and lookup upgrades (`#285`, `#286`):** adds O(1) `dracua_macos_find_window_json`
  wired into `MacWindows.find`, prefers `kAXVisibleChildrenAttribute` with `kAXChildrenAttribute` fallback
  on virtualized containers, skips `AXUIElementCopyActionNames` on passive non-interactive roles while
  preserving interactive roles and empty `AXGroup` collapse candidates (`#262`), short-circuits
  zero-character `read_value` calls, caps collapsed `AXGroup` visits at `node_budget * 4`, adds a bounded
  LRU+TTL `SCContentFilter` cache with live bounds verification and single error-retry invalidation, queries
  `onScreenWindowsOnly:YES` first with `NO` fallback, and starts capture buffers at `128 KiB`.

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
- **Window-level focus (`apps.focus` / `focus_window`, macOS ABI 8), `human_reveal`, and `apps.launch`:**
  macOS ABI 8 adds `dracua_macos_focus_window`, which calls `bring_forward` on the target window, confirms
  both app frontmost status and front normal-layer window identity, and aborts with `user_interference` if a
  person touches input. Live macOS `apps.focus` / `focus_window` and `human_reveal` (`#326`), live
  `apps.launch` (`#345`), live Rung 4 foreground actions (`#355` closed `#340` tokenless one-shot grant
  redemption in daemon and core, while `#359` tracks foreground session grant terms), and live `Dracua.app`
  `#327` GUI popover interaction (1-click **Show** for an active session's browser window, live push
  approval sheets, and zero-copy-paste persistent Chrome profile approvals) remain **Untested**; Windows and
  Linux window-level `focus_window` and app launchers remain **Not implemented** (fail closed with
  `unsupported_action`).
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

#### 2027-01-01 (`dracua 0.2.0`, `macos_abi=8`)

2027-01-01, macOS 27.2.1 (`26B131`), `arm64`, `dracua 0.2.0` (`500623b1`, `macos_abi=8`, `Dracua.app` build
`5`). Built as a Developer ID signed and Apple-notarized release (**Accepted**, Apple Notary ID
`81239861-656b-4997-ad1a-dff325bca521`, `spctl: accepted source=Notarized Developer ID`). The live Chrome
ship-gate completed in `3.1 s` total under `background_only: true` with `0` focus steals:

- **Editable form typing:** `confirmed`.
- **Rejected input honesty:** `suspected_noop` in `221 ms`.
- **Native `<select>` choice:** `confirmed` in `87 ms`.
- **520-node deep DOM click:** `confirmed` in `201 ms`.
- **Compact `aria_yaml` snapshot:** `~322 tokens` in `117 ms`.
- **Safe file upload and `.env` refusal (`browser.set_input_files`):** safe upload `confirmed` and `.env`
  `refused` in `186 ms`.
- **DNS failure (`nonexistent.invalid`):** `refused`.
- **Deferred and `Untested` scope on `v0.2.0`:** `#354` (`browser.console`, `browser.network`,
  `browser.dialog`, and `browser.download`) is parked for `v0.2.1` (deferred from the default `v0.2.0`
  ship-gate). Live `Dracua.app` `#327` GUI popover interaction, live Apple Vision OCR (`#316`), live
  `apps.focus` / `human_reveal` (`#326`), live `apps.launch` (`#345`), and live Rung 4 foreground actions
  remain `Untested`.

#### 2027-01-01 (`dracua 0.1.3`, `macos_abi=6`)

2027-01-01, macOS 27.2.1 (`26B131`), `arm64`, `dracua 0.1.3` (`macos_abi=6`). Built as a Developer ID
signed, Apple-notarized release (zero Gatekeeper warnings, persistent Accessibility and Screen Recording
grants, and zero-friction default `dracua start`). All checks ran under `background_only: true` with `0`
focus steals:

- **Finder AX inspect (read-only, `#285`):** `150.6 ms` MCP warm median (`148.5 ms` min) / `151.6 ms` CLI
  median (`147.7 ms` min) across `270` elements (`truncated: false`) — `3.8×` faster than `v0.1.2`
  (`572.3 ms`).
- **Screen capture (`#286`):** `75.2 ms` warm median (`44.0 KB` JPEG, Calculator; no separate `v0.1.2`
  Calculator capture baseline was logged) / `89.4 ms` warm median (`104.4 KB` JPEG, TextEdit) — beating the
  logged `v0.1.2` (`2026-12-31`) TextEdit 5-run median (`120.6 ms`, `23.9 KB` JPEG).
- **Calculator default window (`#288`) and case-insensitive bundle (`#256`):** picked `window_id=761`
  (`37` elements, `70.6 ms`) without `--window-id`; `COM.APPLE.CALCULATOR` matched in `49.0 ms`.
- **`computer.wait` (`#287`):** `outcome: confirmed` in `99 ms` (`103.7 ms` round-trip) without `view_id`
  on `AXButton` predicate.
- **`browser.set_input_files` (`#289`):** safe PNG `confirmed` in `226 ms` (`dom_diff`,
  `trustworthy: true`); `.env` path refused in `0.2 ms`; `0` leaked Chrome processes.
- **Rex (`com.superlogical.rex`, Metal/Ghostty GPU canvas):** background `type` via
  `rung2_background_pixel` (`macos_pid_event`) delivered in `252 ms` with `activation_detected: false` and
  `pointer_moved: false`, returning honest `unverifiable` (`canvas_gpu` inferred; `#335` did not log a raw
  `surface_kind` reading).
- **`dracua mcp` cold boot and daemon footprint:** `13.8 ms` median (`10.4 ms` min) cold boot, `3` tools /
  `16,588` live wire bytes (`16,553`-byte schema under the `18 KB` ceiling), and `8.7 MB` daemon RSS.

#### 2026-12-31 (`dracua 0.1.2`, `macos_abi=5`) and `2026-12-30` idle footprint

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
- **Untested and unimplemented surfaces:** Windows and Linux are **Preview for `v0.2.1`** — no live Windows
  runs exist, and no live Linux desktop runs were executed on macOS (Cloud Ubuntu 24.04 `x86_64` verified
  the C harness in `scripts/test-linux-xvfb.sh` — live `:101+` Xvfb smoke and `dbus-run-session` AT-SPI2
  wire checks, not the `dracua` binary — on `2027-01-01`). `#354` (`browser.console`, `browser.network`,
  `browser.dialog`, and `browser.download`) is parked for `v0.2.1`. `Mail` (`com.apple.mail`),
  `System Settings`, Electron, other Catalyst apps, mutating actions on `Finder`, `Safari`, and `Notes`,
  Rung 2 `Hover`, `Scroll`, and `Drag`, live Rung 4 foreground actions (`#355` closed `#340` tokenless
  one-shot grant redemption in daemon and core while `#359` tracks foreground session grant terms), live
  `apps.focus` / `human_reveal` (`#326`), live `apps.launch` (`#345`), live Apple Vision OCR (`#316`), live
  `Dracua.app` `#327` GUI popover interaction, mid-flight window move (`window_changed` halt), human
  takeover interruption (`user_interference`), live Windows 11 desktop rows, live Linux GI GTK 3/4 bridge,
  live host X11 apps, and live GNOME/KDE/wlroots Wayland compositors remain `Untested`; production Wayland
  RemoteDesktop v2 EIS input sending, production Wayland PipeWire MemFd capture, per-session
  `--substrate xvfb` daemon display routing, and Windows local daemon IPC transport remain `Not implemented`
  (fail closed).

### Rung 3 browser CDP (Lifecycle, compact `aria_yaml` read, web-form input, native `<select>`, deep DOM click, file upload, and DNS refusal verified; Electron and screen-point mapping Untested)

2027-01-01, `dracua 0.2.0` (`500623b1`, `macos_abi=8`) on macOS 27.2.1 (`26B131`), `arm64`, extending the
historical `2027-01-01` `dracua 0.1.3` (`macos_abi=6`) and `2026-12-31` `dracua 0.1.2` (`macos_abi=5`)
runs. On `v0.2.0` (`2027-01-01`), the live Chrome ship-gate (`3.1 s` total, `background_only: true`, `0`
focus steals) verified editable form typing `confirmed`, rejected input honesty `suspected_noop` in
`221 ms`, native `<select>` choice `confirmed` in `87 ms`, 520-node deep DOM click `confirmed` in `201 ms`,
compact `aria_yaml` snapshot `~322 tokens` in `117 ms`, `browser.set_input_files` safe upload `confirmed`
and `.env` `refused` in `186 ms`, and DNS failure (`nonexistent.invalid`) `refused` (`#354`
`browser.console`, `browser.network`, `browser.dialog`, and `browser.download` are parked for `v0.2.1`). On
`v0.1.3` (`2027-01-01`), `browser.set_input_files` (`#289`) verified safe PNG upload `confirmed` in
`226 ms` (`dom_diff`, `trustworthy: true`), refused `.env` paths in `0.2 ms`, and left `0` leaked Chrome
processes. On `v0.1.2` (`2026-12-31`), live website (`https://georgesamuelson.github.io/dracua/`) runs
verified `dom_snapshot` in `79.5 ms` and `eval_readonly` in `19.3 ms`, and live 10-cycle isolated Chrome
CDP form churn verified `10/10` (`100%`) OK at `1,056.8 ms` median (`994.8 ms` min), with `type` in
`90–94 ms`, non-destructive `click 'Apply Note'` in `134 ms`, automatic destructive refusal on
`'Submit Order'` in `51.2 ms`, and `0` leaks (`0` leaked temp dirs and `0` leaked Chrome processes). Tier 1
deterministic tests also cover pure CDP JSON-RPC framing, ARIA tree redaction, loopback-only RFC 6455
WebSocket handshake, isolated job-root launch policy, and marker-verified profile cleanup.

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

## Windows (Phase 3 — Preview for `v0.2.1`)

2027-01-01, `dracua 0.2.0` (`500623b1`, `737` Blood tests), Windows ABI v1 (`ffi/windows`, `12` symbols,
`419` C11+C++20 shim checks and `123` C++17 UIA worker checks). **All live Windows 11 desktop behavior
remains Untested — Windows is Preview for `v0.2.1`.** The pure-C11 ABI header, portable C11/C++20 core
(`#49` non-overlapping Per-Monitor V2 transforms, UIPI RID matrix, secure-desktop and WTS session gate,
low-level human-event hook gate, `PostMessageW` surface allowlist, modifier and UIA action validators, and
UIA password redaction), portable C++17 UIA worker pool (`dracua_windows_worker.hpp`), cross-OS local
socket and profile path validation (`#192`), and Blood `dracua.windows` platform decoders compile and pass
ASan/UBSan and Tier 1 tests on macOS (`arm64`). Full Win32 COM/WGC compilation (`dracua_windows_win32.cpp`)
and live Windows 11 desktop runs (`scripts/verify/windows-tier2.ps1`) require Windows CI and remain
`Untested`, while live Windows local daemon IPC transport and Windows ACL enforcement remain
`Not implemented` on Blood `0.0.26`.

| App or framework | Rung 1 UI Automation | Rung 2 background event | Rung 3 browser | Rung 4 foreground | Surface kind | Notes | Verified |
|---|---|---|---|---|---|---|---|
| Classic Win32 | Expected: Confirmed | Expected: mixed | N/A | Expected: Confirmed | `uia_win32` | Window messages work only for classic controls (`[-32768, 32767]`) | Untested |
| WPF | Expected: Confirmed | Refused (`background_unavailable`) | N/A | Untested | `uia_wpf` | `PostMessageW` refused by allowlist; UIA `AutoSetFocus = FALSE` | Untested |
| WinUI and packaged apps | Expected: Confirmed | Refused (`background_unavailable`) | N/A | Untested | `uia_xaml` | `PostMessageW` refused by allowlist; 2,000 ms UIA watchdog | Untested |
| Chrome and Edge | Expected: sparse | Refused (`background_unavailable`) | Expected: Confirmed | Expected: Confirmed | `chromium` | Use Rung 3 CDP for web content | Untested |
| Elevated windows | Refused | Refused | N/A | Refused | | `integrity_level_mismatch` (`ERR_WIN_UIPI_BLOCKED`) | Untested |
| Secure desktop or locked session | Refused | Refused | N/A | Refused | | `screen_locked` (`ERR_WIN_SECURE_DESKTOP` / `ERR_SCREEN_LOCKED`) | Untested |
| Minimized or cloaked windows | Untested | Untested | N/A | Untested | | No capture: `capture_unavailable` | Untested |

## Linux (Phase 3 — Preview for `v0.2.1`)

| App or framework | Desktop | Rung 1 AT-SPI2 | Rung 2 background event | Rung 4 foreground | Surface kind | Notes | Verified |
|---|---|---|---|---|---|---|---|
| GTK 4 | X11 or Wayland | Wire mock-verified; GI bridge Untested | Untested (Xvfb) / Refused (host X11 and Wayland) | Untested (X11) / Not implemented (Portal EIS); live compositor Untested | `atspi_gtk4` | Matches `dracua_linux_core.c` (`background_only` allows isolated Xvfb only and refuses host X11 and Wayland with `background_unavailable`); AT-SPI2 wire and Xvfb smoke verified via the C harness (`scripts/test-linux-xvfb.sh`, not the `dracua` binary) on Cloud Ubuntu 24.04 `x86_64` (not on macOS); `at-spi-bus-launcher` and `gir1.2-gtk-4.0` were absent; production Wayland EIS input sending and PipeWire MemFd capture remain Not implemented | Untested (C harness on Ubuntu 24.04, 2027-01-01) |
| GTK 3 | X11 | Wire mock-verified; GI bridge Untested | Untested (Xvfb) / Refused (host X11) | C harness Xvfb smoke (Ubuntu 24.04); host X11 Untested | `atspi_gtk3` | Chunked BFS fallback (4 to 8 children per chunk) and Xvfb smoke verified via the C harness (`scripts/test-linux-xvfb.sh`, not the `dracua` binary) on live `dbus-run-session` wire on Cloud Ubuntu 24.04 `x86_64` (not on macOS); GI GTK 3 bridge and host X11 remain Untested | Untested (C harness on Ubuntu 24.04, 2027-01-01) |
| Qt | X11 or Wayland | Wire mock-verified; live Qt Untested | Untested (Xvfb) / Refused (host X11 and Wayland) | Untested (X11) / Not implemented (Portal EIS) | `atspi_qt` | Matches `dracua_linux_core.c` (`background_only` refuses host X11 and Wayland with `background_unavailable`); `echo_risk: false` for native AT-SPI2 toolkits; live Qt app Untested; production Wayland EIS input sending and PipeWire MemFd capture remain Not implemented | Untested |
| Chromium and Electron | Any | Cache skipped by design | Refused | Untested (X11) / Not implemented (Portal EIS) | `chromium` | Use Rung 3 CDP; `echo_risk: true` for web content; `Cache.GetItems` is skipped for Chromium/Electron in AT-SPI2 | Untested |
| GNOME Mutter | Wayland | Wire mock-verified | Refused (`background_unavailable`) | Not implemented (Portal EIS); live compositor Untested | `portal` | Only `dracua_linux_portal_open` D-Bus handshake, atomic `0700`/`0600` restore-token vault, and mock EIS event-state tests exist; production `libei` EIS input sending and PipeWire MemFd capture remain Not implemented (fail closed); live compositor Untested | Not implemented (EIS/capture); Untested (portal) |
| KDE KWin | Wayland | Wire mock-verified | Refused (`background_unavailable`) | Not implemented (Portal EIS); live compositor Untested | `portal` | Restore tokens stay redacted and never cross the C ABI; production `libei` EIS input sending and PipeWire MemFd capture remain Not implemented (fail closed); live compositor Untested | Not implemented (EIS/capture); Untested (portal) |
| wlroots compositors | Wayland | Wire mock-verified | Refused | Refused (`ERR_UNSUPPORTED` / `background_unavailable`) | `portal` | ScreenCast-only fallback verified in POSIX mocks when both RemoteDesktop and ScreenCast are requested; live compositor Untested; production Wayland PipeWire MemFd capture remains Not implemented | Untested (portal); Not implemented (capture) |
| Any app | Xvfb (non-`:0`) | Wire mock-verified | C harness only (Ubuntu 24.04); daemon `--substrate xvfb` Not implemented | C harness only (Ubuntu 24.04); daemon `--substrate xvfb` Not implemented | | Isolated `:101+` Xvfb with `0700` dir, `0600` MIT-MAGIC-COOKIE-1 auth, dual-Xvfb `:101`/`:102` per-session `DISPLAY`/`XAUTHORITY` routing via `dracua_linux_set_display_context` (ABI 3), and SIGTERM zero-orphan reap verified in the C harness (`scripts/test-linux-xvfb.sh`, not the `dracua` binary) on Cloud Ubuntu 24.04 `x86_64` (Untested on macOS); `--substrate xvfb` daemon sessions remain fail-closed (`SubstrateUnavailable`) until daemon-side `xvfb_display_routed` wiring lands; host `:0` is never treated as isolated Xvfb | 2027-01-01, Ubuntu 24.04 x86_64 (C harness) |

### What Linux ABI 3 implements and verifies today (Preview for `v0.2.1`)

2027-01-01, `dracua 0.2.0` (`500623b1`, `737` Blood tests), Linux ABI 3 (`ffi/linux`, `16` ABI symbols,
`4,905` macOS C11 shim checks, `5,309` POSIX mock checks under ASan and UBSan, and `5,309` TSan POSIX mock
checks, plus Cloud Ubuntu 24.04 `x86_64` C harness smoke verification on `2027-01-01`). **Linux is Preview
for `v0.2.1` — no live Linux desktop runs were executed on macOS.** On Ubuntu 24.04 (`x86_64`), the native
shared library `libdracua_linux.so` compiles under `clang -std=c11 -Wall -Wextra -Werror`, links strictly
`dl` and `pthread` (zero `-lm`, zero `$ORIGIN`, and zero `RPATH`/`RUNPATH`), and passes `G2-FFI-LINUX`
under AddressSanitizer and UndefinedBehaviorSanitizer. Production Wayland RemoteDesktop v2 EIS input
sending, production Wayland PipeWire MemFd capture, and daemon-side `--substrate xvfb` display routing
(`packages/daemon/sessions.blood` `xvfb_display_routed` wiring) remain **`Not implemented`** and fail
closed.

- **Implemented and verified in portable C11 (`dracua_linux_core.c`) and `dracua.linux` (`4,905` macOS C11 checks):**
  the pure C11 header (`dracua_linux_abi.h`), session classifier (including rejecting `:0` and `:0.0` as
  isolated Xvfb), per-session `DISPLAY` and `XAUTHORITY` validator (`dracua_linux_validate_display_context`,
  rejecting host `:0`/`:0.0` as Xvfb and relative or `..` `XAUTHORITY` paths), AT-SPI2 password role (`40`,
  distinct from `ATSPI_ROLE_ICON = 26`) and sensitive-descendant value and title redaction without treating
  `ATSPI_STATE_SENSITIVE` as secret, GTK3 chunk, depth, and time budgets, Wayland portal grant state
  machine, opaque restore-token redaction, input route selector, C `int` frame bounds validation, pure-C11
  baseline sRGB JPEG encoder (zero `libm`) and bilinear `max_edge` downscaler, and monotonic 4,096-entry LRU
  53-bit element ID table.
- **Mock-verified POSIX, AT-SPI2, XInput2, X11/Xvfb capture, and Wayland portal handshake runtime (`5,309`
  POSIX mock checks under ASan/UBSan and `5,309` under TSan):** compiled and tested under AddressSanitizer, UndefinedBehaviorSanitizer, and ThreadSanitizer against
  in-memory fake `dlopen` and `dlsym` handles (`ffi/linux/posix_mock_test.c`, run inside
  `scripts/gate/ffi-linux.sh`; links only `dl` and `pthread` with zero `$ORIGIN`):
  - **D-Bus and AT-SPI2 (`dracua_linux_atspi.c`, `#194`, `#309`):** non-activating `org.a11y.Bus` and
    `org.freedesktop.portal.Desktop` `NameHasOwner` probes, official GNOME `atspi-constants.h` roles and
    states, `Cache.GetItems` (`a(so)` and `ii`, skipped for Chromium/Electron), chunked BFS fallback, honest
    truncation and pending counts, strict password/attribute/descendant fail-closed value and title redaction
    (plus fail-closed `DRACUA_LINUX_ERR_UNSUPPORTED` refusal of `set_value` on password, sensitive, and
    sensitive-descendant nodes with zero `SetTextContents` calls), and a 4,096-entry LRU monotonic ID table
    synchronized with live role and parent revalidation returning `-13` on drift before `DoAction` /
    `EditableText.SetTextContents` (with `dracua_secure_zero`).
  - **XInput2 monitor, per-session display routing, and X11/Xvfb input (`dracua_linux_posix.c`, `#193`, `#324`):**
    `dracua_linux_set_display_context` and thread-safe `dracua_x11_open_display()` routing every X11/Xvfb
    call and the XInput2 monitor through per-session `DISPLAY` with atomic `XAUTHORITY` scoping and stopping
    any active monitor on display switch, dedicated XInput2 raw input monitor thread excluding XTEST slave
    events with `XI_HierarchyChanged` refresh and 64-slot `_NET_ACTIVE_WINDOW` attribution, X11 window
    metadata (`_NET_WM_NAME`/`WM_NAME`, `_GTK_APPLICATION_ID`/`WM_CLASS`, RandR `display_id`, and bare-Xvfb
    `XQueryTree` fallback), UTF-8-hardened `EVENT_TEXT_UNICODE` keysym dispatch, additive Hover/Scroll/Drag
    event kinds, 32-bit `_NET_WM_PID` and `_NET_ACTIVE_WINDOW` checks, `XTranslateCoordinates`, fail-closed
    modifier release, and `dracua_linux_set_window_frame` with `XMoveResizeWindow` and 250 ms
    `_NET_FRAME_EXTENTS` geometry readback on X11/Xvfb (refusing Wayland with `DRACUA_LINUX_ERR_UNSUPPORTED`).
  - **X11/Xvfb capture (`dracua_linux_capture.c`, `#194`):** pure-C11 baseline sRGB JPEG encoder (zero
    `libm`) and bilinear `max_edge` downscaler with X11/Xvfb `XComposite` + `XShm` and `XGetImage` fallback
    (mock-verified on macOS and verified in the Cloud Ubuntu 24.04 Xvfb C harness).
  - **Wayland portal handshake and mock EIS state (`dracua_linux_portal.c`, `#195`, `#323`):** operator-only
    `dracua_linux_portal_open` (`dracua setup --grant-portal`) subscribing to `Request.Response` before
    portal calls, passing `session_handle_token`, `Start` `parent_window`, and
    `ConnectToEIS(session_handle, a{sv})` while keeping the portal D-Bus connection alive until close or
    disconnect, full active handle, state flag, EIS, and restore-metadata reset on every explicit denial path
    (`CreateSession`, `SelectDevices`, `SelectSources`, and `Start`) while preserving saved restore tokens on
    `Start` timeouts without recording `PORTAL_DENIED`, atomic `0700`/`0600` restore-token vault
    (`O_CREAT|O_EXCL|O_NOFOLLOW`, raw bytes never crossing FFI), wlroots ScreenCast-only fallback, and
    mock-only EIS event-state tests matching upstream `libei.h` (`DRACUA_EI_EVENT_DEVICE_PAUSED = 7` -> `-16`
    `user_interference`, `DRACUA_EI_EVENT_DEVICE_RESUMED = 8`, and `DRACUA_EI_EVENT_DISCONNECT = 2` -> `-40`
    `portal_grant_required`); production `libei` EIS input sending is `Not implemented` (production
    `dlopen("libei.so.1")` checks library presence only and fails closed).
- **Verified in Cloud Ubuntu 24.04 `x86_64` C harness (`scripts/test-linux-xvfb.sh`, not the `dracua` binary,
  `2027-01-01`):** explicit Linux host guard, live Xvfb C smoke harness with `DRACUA_XVFB=1`, XInput2
  monitor, XTest dispatch, frame move and readback, live Xvfb JPEG capture with SOF0 dimension check, live
  `dbus-run-session` AT-SPI2 wire checks (`Cache.GetItems`, BFS fallback, password value and title redaction,
  fail-closed password `set_value` refusal, `DoAction`, `SetTextContents` readback, and live stale `-13`),
  and live dual-Xvfb (`:101` + `:102`) per-session `DISPLAY`/`XAUTHORITY` routing with unset process
  `DISPLAY`/`XAUTHORITY`, `0700` runtime directories, `0600` MIT-MAGIC-COOKIE-1 auth, monotonic readiness,
  `/proc/<pid>/stat` start-ticks plus lock-PID checks, and zero-orphan SIGTERM reap.
- **Not implemented in production yet (fails closed):** production Wayland RemoteDesktop v2 EIS input sending
  (`dracua_linux_portal.c`: `dlopen("libei.so.1")` checks library presence only and fails closed; EIS hooks
  are mock-only), production Wayland ScreenCast / PipeWire MemFd capture (`dracua_linux_capture.c`: only
  portal grant enforcement, DMA-BUF-only refusal, and mock MemFd decoder/encoder tests exist today;
  production Wayland capture fails closed with `DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE`), and daemon-side
  `--substrate xvfb` session display routing (`packages/daemon/sessions.blood` `xvfb_display_routed` flip
  remains unwired, so production `--substrate xvfb` daemon sessions still fail closed with
  `SubstrateUnavailable`).
- **Untested:** live GI GTK 3/4 AT-SPI2 bridge (`at-spi-bus-launcher` and `gir1.2-gtk-*` were not installed
  in the Ubuntu 24.04 VM), live GNOME Mutter, KDE KWin, and wlroots Wayland compositors, live host X11
  desktop apps, and live `dracua` binary Xvfb panic-reap on Linux (`blood 0.0.26` was not installed in the
  Ubuntu 24.04 VM; full Blood checks, `G4-CABI`, and `17/17` gate rows are verified on macOS `arm64`).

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
