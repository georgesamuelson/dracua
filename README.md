![dracua — Desktop control for AI agents, written in Blood](site/assets/dracua-hero.svg)

# dracua

**Model-agnostic, background-first desktop control for AI agents, written in [Blood](https://blood-lang.org).**

Dracua lets an agent, a script, or a person drive everyday desktop apps (Messages, Microsoft Outlook,
Calculator, TextEdit, and read-only Finder) and isolated browser tabs (including safe file uploads) behind
your active window, while you keep your mouse and keyboard. It works with any model because there is no
model inside it.

**[Launch the live interactive 3D showcase ->](https://georgesamuelson.github.io/dracua/)** · **[Download v0.2.0 (Apple-notarized macOS) ->](https://github.com/georgesamuelson/dracua/releases/tag/v0.2.0)** · **[Report an issue / Request an app ->](https://github.com/georgesamuelson/dracua/issues/new)**

> **Honest status (Tier 1 verified on `v0.2.0` / `main` @ `500623b1`; live macOS 27.2.1 Tier 2 Chrome ship-gate logged `2027-01-01` on `v0.2.0`, alongside `2027-01-01` `v0.1.3` and `2026-12-31` `v0.1.2` baselines).**
> Release `v0.2.0` (`main` @ `500623b1`, `Dracua.app` build `5`, `dracua 0.2.0`, `737` Blood tests at release;
> Developer ID signed and Apple-notarized — **Accepted**, Apple Notary ID
> `81239861-656b-4997-ad1a-dff325bca521`, `spctl: accepted source=Notarized Developer ID` — for Apple
> Silicon macOS 15+, zero Gatekeeper warnings, persistent Accessibility and Screen Recording grants,
> zero-friction default `dracua start`, built-in menu-bar Panic stop, **Start session…**, and 1-click
> browser approvals;
> [`Dracua-v0.2.0-macos-arm64.zip`](https://github.com/georgesamuelson/dracua/releases/download/v0.2.0/Dracua-v0.2.0-macos-arm64.zip),
> [`dracua-v0.2.0-macos-arm64.tar.gz`](https://github.com/georgesamuelson/dracua/releases/download/v0.2.0/dracua-v0.2.0-macos-arm64.tar.gz),
> and [`SHA256SUMS.txt`](https://github.com/georgesamuelson/dracua/releases/download/v0.2.0/SHA256SUMS.txt)
> on the [v0.2.0 release page](https://github.com/georgesamuelson/dracua/releases/tag/v0.2.0)) · Blood
> `0.0.26` · MIT License · Protocol `1` (`contract/schema.json` `0.2.0`) · macOS ABI `v8` (`15` symbols,
> `1,105` ASan/UBSan shim checks) · Windows ABI `v1` (Preview for `v0.2.1`) · Linux ABI `v3` (Preview for
> `v0.2.1`) · C embedding ABI `v1` (`7` symbols) · **`737` Tier 1 Blood tests** · **`62` Swift tests** ·
> **`17` blocking gate rows (`FAILS: 0`)**.
>
> All deterministic Tier 1 tests, sanitizer checks, schema checks, C11 smoke tests, and `Dracua.app` bundle
> checks pass locally on macOS. On `2027-01-01`, the live macOS `v0.2.0` (`500623b1`, `macos_abi=8`,
> `background_only: true`) Chrome ship-gate completed in `3.1 s` total with `0` focus steals: editable form
> typing `confirmed`, rejected input honesty `suspected_noop` in `221 ms`, native `<select>` choice
> `confirmed` in `87 ms`, 520-node deep DOM click `confirmed` in `201 ms`, compact `aria_yaml` snapshot
> `~322 tokens` in `117 ms`, `browser.set_input_files` safe upload `confirmed` and `.env` `refused` in
> `186 ms`, and DNS failure (`nonexistent.invalid`) `refused` (`#354` `browser.console`, `browser.network`,
> `browser.dialog`, and `browser.download` are parked for `v0.2.1`, deferred from the default `v0.2.0`
> ship-gate). Historical `2027-01-01` `v0.1.3` (`macos_abi=6`) Tier 2 background runs (`0` focus steals)
> verified read-only Finder AX (`150.6 ms` MCP / `151.6 ms` CLI across `270` elements, `3.8×` faster than
> `v0.1.2` `572.3 ms`), ScreenCaptureKit JPEG capture (`75.2 ms` Calculator / `89.4 ms` TextEdit vs. logged
> `v0.1.2` TextEdit 5-run median `120.6 ms`), Calculator default window selection (`window_id=761`,
> `70.6 ms`) and case-insensitive bundle matching (`49.0 ms`), `computer.wait` (`99 ms` confirmed without
> `view_id` on `AXButton` predicate), `browser.set_input_files` (`226 ms` / `.env` `0.2 ms`), Rex
> (`com.superlogical.rex`) Metal/Ghostty background `type` (`252 ms`, honest `unverifiable`), and `v0.1.3`
> MCP cold boot (`13.8 ms` median, `16,588` wire bytes, and `8.7 MB` daemon RSS). These sit alongside the
> `2026-12-31` `v0.1.2` runs (Messages Rung 1 and Rung 2 `Return`, Microsoft Outlook `New Mail`, Subject
> `ax_set_value`, and `"Discard"` refusal, Calculator `7 × 6 = 42`, TextEdit E2E, 5-step edit, 100-call
> soak, and `--secret-stdin`, Safari and Notes read-only `inspect`, 4-app ping-pong, and isolated Chrome
> CDP) and the `2026-12-30` `40.2 MB` idle footprint in [docs/action-support.md](docs/action-support.md).
> Windows and Linux are **Preview for `v0.2.1`**: no live Windows or live Linux desktop runs exist on
> `v0.2.0`. Production Wayland PipeWire MemFd capture, Wayland RemoteDesktop v2 EIS input, daemon-side
> `--substrate xvfb` routing, and Windows local daemon IPC transport remain **`Not implemented`** (fail
> closed), and live Windows, live Linux, `Mail`, `System Settings`, Electron, mutating actions on `Finder`,
> `Safari`, and `Notes`, Rung 2 `Hover`, `Scroll`, and `Drag`, live Rung 4 foreground actions (`#355` closed
> `#340` tokenless one-shot grant redemption in daemon and core while `#359` tracks foreground session grant
> terms), live `apps.focus` / `human_reveal` (`#326`), live `apps.launch` (`#345`), live Apple Vision OCR
> (`#316`), live `Dracua.app` `#327` GUI popover interaction, mid-flight window move, and human takeover
> interruption remain **`Untested`**.

## Why dracua

- **The 4-rung action ladder:** (1) background accessibility action, (2) background event to one process,
  (3) isolated browser DevTools channel (CDP), and (4) one foreground action as a last resort. Dracua tries
  rungs in the order a surface supports and skips rungs known not to work there.
- **Hard `background_only` wall + Option 3 `guest_hid`:** `background_only` defaults to `true`, the daemon
  enforces it, and no request field loosens it. Host Rung 4 requires an explicit opted-in session plus a
  human-approved one-shot grant that expires after a single action (`#355` closed `#340` tokenless one-shot
  grant redemption in daemon and core, while `#359` tracks foreground session grant terms and live Rung 4
  remains `Untested`). Under George's Option 3 ruling, creation-time `guest_hid: true` is allowed only on
  an isolated `headless_vm` lease, still tries Rungs 1 through 3 first, enforces destructive confirmations,
  and pauses immediately on `user_interference`.
- **Honest, falsifiable outcomes:** an action returns `confirmed` (exit `0`) only after a fresh,
  trustworthy read proves the change. Otherwise dracua reports `refused` (exit `2`), `partial` (exit `3`),
  `unverifiable` (exit `4`), or `suspected_noop` (exit `5`), each paired with a structured `escalation`
  hint. A value that an app merely echoes back proves nothing.
- **Deny by default and single-use tokens:** every session carries a label, a caller token, and an explicit
  app allowlist. Each `view_id` or `capture_id` feeds one call, and every batch or script step re-checks
  window identity, bounds, and policy before dispatch.
- **The user always wins:** human input aborts in-flight work and returns `user_interference` without ever
  switching the user's active app back.
- **In-memory secret redaction and trajectories:** secrets passed via `--secret-stdin` or sensitive fields
  are redacted in memory before any log, error, or opt-in JSONL trajectory reaches disk, with offline
  deterministic replay for regression checks.
- **Compact MCP surface and pure C11 ABI:** three stdio MCP tools (`apps`, `browser` including compact
  `aria_yaml` snapshots and `set_input_files`, and `computer`) sit at `13,065` schema bytes in `v0.2.0`
  (`13,065 / 18,000` bytes `tools/list`, `13.1 KB`, well under the `18 KB` ceiling), alongside a
  zero-allocation caller-buffer pure C11 embedding ABI (`include/dracua_abi.h`, ABI `v1`, and `7`
  staticlib/cdylib symbols).

## How to use Dracua

### 1. Install

- **macOS menu-bar app + bundled CLI (Homebrew cask):**
  ```bash
  brew install --cask georgesamuelson/tap/dracua
  ```
- **macOS CLI only (Homebrew formula):**
  ```bash
  brew install georgesamuelson/tap/dracua
  ```
- **Direct Apple-notarized `v0.2.0` downloads** (Apple Silicon macOS 15+, `Dracua.app` build `5`, Apple
  Notary ID `81239861-656b-4997-ad1a-dff325bca521`, `spctl: accepted source=Notarized Developer ID`, zero
  Gatekeeper warnings):
  - [`Dracua-v0.2.0-macos-arm64.zip`](https://github.com/georgesamuelson/dracua/releases/download/v0.2.0/Dracua-v0.2.0-macos-arm64.zip) (`Dracua.app` menu-bar host + bundled CLI) — SHA256 `e782224c68557a37eb0844707925fc953531c83ea02e4ee44e0ef0a81878426e`
  - [`dracua-v0.2.0-macos-arm64.tar.gz`](https://github.com/georgesamuelson/dracua/releases/download/v0.2.0/dracua-v0.2.0-macos-arm64.tar.gz) (standalone CLI) — SHA256 `16419a82f54a3c5aa16b50aed81db91e412e44dedd1233a211a94d52c5eb08d2`
  - [`SHA256SUMS.txt`](https://github.com/georgesamuelson/dracua/releases/download/v0.2.0/SHA256SUMS.txt) on the [v0.2.0 GitHub Release](https://github.com/georgesamuelson/dracua/releases/tag/v0.2.0)

Windows and Linux are **Preview for `v0.2.1`**.

### 2. Background by default vs. on-demand Foreground

- **Background by default (`background_only: true`):** Every session starts locked to the background. The
  daemon enforces that wall and never raises a window, moves your pointer, or steals focus behind your back.
  Human input always wins (`user_interference`), and **Panic stop** (`dracua stop --panic` or the menu bar)
  halts everything at once.
- **On-demand Foreground (Rung 4) and `Dracua.app` live controls:** Sessions stay in the background by
  default, and there is no silent foreground retry. `#355` closed `#340` tokenless one-shot grant redemption
  in daemon and core, while `#359` tracks foreground session grant terms and live Rung 4 foreground actions
  remain `Untested`. In `v0.2.0`, `Dracua.app` adds 1-click **Show** (raises an active session's browser
  window in the foreground, not generic desktop windows yet) and live push approval sheets (`#327`).
  Signed-in Chrome profile push approvals work zero-copy-paste in `v0.2.0`, while live `Dracua.app` `#327`
  GUI popover interaction remains `Untested`.

### 3. Blank throwaway Chrome vs. Signed-In persistent Chrome

- **Blank throwaway Chrome (`isolated_new`, default):** `browser.open` launches an isolated Chrome profile
  with zero access to your personal cookies, tabs, or passwords and deletes the temporary profile on close.
- **Signed-In persistent Chrome (`persistent`, opt-in, zero-copy-paste in `v0.2.0`):** Approve a named
  Dracua-managed profile once in `Dracua.app` (via **Approve Chrome profile…** or the live push approval
  sheet in `v0.2.0`, issuing a 30-minute grant) or via `dracua approve-profile`, and the agent reopens that
  profile without pasting a grant ID (`#307`, `#326`, and `#327`). For first-time login, let the agent
  trigger `browser.handoff` so you sign in yourself and click confirm in `Dracua.app` (or run
  `dracua confirm-handoff`). Your personal Chrome profile stays untouched; live `Dracua.app` `#327` GUI
  popover interaction remains `Untested`.

### 4. Three-step quickstart

```bash
dracua doctor                                                      # 1. Check permissions & displays (no prompts)
dracua setup                                                       # 2. See host steps & print MCP client config
dracua start --label demo --allow com.apple.finder,com.apple.TextEdit  # 3. Start a zero-friction labeled session
```

With `Dracua.app` installed, you can also click **Start session…** in the menu bar or call
`/Applications/Dracua.app/Contents/Helpers/dracua`. Hit a quirk or need another app tested?
[Report an issue / Request an app](https://github.com/georgesamuelson/dracua/issues/new).

## Build from source and verify

Building from source requires macOS, Xcode's command line tools, Node.js (zero npm packages), and Blood
`0.0.26`.

```bash
blood build dracua.cli.main -o ./dracua
./dracua version
./dracua doctor --json
./dracua setup --json
./scripts/check.sh
```

`./scripts/check.sh` is the single blocking gate across all `17` rows and exits `0` only at `FAILS: 0`.
Run `bash scripts/gate/selftest.sh` after any gate change, and run `bash scripts/gate/doc-hygiene.sh`
standalone after `./scripts/check.sh` populates `test-output/blood-tally.log` to verify doc-vs-gate counts
and release-link strings.

## Shipped commands

Pass caller tokens through `DRACUA_TOKEN` rather than command-line flags so credentials never appear in
local process lists.

| Command | Purpose | Status |
|---|---|---|
| `dracua daemon` | Run the concurrent `std.sys.Poll` local Unix-socket daemon (mode `0600`, `flock` lockfile) | Tier 1 verified |
| `dracua daemon stop` | Shut down a running local daemon cleanly | Tier 1 verified |
| `dracua mcp` | Run the stdio JSON-RPC 2.0 MCP server (`apps`, `browser`, and `computer`) | Tier 1 verified |
| `dracua start` | Open a labeled session in the daemon and print its caller token once | Tier 1 verified |
| `dracua stop` | End one session, or `--panic` to stop every session, token, lease, and browser | Tier 1 verified |
| `dracua doctor` | Report permissions, signing, displays, and capabilities without raising prompts | Tier 1 verified |
| `dracua setup` | List remaining host steps and print MCP client config (`--json` on one line) | Tier 1 verified |
| `dracua ps` | List live sessions from the daemon | Tier 1 verified |
| `dracua apps` | List running apps allowlisted for a session | Tier 1 verified |
| `dracua windows` | List allowlisted on-screen windows with redacted titles (`--app`, `--pid`, and `--window-id`) | Tier 1 verified |
| `dracua inspect` | Read one window as a bounded, redacted element tree | Tier 1 verified |
| `dracua act` | Run one step (`--secret-stdin` supported) and return an honest outcome | Tier 1 verified |
| `dracua capture` | Capture one window-only JPEG with measured pixel-to-logical ratios | Tier 1 verified |
| `dracua version` | Print version, protocol, and native ABI (`--version`) | Tier 1 verified |
| `dracua help` | Print usage and exit codes (`--help`) | Tier 1 verified |

Exit codes match the contract: `0` ok or `confirmed`, `1` command error, `2` `refused`, `3` `partial`,
`4` `unverifiable`, and `5` `suspected_noop`.

## Phase 3 workspace map (8 Blood packages)

| Folder | Package | Capability Boundary & Role |
|---|---|---|
| `packages/core` | `dracua.core` | Pure policy wall (`caps: []`, zero FFI, zero host services): 4-rung ladder, linear `ViewToken` and `CaptureToken` handles, `VerifyPredicate`, state-predicate waits, bounded `run_script`, in-memory redaction, trajectory recorder/replay, and `Substrates` rules |
| `packages/daemon` | `dracua.daemon` | Concurrent `std.sys.Poll` Unix-socket (`0600`) daemon, inode-verified `flock` lockfile, session store, live cursor lease, `SubstrateManager` WAL lease journal, isolated Chrome CDP launcher, and opt-in redacted trajectory store |
| `packages/mcp` | `dracua.mcp` | Stdio JSON-RPC 2.0 MCP server exposing `apps`, `browser` (including compact `aria_yaml` snapshots and `set_input_files`), and `computer` flattened from `contract/schema.json` (`13,065` schema bytes in `v0.2.0`, `13,065 / 18,000` bytes `tools/list`, `13.1 KB`, well under the `18 KB` ceiling) |
| `packages/cli` | `dracua.cli` | Zero-policy `dracua` CLI forwarding to the daemon and mapping outcomes to contract exit codes |
| `packages/cabi` | `dracua.cabi` | Pure-C11 caller-buffer embedding ABI (`include/dracua_abi.h`, ABI `v1`, `7` symbols, staticlib + cdylib verified by `G4-CABI`) |
| `ffi/macos` | `dracua.macos` | Thin Objective-C shim behind pure C11 header (`v0.2.0`: ABI `v8`, `15` symbols, `1,105` ASan/UBSan shim checks: Accessibility with visible-children pruning and O(1) `find_window_json`, Apple Vision OCR fallback, SkyLight per-PID events, cached ScreenCaptureKit, window frames, window-level `focus_window`, and one-shot foreground input) |
| `ffi/windows` | `dracua.windows` | Pure-C11/C++20 Windows backend (ABI `v1`, `12` symbols, `419` C11+C++20 shim checks + `123` C++17 UIA worker checks, pairwise disjoint Per-Monitor V2 DPI math; **Preview for `v0.2.1`** — live Win32/WGC runtime remains `Untested` and local daemon IPC transport remains `Not implemented`) |
| `ffi/linux` | `dracua.linux` | Pure-C11 Linux backend (ABI `v3`, `16` symbols, `4,905` macOS C11 shim checks + `5,309` POSIX mock checks + `5,309` TSan POSIX mock checks, `dlopen`-only linking `dl` and `pthread` with zero `$ORIGIN`; **Preview for `v0.2.1`** — AT-SPI2, XInput2, per-session Xvfb display context, and X11/Xvfb capture are mock-verified and C-harness-tested on Ubuntu 24.04 while live Linux desktop runs remain `Untested`, and production Wayland PipeWire MemFd capture, Wayland EIS input, and daemon-side `--substrate xvfb` routing remain `Not implemented`) |

Contract and C header artifacts live alongside the workspace in `contract/schema.json` `0.2.0` (`63`
`$defs`, with `42` valid and `41` invalid fixtures) and `include/dracua_abi.h`.

## Live Mac & Isolated Chrome Stopwatch Benchmark

Measured `2027-01-01` on macOS `27.2.1` (`26B131`, `arm64`) using Apple-notarized `dracua 0.2.0`
(`500623b1`, `macos_abi=8`, `Dracua.app` build `5`) alongside historical `2027-01-01` `dracua 0.1.3`
(`macos_abi=6`), `2026-12-31` `dracua 0.1.2` (`macos_abi=5`) baselines, and the `2026-12-30` `40.2 MB`
`Dracua.app` idle footprint, all under `background_only: true` with `0` focus steals. Full run details and
caveats live in [docs/action-support.md](docs/action-support.md).

| Benchmark Scenario | `dracua 0.2.0` Live Chrome Ship-Gate & Historical `v0.1.3` / `v0.1.2` Baselines | Screenshot-first baseline driver | Verification Status |
|---|---|---|---|
| `v0.2.0` live Chrome ship-gate (`500623b1`, `macos_abi=8`, `3.1 s` total) | Editable form typing `confirmed`; rejected input honesty `suspected_noop` in `221 ms`; native `<select>` choice `confirmed` in `87 ms`; 520-node deep DOM click `confirmed` in `201 ms`; compact `aria_yaml` snapshot `~322 tokens` in `117 ms`; `browser.set_input_files` safe upload `confirmed` and `.env` `refused` in `186 ms`; DNS failure (`nonexistent.invalid`) `refused`; `0` focus steals (`#354` `browser.console`, `browser.network`, `browser.dialog`, and `browser.download` parked for `v0.2.1`) | Pending paired run | Verified `2027-01-01` (`v0.2.0`) |
| Finder AX inspect (`com.apple.finder`, read-only, `#285`) | `150.6 ms` MCP warm median (`148.5 ms` min) / `151.6 ms` CLI median (`147.7 ms` min) across `270` elements (`truncated: false`) — `3.8×` faster than `v0.1.2` (`572.3 ms`; `2026-12-31` compact vs. verbose `9.6×` smaller), `0` focus steals (mutating actions `Untested`) | Pending paired run | Verified `2027-01-01` (`v0.1.3`) |
| Screen capture (`#286`, Calculator and TextEdit) | `75.2 ms` warm median (`44.0 KB` JPEG, Calculator; no separate `v0.1.2` Calculator baseline logged) / `89.4 ms` warm median (`104.4 KB` JPEG, TextEdit) — beating logged `v0.1.2` (`2026-12-31`) TextEdit 5-run median (`120.6 ms` / `23.9 KB`), `0` focus steals | Pending paired run | Verified `2027-01-01` (`v0.1.3`) |
| Calculator default window (`#288`) and case-insensitive bundle (`#256`) | Picked `window_id=761` (`37` elements, `70.6 ms`) without `--window-id`; `COM.APPLE.CALCULATOR` matched in `49.0 ms` (`0` focus steals); `7 × 6 = 42` `5/5` `confirmed` (`164–409 ms`/step, live `AXStaticText` `42`) logged on `v0.1.2` (`2026-12-31`) | Pending paired run | Verified `2027-01-01` (`v0.1.3`) |
| Declarative element wait (`computer.wait`, `#287`) | `outcome: confirmed` in `99 ms` (`103.7 ms` round-trip) without `view_id` on `AXButton` predicate, `0` focus steals | Pending paired run | Verified `2027-01-01` (`v0.1.3`) |
| Browser file upload (`browser.set_input_files`, `#289`) | `v0.2.0` (`2027-01-01`): safe upload `confirmed` and `.env` `refused` in `186 ms`; `v0.1.3` (`2027-01-01`): safe PNG `confirmed` in `226 ms` (`dom_diff`, `trustworthy: true`), `.env` path refused in `0.2 ms`, and `0` leaked Chrome processes | Pending paired run | Verified `2027-01-01` (`v0.2.0` / `v0.1.3`) |
| Rex GPU terminal (`com.superlogical.rex`, Metal/Ghostty) | Background `type` via `rung2_background_pixel` (`macos_pid_event`) delivered in `252 ms` (`activation_detected: false`, `pointer_moved: false`), returning honest `unverifiable` | Pending paired run | Verified `2027-01-01` (`v0.1.3`) |
| MCP cold boot (`initialize` + `tools/list`) & `v0.2.0` schema budget | `v0.2.0` schema: `3` tools at `13,065` schema bytes (`13.1 KB`, under the `18 KB` ceiling; live `v0.2.0` cold-boot ms/RSS not separately re-benchmarked); historical `v0.1.3` (`2027-01-01`) cold boot: `13.8 ms` median (`10.4 ms` min), `16,588` wire bytes, `8.7 MB` daemon RSS (`v0.1.2` `2026-12-31` 5-run baseline: `8.5 ms` median / `8.1 ms` min at `16,352` wire bytes) | `~222 KB` / `60+` tools (`~17×` smaller `v0.2.0` tool-schema context tax; paired baseline cold-boot latency pending a logged run) | Verified `2027-01-01` (`v0.1.3` live boot; `v0.2.0` Tier 1 schema) |
| Window discovery and verification (`apps.windows`, `apps.list`, and `computer.verify`) | `apps.windows` `2.8 ms` MCP / `10.2 ms` CLI; `apps.list` `14.8 ms`; `computer.verify` `60 ms` (`satisfied`); `0` focus steals | Pending paired run | Verified `2026-12-31` (`v0.1.2`) |
| Cold-to-first-confirmed E2E (`TextEdit`) | `419.8 ms`, `outcome: confirmed`, `0` focus steals | Pending paired run | Verified `2026-12-31` (`v0.1.2`) |
| Messages (`com.apple.MobileSMS`, Mac Catalyst) | Live background Rung 1 `ax_set_value` (Search and message box), Rung 1 `ax_press` (focus), and Rung 2 `Return` (`macos_pid_event`) all `confirmed`, `0` focus steals | Pending paired run | Verified `2026-12-31` (`v0.1.2`) |
| Microsoft Outlook (`com.microsoft.Outlook`) | Live background `New Mail` spawned compose window (`0` focus steals); Subject `ax_set_value` `confirmed` in `221 ms` (`235.9 ms` CLI total, `surface_kind: unknown`, attribute-backed two-read verification); destructive `"Discard"` auto-refused in `36 ms` | Pending paired run | Verified `2026-12-31` (`v0.1.2`) |
| 5-Step background `TextEdit` edit | `1,053.0 ms` total (`171.6 ms` median/step, `5/5` `confirmed`), `0` focus steals | Pending paired run | Verified `2026-12-31` (`v0.1.2`) |
| 100-Call mixed `TextEdit` soak (`50 inspect` + `50 act`) | `50/50` (`100%`) `confirmed`, `p50 = 108.9 ms`, `p95 = 150.9 ms`, `p99 = 189.0 ms`, `0` focus steals, daemon RSS `35.97 -> 35.84 MB` (zero leak) | Pending paired run | Verified `2026-12-31` (`v0.1.2`) |
| In-memory `--secret-stdin` redaction (`TextEdit`) | `confirmed` in `458.1 ms`, `0` leaked bytes in JSON output | Pending paired run | Verified `2026-12-31` (`v0.1.2`) |
| Read-only `inspect` (`Safari` and `Notes`) | `Safari` `173.2 ms` (`172` elements); `Notes` `native_appkit`; `0` focus steals (mutating actions remain `Untested`) | Pending paired run | Verified `2026-12-31` (`v0.1.2`) |
| 4-App background ping-pong (`TextEdit`, `Calculator`, `Finder`, and `Outlook`) | `4.47 s` total, `12/12` OK, `0` focus steals | Pending paired run | Verified `2026-12-31` (`v0.1.2`) |
| Isolated Chrome CDP (Rung 3: live website + 10-cycle form churn) | Live site `dom_snapshot` `79.5 ms` + `eval_readonly` `19.3 ms`; 10-cycle form churn `10/10` (`100%`) OK at `1,056.8 ms` median (`994.8 ms` min), `type` `90–94 ms`, `click 'Apply Note'` `134 ms`, auto-refusal on `'Submit Order'` `51.2 ms`, `0` leaks | Pending paired run | Verified `2026-12-31` (`v0.1.2`) |
| Policy and token guardrails (live refusals) | `v0.2.0` (`2027-01-01`): `.env` upload refused (`186 ms` paired upload/refusal check) and DNS failure (`nonexistent.invalid`) refused; `v0.1.3` (`2027-01-01`): `.env` refused `0.2 ms`; `v0.1.2` (`2026-12-31`): password manager (`com.apple.Passwords`) hard-denied on `start` `10.8 ms`, disallowed app `14.8 ms`, stale `view_id` `22.3 ms`, Outlook destructive `"Discard"` `36 ms`, Chrome CDP `'Submit Order'` `51.2 ms` | Pending paired run | Verified `2027-01-01` / `2026-12-31` |
| `Dracua.app` + embedded Blood daemon idle footprint | `40.2 MB` combined RSS (`32.4 MB` AppKit UI + `7.8 MB` Blood daemon at `0.0%` CPU) | Pending paired run | Verified `2026-12-30` |
| Mid-flight window move (`window_changed` halt) | Pending Tier 2 live Mac run | Pending paired run | Untested |
| Human takeover interruption (`user_interference`) | Pending Tier 2 live Mac run | Pending paired run | Untested |

> **Honesty note:** Only the macOS `27.2.1` (`26B131`) rows marked `Verified 2027-01-01` (`v0.2.0` /
> `v0.1.3`), `Verified 2026-12-31` (`v0.1.2`), and `Verified 2026-12-30` (`40.2 MB` idle footprint) above
> have been measured on a live Mac. Windows and Linux are **Preview for `v0.2.1`** — no live Windows or live
> Linux desktop runs exist on `v0.2.0`, and `#354` (`browser.console`, `browser.network`, `browser.dialog`,
> and `browser.download`) is parked for `v0.2.1`. In [docs/action-support.md](docs/action-support.md),
> production Wayland PipeWire MemFd capture, Wayland RemoteDesktop v2 EIS input, daemon-side
> `--substrate xvfb` routing, and Windows local daemon IPC transport remain `Not implemented` (fail closed),
> and live Windows, live Linux, `Mail` (`com.apple.mail`), `System Settings`, Electron, mutating actions on
> `Finder`, `Safari`, and `Notes`, Rung 2 `Hover`, `Scroll`, and `Drag`, live Rung 4 foreground actions,
> live `apps.focus` / `human_reveal` (`#326`), live `apps.launch` (`#345`), live Apple Vision OCR (`#316`),
> live `Dracua.app` `#327` GUI popover interaction, mid-flight window move, and human takeover interruption
> remain `Untested`.

## Phase 4: `Dracua.app`

Phase 4 wraps the local Blood daemon in a thin native Swift/AppKit menu-bar host (`apps/Dracua/`,
`com.dracua.app`, `LSUIElement = true`) shipped in `v0.2.0` (build `5`) as a Developer ID signed and
Apple-notarized bundle (Apple Notary ID `81239861-656b-4997-ad1a-dff325bca521`,
`spctl: accepted source=Notarized Developer ID`) with build-time `Dracua.icns`, a custom monochrome AppKit
menu-bar template icon across all four badge states, and zero automation logic of its own:

- **One signed, Apple-notarized macOS TCC identity:** persistent Developer ID bundle for Accessibility and
  Screen Recording with zero Gatekeeper warnings.
- **Zero-friction start and built-in menu-bar controls:** zero-friction default `dracua start` from local
  CLI or MCP, plus **Start session…**, 1-click browser approvals, and instant Panic Stop in the menu bar.
- **Live peek-in and secret masks:** human-only `SCStream` window viewer with in-memory redaction masks.
- **Screen-share-private human approvals and live popover (`v0.2.0`):** one-shot `Approve once` / `Deny`
  dialog (`sharingType = .none`) over a dedicated trusted approval channel, plus (`#327`) a 400 pt live
  popover with 1-click **Show** (raises an active session's browser window in the foreground, not generic
  desktop windows yet), inline Stop, editable session limits, and live push approval sheets. Signed-in
  Chrome profile push approvals (30-minute grant) work zero-copy-paste in `v0.2.0` (`#307` and `#326`);
  `#355` closed `#340` tokenless one-shot grant redemption in daemon and core while `#359` tracks foreground
  session grant terms, and live Rung 4 foreground actions and live `Dracua.app` `#327` GUI popover
  interaction remain `Untested`.
- **Takeover overlay, schedules, read-only replay, and global panic hotkey:** instant stop across sessions,
  tokens, leases, browsers, and substrates even while a long action runs.

## Documentation

- **Interactive showcase:** [https://georgesamuelson.github.io/dracua/](https://georgesamuelson.github.io/dracua/)
- **Architecture and specs:** [SPEC.md](SPEC.md), [docs/dracua_blueprint.md](docs/dracua_blueprint.md),
  [docs/PHASE3-4-ARCHITECTURE.md](docs/PHASE3-4-ARCHITECTURE.md), and [ORIGIN.md](ORIGIN.md)
- **Empirical app support matrix:** [docs/action-support.md](docs/action-support.md)
- **Decision log:** [docs/DECISIONS.tsv](docs/DECISIONS.tsv)
- **Launch promo kit and storyboards:** [docs/launch/PROMO-KIT.md](docs/launch/PROMO-KIT.md),
  [docs/launch/M1-M4-STORYBOARDS.md](docs/launch/M1-M4-STORYBOARDS.md),
  [docs/launch/MOTION-TEMPLATES.md](docs/launch/MOTION-TEMPLATES.md), and
  [docs/launch/COPY-SHEET.md](docs/launch/COPY-SHEET.md)

## License

MIT. See [LICENSE](LICENSE).
