![dracua — Desktop control for AI agents, written in Blood](site/assets/dracua-hero.svg)

# dracua

**Model-agnostic, background-first desktop control for AI agents, written in [Blood](https://blood-lang.org).**

Dracua lets an agent, a script, or a person drive desktop apps and isolated browser tabs behind your active
window, while you keep your mouse and keyboard. It works with any model because there is no model inside it.

**[Launch the live interactive 3D showcase ->](https://georgesamuelson.github.io/dracua/)**

> **Honest status (Tier 1 verified; final live macOS 27.2.1 Tier 2 results logged 2026-12-30).**
> Blood `0.0.26` · MIT License · Protocol `1` (`contract/schema.json` `0.2.0-draft`) · macOS ABI `v4` ·
> Windows ABI `v1` · Linux ABI `v1` · C embedding ABI `v1` · **`468` Tier 1 Blood tests** · **`42` Swift
> tests** · **`17` blocking gate rows (`FAILS: 0`)** · **`91` gate selftest cases (`0` wrong)**.
>
> All deterministic Tier 1 tests, sanitizer checks, schema checks, C11 smoke tests, and `Dracua.app` bundle
> checks pass locally on macOS. Live macOS `27.2.1` (`26B131`, `arm64`) Tier 2 background runs for `dracua
> mcp` cold boot (5 runs), cold-to-first-confirmed E2E, Finder `Downloads` compact `inspect` (5 runs),
> `dracua capture` JPEG (5 runs), 4-app background ping-pong (12 interleaved ops), 5-step `TextEdit` edit,
> 100-call mixed `TextEdit` soak (plus earlier 50-step soak), `--secret-stdin` in-memory redaction,
> Calculator `ax_press`, Outlook `New Mail` `ax_press` and Subject `ax_set_value`, five live refusals,
> `Dracua.app` idle footprint, and 10-cycle isolated Chrome CDP churn plus web-form fill and submit are
> logged in [docs/action-support.md](docs/action-support.md); Linux rows remain **`Not implemented`**
> (fail closed), and `Notes`, `Mail`, `Safari`, `System Settings`, Electron, Catalyst, Rung 2, Rung 4,
> mid-flight window move, human takeover interruption, and Windows rows remain **`Untested`**.

## Why dracua

- **The 4-rung action ladder:** (1) background accessibility action, (2) background event to one process,
  (3) isolated browser DevTools channel (CDP), and (4) one foreground action as a last resort. Dracua tries
  rungs in the order a surface supports and skips rungs known not to work there.
- **Hard `background_only` wall + Option 3 `guest_hid`:** `background_only` defaults to `true`, the daemon
  enforces it, and no request field loosens it. Host Rung 4 requires an explicit opted-in session plus a
  human-approved one-shot grant that expires after a single action. Under George's Option 3 ruling,
  creation-time `guest_hid: true` is allowed only on an isolated `headless_vm` lease, still tries Rungs 1
  through 3 first, enforces destructive confirmations, and pauses immediately on `user_interference`.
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
- **Compact MCP surface and pure C11 ABI:** three stdio MCP tools (`apps`, `browser`, and `computer`) sit
  at `16,316` bytes under the `18 KB` `tools/list` ceiling, alongside a zero-allocation caller-buffer pure
  C11 embedding ABI (`include/dracua_abi.h`, ABI `v1`, and `7` staticlib/cdylib symbols).

## Build and verify

You need macOS, Xcode's command line tools, Node.js (zero npm packages), and Blood `0.0.26`.

```bash
blood build dracua.cli.main -o ./dracua
./dracua version
./dracua doctor --json
./dracua setup --json
./scripts/check.sh
```

`./scripts/check.sh` is the single blocking gate across all `17` rows and exits `0` only at `FAILS: 0`.
Run `bash scripts/gate/selftest.sh` (`91` break-and-verify cases) after any gate change.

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
| `packages/mcp` | `dracua.mcp` | Stdio JSON-RPC 2.0 MCP server exposing `apps`, `browser`, and `computer` flattened from `contract/schema.json` (`16,316` / `18,000` bytes) |
| `packages/cli` | `dracua.cli` | Zero-policy `dracua` CLI forwarding to the daemon and mapping outcomes to contract exit codes |
| `packages/cabi` | `dracua.cabi` | Pure-C11 caller-buffer embedding ABI (`include/dracua_abi.h`, ABI `v1`, `7` symbols, staticlib + cdylib verified by `G4-CABI`) |
| `ffi/macos` | `dracua.macos` | Thin Objective-C shim behind pure C11 header (ABI `v4`, `12` symbols, `547` ASan/UBSan shim checks: Accessibility, SkyLight per-PID events, ScreenCaptureKit, window frames, and one-shot foreground input) |
| `ffi/windows` | `dracua.windows` | Pure-C11 Windows backend (ABI `v1`, `12` symbols, `329` C11 shim checks + `123` C++17 UIA worker checks, pairwise disjoint Per-Monitor V2 DPI math; live Win32/WGC runtime untested pending Windows CI) |
| `ffi/linux` | `dracua.linux` | Pure-C11 Linux backend (ABI `v1`, `14` symbols, `142` C11 shim checks + `171` POSIX mock checks, `dlopen`-only linking `dl` and `pthread` with zero `$ORIGIN`; live AT-SPI2, PipeWire, and Wayland EIS paths remain fail-closed pending Linux CI) |

Contract and C header artifacts live alongside the workspace in `contract/schema.json` (`50` `$defs`, with
`21` valid and `24` invalid fixtures) and `include/dracua_abi.h`.

## Live Mac & Isolated Chrome Stopwatch Benchmark

Measured `2026-12-30` on macOS `27.2.1` (`26B131`, `arm64`) via `Dracua.app`'s bundled
`Contents/Helpers/dracua` under `background_only: true`. Full run details and caveats live in
[docs/action-support.md](docs/action-support.md).

| Benchmark Scenario | `dracua` | Screenshot-first baseline driver | Verification Status |
|---|---|---|---|
| MCP cold boot (`initialize` + `tools/list`, 5 runs) | `9.0 ms` median (`5` runs); an earlier benchmark that also included `resources/list` recorded a `10.0 ms` median (`8.8 ms` min); `3` tools (`15,571`-byte measured `tools/list` schema; `15.6–17.1 KB` full cold-boot response, `~4.3k` tokens; current `tools/list` schema `16,316` bytes under the `18 KB` budget) | `~222 KB` / `60+` tools (`~13×` smaller tool-schema context tax; paired baseline cold-boot latency pending a logged run) | Verified `2026-12-30` |
| Cold-to-first-confirmed E2E (`start` + `inspect` + `ax_set_value`) | `235.4 ms`, `outcome: confirmed`, `0` focus steals | Pending paired run | Verified `2026-12-30` |
| `Dracua.app` + embedded Blood daemon idle footprint | `40.2 MB` combined RSS (`32.4 MB` AppKit UI + `7.8 MB` Blood daemon at `0.0%` CPU) | Pending paired run | Verified `2026-12-30` |
| Finder `Downloads` compact `inspect` (5 runs, no screenshot) | `135.9 ms` median (`5.5–9.1 KB` compact vs. `32.3 KB` verbose; earlier single verbose/uncompacted run `177.4 ms`, `15` elements), `surface_kind: native_appkit`, `echo_risk: false`, `0` focus steals (writes `Untested`) | Pending paired run | Verified `2026-12-30` |
| Screenshot capture (`dracua capture`, 5 runs, 1280 px max edge) | `103.1 ms` median (`80.0 ms` min), `32.9 KB` JPEG payload, `0` focus steals (earlier cold single capture `374.6 ms`, `32.5 KB` JPEG) | Pending paired run | Verified `2026-12-30` |
| 4-App background ping-pong (12 interleaved ops across `TextEdit`, `Calculator` `AXPress`, `Finder`, and `Outlook`) | `2.46 s` total, `12/12` OK, `0` focus steals | Pending paired run | Verified `2026-12-30` |
| 5-Step background `TextEdit` edit | `940.1 ms` total (`163.3 ms` median/step), `0` focus steals (earlier pre-rebuild 5-step run `679.6 ms` total / `126.3 ms` median/step) | Pending paired run | Verified `2026-12-30` |
| 100-Call mixed `TextEdit` soak (`50 inspect` + `50 act`) | `50/50` (`100%`) `confirmed`, `p50 = 69.4 ms`, `p95 = 128.0 ms`, `p99 = 152.7 ms`, `0` focus steals, Blood daemon RSS `12.02 MB -> 14.30 MB` (`+2.28 MB`) (earlier 50-step soak `49/50` `confirmed`, `11.07 s` total, `192.9 ms` p50, `382.9 ms` p95) | Pending paired run | Verified `2026-12-30` |
| In-memory `--secret-stdin` redaction | `confirmed` in `112.2 ms`, `0` leaked bytes in JSON output | Pending paired run | Verified `2026-12-30` |
| Calculator background Rung 1 `ax_press` (`Multiply`, `6`, and `Equals`) | `75.6–151.5 ms`, `outcome: confirmed`, `0` focus steals, live `AXStaticText` readback | Pending paired run | Verified `2026-12-30` |
| Outlook background `New Mail` `ax_press` + Subject `ax_set_value` | `New Mail` spawned compose window `Untitled` (`0` focus steals); `ax_set_value` wrote Subject in `245 ms` (`changed: true`, honestly `unverifiable` on `unknown` bundle) | Pending paired run | Verified `2026-12-30` |
| 10-Cycle isolated Chrome CDP churn (`open` + `dom_snapshot` + `type` + `submit` + `eval_readonly` + `close` × 10) | `10/10` (`100%`) OK, `1,546.5 ms` median (`1,215.4 ms` min), `2.9 KB` DOM payload, `0` leaked temp dirs, `0` leaked Chrome processes; automatic destructive refusal on `"Submit Order"` (`54.4 ms`, `destructive_confirmation_required`); form timings: `type` #1 `151.2 ms`, `type` #2 `95.5 ms`, `click 'Apply Note'` `128.6 ms`, `eval_readonly` `19.5 ms` | Pending paired run | Verified `2026-12-30` |
| Policy and token guardrails (5 verified live refusals) | `stale_view_id` `16.2 ms`, `app_not_allowlisted` `11.5 ms`, `background_unavailable` `33.2 ms`, `screen_recording_missing` `17.0 ms`, `destructive_confirmation_required` `54.4 ms` | Pending paired run | Verified `2026-12-30` |
| Mid-flight window move (`window_changed` halt) | Pending Tier 2 live Mac run | Pending paired run | Untested |
| Human takeover interruption (`user_interference`) | Pending Tier 2 live Mac run | Pending paired run | Untested |

> **Honesty note:** Only the macOS `27.2.1` (`26B131`) rows marked `Verified 2026-12-30` above have been
> measured on a live Mac. In [docs/action-support.md](docs/action-support.md), live Linux rows remain
> `Not implemented` (fail closed), and `Notes` (`com.apple.Notes`), `Mail` (`com.apple.mail`), `Safari`,
> `System Settings`, Electron, Catalyst, Rung 2, Rung 4, mid-flight window move, human takeover
> interruption, and Windows rows remain `Untested`.

## Phase 4: `Dracua.app`

Phase 4 wraps the local Blood daemon in a thin native Swift/AppKit menu-bar host (`apps/Dracua/`,
`com.dracua.app`, `LSUIElement = true`) with build-time `Dracua.icns`, a custom monochrome AppKit
menu-bar template icon across all four badge states, and zero automation logic of its own:

- **One signed macOS TCC identity:** persistent Developer ID bundle for Accessibility and Screen Recording.
- **Live peek-in and secret masks:** human-only `SCStream` window viewer with in-memory redaction masks.
- **Screen-share-private human approvals:** one-shot `Approve once` / `Deny` dialog (`sharingType = .none`)
  over a dedicated trusted approval channel.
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
