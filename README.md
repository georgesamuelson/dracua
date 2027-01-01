![dracua — Desktop control for AI agents, written in Blood](site/assets/dracua-hero.svg)

# dracua

**Model-agnostic, background-first desktop control for AI agents, written in [Blood](https://blood-lang.org).**

Dracua lets an agent, a script, or a person drive desktop apps and isolated browser tabs behind your active
window, while you keep your mouse and keyboard. It works with any model because there is no model inside it.

**[Launch the live interactive 3D showcase ->](https://georgesamuelson.github.io/dracua/)** · **[Download v0.1.2 (Apple-notarized macOS) ->](https://github.com/georgesamuelson/dracua/releases/tag/v0.1.2)**

> **Honest status (Tier 1 verified; live macOS 27.2.1 Tier 2 results logged 2026-12-31 on `v0.1.2`).**
> Release `v0.1.2` (Developer ID signed and Apple-notarized for Apple Silicon macOS 15+, zero Gatekeeper
> warnings, persistent Accessibility and Screen Recording grants, zero-friction default `dracua start`,
> built-in menu-bar Panic Stop, **Start session…**, and 1-click browser approvals; `Dracua-v0.1.2-macos-arm64.zip`,
> `dracua-v0.1.2-macos-arm64.tar.gz`, and `SHA256SUMS.txt` on the
> [v0.1.2 release page](https://github.com/georgesamuelson/dracua/releases/tag/v0.1.2)) · Blood `0.0.26` ·
> MIT License · Protocol `1` (`contract/schema.json` `0.2.0-draft`) · macOS ABI `v5` · Windows ABI `v1` ·
> Linux ABI `v1` · C embedding ABI `v1` · **`570` Tier 1 Blood tests** · **`58` Swift tests** ·
> **`17/17` blocking gate rows (`FAILS: 0`)**.
>
> All deterministic Tier 1 tests, sanitizer checks, schema checks, C11 smoke tests, and `Dracua.app` bundle
> checks pass locally on macOS. Live macOS `27.2.1` (`26B131`, `arm64`, `dracua 0.1.2`, `macos_abi=5`) Tier 2
> background runs for `dracua mcp` cold boot (5 runs), `apps.windows` and `apps.list` discovery,
> `computer.verify`, Messages (`com.apple.MobileSMS`) Rung 1 and Rung 2 `Return` (`macos_pid_event`),
> Microsoft Outlook `New Mail` compose, Subject `ax_set_value` (`confirmed`), and destructive `"Discard"`
> auto-refusal, Calculator (`7 × 6 = 42`), TextEdit cold-to-first-confirmed E2E, 5-step edit, 100-call mixed
> soak, `--secret-stdin` in-memory redaction, and 5-run JPEG `capture`, read-only `inspect` on Finder,
> Safari, and Notes, 4-app background ping-pong (12 ops), isolated Chrome CDP (live website and 10-cycle
> form churn), and live policy/token guardrails are logged in [docs/action-support.md](docs/action-support.md)
> (alongside the `2026-12-30` `Dracua.app` `40.2 MB` idle footprint). Linux rows remain **`Not implemented`**
> (fail closed), and `Mail`, `System Settings`, Electron, mutating actions on `Finder`, `Safari`, and
> `Notes`, Rung 2 `Hover`, `Scroll`, and `Drag`, Rung 4 foreground actions, mid-flight window move, human
> takeover interruption, and Windows rows remain **`Untested`**.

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
  at `16,318` bytes (`16,352`-byte full `tools/list` response under the `18 KB` ceiling), alongside a
  zero-allocation caller-buffer pure C11 embedding ABI (`include/dracua_abi.h`, ABI `v1`, and `7`
  staticlib/cdylib symbols).

## Build and verify

Download the Developer ID signed, Apple-notarized macOS `v0.1.2` release (`Dracua-v0.1.2-macos-arm64.zip`,
`dracua-v0.1.2-macos-arm64.tar.gz`, and `SHA256SUMS.txt`) from
[GitHub Releases](https://github.com/georgesamuelson/dracua/releases/tag/v0.1.2), or build from source.
Building from source requires macOS, Xcode's command line tools, Node.js (zero npm packages), and Blood
`0.0.26`.

```bash
blood build dracua.cli.main -o ./dracua
./dracua version
./dracua doctor --json
./dracua setup --json
./scripts/check.sh
```

`./scripts/check.sh` is the single blocking gate across all `17/17` rows and exits `0` only at `FAILS: 0`.
Run `bash scripts/gate/selftest.sh` after any gate change.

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
| `packages/mcp` | `dracua.mcp` | Stdio JSON-RPC 2.0 MCP server exposing `apps`, `browser`, and `computer` flattened from `contract/schema.json` (`16,318` bytes; `16,352`-byte full `tools/list` response under the `18 KB` ceiling) |
| `packages/cli` | `dracua.cli` | Zero-policy `dracua` CLI forwarding to the daemon and mapping outcomes to contract exit codes |
| `packages/cabi` | `dracua.cabi` | Pure-C11 caller-buffer embedding ABI (`include/dracua_abi.h`, ABI `v1`, `7` symbols, staticlib + cdylib verified by `G4-CABI`) |
| `ffi/macos` | `dracua.macos` | Thin Objective-C shim behind pure C11 header (ABI `v5`, `12` symbols, `851` ASan/UBSan shim checks: Accessibility, SkyLight per-PID events, ScreenCaptureKit, window frames, and one-shot foreground input) |
| `ffi/windows` | `dracua.windows` | Pure-C11/C++20 Windows backend (ABI `v1`, `12` symbols, `418` C11+C++20 shim checks + `123` C++17 UIA worker checks, pairwise disjoint Per-Monitor V2 DPI math; live Win32/WGC runtime untested pending Windows CI) |
| `ffi/linux` | `dracua.linux` | Pure-C11 Linux backend (ABI `v1`, `14` symbols, `158` C11 shim checks + `180` POSIX mock checks, `dlopen`-only linking `dl` and `pthread` with zero `$ORIGIN`; live AT-SPI2, PipeWire, and Wayland EIS paths remain fail-closed pending Linux CI) |

Contract and C header artifacts live alongside the workspace in `contract/schema.json` (`62` `$defs`, with
`33` valid and `33` invalid fixtures) and `include/dracua_abi.h`.

## Live Mac & Isolated Chrome Stopwatch Benchmark

Measured `2026-12-31` on macOS `27.2.1` (`26B131`, `arm64`) using `dracua 0.1.2` (`macos_abi=5`) under
`background_only: true` with `0` focus steals across every single run (with the `40.2 MB` `Dracua.app` idle
footprint dated `2026-12-30`). Full run details and caveats live in
[docs/action-support.md](docs/action-support.md).

| Benchmark Scenario | `dracua 0.1.2` | Screenshot-first baseline driver | Verification Status |
|---|---|---|---|
| MCP cold boot (`initialize` + `tools/list`, 5 runs) | `8.5 ms` median (`8.1 ms` min); `3` tools (`16,318`-byte schema; `16,352`-byte full `tools/list` response under the `18 KB` ceiling) | `~222 KB` / `60+` tools (`~13×` smaller tool-schema context tax; paired baseline cold-boot latency pending a logged run) | Verified `2026-12-31` |
| Window discovery and verification (`apps.windows`, `apps.list`, and `computer.verify`) | `apps.windows` `2.8 ms` MCP / `10.2 ms` CLI; `apps.list` `14.8 ms`; `computer.verify` `60 ms` (`satisfied`); `0` focus steals | Pending paired run | Verified `2026-12-31` |
| Cold-to-first-confirmed E2E (`TextEdit`) | `419.8 ms`, `outcome: confirmed`, `0` focus steals | Pending paired run | Verified `2026-12-31` |
| Messages (`com.apple.MobileSMS`, Mac Catalyst) | Live background Rung 1 `ax_set_value` (Search and message box), Rung 1 `ax_press` (focus), and Rung 2 `Return` (`macos_pid_event`) all `confirmed`, `0` focus steals | Pending paired run | Verified `2026-12-31` |
| Microsoft Outlook (`com.microsoft.Outlook`) | Live background `New Mail` spawned compose window (`0` focus steals); Subject `ax_set_value` `confirmed` in `221 ms` (`235.9 ms` CLI total, `surface_kind: unknown`, attribute-backed two-read verification); destructive `"Discard"` auto-refused in `36 ms` | Pending paired run | Verified `2026-12-31` |
| Calculator (`com.apple.calculator`, `7 × 6 = 42`) | `5/5` `confirmed` (`164–409 ms`/step, live `AXStaticText` readback `42`, `0` focus steals; untitled helper strip required `--window-id`) | Pending paired run | Verified `2026-12-31` |
| 5-Step background `TextEdit` edit | `1,053.0 ms` total (`171.6 ms` median/step, `5/5` `confirmed`), `0` focus steals | Pending paired run | Verified `2026-12-31` |
| 100-Call mixed `TextEdit` soak (`50 inspect` + `50 act`) | `50/50` (`100%`) `confirmed`, `p50 = 108.9 ms`, `p95 = 150.9 ms`, `p99 = 189.0 ms`, `0` focus steals, daemon RSS `35.97 -> 35.84 MB` (zero leak) | Pending paired run | Verified `2026-12-31` |
| In-memory `--secret-stdin` redaction (`TextEdit`) | `confirmed` in `458.1 ms`, `0` leaked bytes in JSON output | Pending paired run | Verified `2026-12-31` |
| Screenshot capture (`TextEdit`, 5 runs, 1280 px max edge) | `120.6 ms` median (`116.0 ms` min), `23.9 KB` JPEG, `0` focus steals | Pending paired run | Verified `2026-12-31` |
| Read-only `inspect` (`Finder`, `Safari`, and `Notes`) | `Safari` `173.2 ms` (`172` elements); `Notes` `native_appkit`; `Finder` compact vs. verbose `9.6×` smaller; `0` focus steals (mutating actions remain `Untested`) | Pending paired run | Verified `2026-12-31` |
| 4-App background ping-pong (`TextEdit`, `Calculator`, `Finder`, and `Outlook`) | `4.47 s` total, `12/12` OK, `0` focus steals | Pending paired run | Verified `2026-12-31` |
| Isolated Chrome CDP (Rung 3: live website + 10-cycle form churn) | Live site `dom_snapshot` `79.5 ms` + `eval_readonly` `19.3 ms`; 10-cycle form churn `10/10` (`100%`) OK at `1,056.8 ms` median (`994.8 ms` min), `type` `90–94 ms`, `click 'Apply Note'` `134 ms`, auto-refusal on `'Submit Order'` `51.2 ms`, `0` leaks | Pending paired run | Verified `2026-12-31` |
| Policy and token guardrails (live refusals) | Password manager (`com.apple.Passwords`) hard-denied on `start` `10.8 ms`, disallowed app `14.8 ms`, stale `view_id` `22.3 ms`, Outlook destructive `"Discard"` `36 ms`, Chrome CDP `'Submit Order'` `51.2 ms` | Pending paired run | Verified `2026-12-31` |
| `Dracua.app` + embedded Blood daemon idle footprint | `40.2 MB` combined RSS (`32.4 MB` AppKit UI + `7.8 MB` Blood daemon at `0.0%` CPU) | Pending paired run | Verified `2026-12-30` |
| Mid-flight window move (`window_changed` halt) | Pending Tier 2 live Mac run | Pending paired run | Untested |
| Human takeover interruption (`user_interference`) | Pending Tier 2 live Mac run | Pending paired run | Untested |

> **Honesty note:** Only the macOS `27.2.1` (`26B131`) rows marked `Verified 2026-12-31` (and the
> `2026-12-30` `40.2 MB` idle footprint) above have been measured on a live Mac. In
> [docs/action-support.md](docs/action-support.md), live Linux rows remain `Not implemented` (fail closed),
> and `Mail` (`com.apple.mail`), `System Settings`, Electron, mutating actions on `Finder`, `Safari`, and
> `Notes`, Rung 2 `Hover`, `Scroll`, and `Drag`, Rung 4 foreground actions, mid-flight window move, human
> takeover interruption, and Windows rows remain `Untested`.

## Phase 4: `Dracua.app`

Phase 4 wraps the local Blood daemon in a thin native Swift/AppKit menu-bar host (`apps/Dracua/`,
`com.dracua.app`, `LSUIElement = true`) shipped in `v0.1.2` as a Developer ID signed and Apple-notarized
bundle with build-time `Dracua.icns`, a custom monochrome AppKit menu-bar template icon across all four
badge states, and zero automation logic of its own:

- **One signed, Apple-notarized macOS TCC identity:** persistent Developer ID bundle for Accessibility and
  Screen Recording with zero Gatekeeper warnings.
- **Zero-friction start and built-in menu-bar controls:** zero-friction default `dracua start` from local
  CLI or MCP, plus **Start session…**, 1-click browser approvals, and instant Panic Stop in the menu bar.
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
