![dracua — Desktop control for AI agents, written in Blood](site/assets/dracua-hero.svg)

# dracua

**Model-agnostic, background-first desktop control for AI agents, written in [Blood](https://blood-lang.org).**

Dracua lets an agent, a script, or a person drive desktop apps and isolated browser tabs behind your active
window, while you keep your mouse and keyboard. It works with any model because there is no model inside it.

**[Launch the live interactive 3D showcase ->](https://georgesamuelson.github.io/dracua/)**

> **Honest status (Phase 3 foundation verified in Tier 1).**
> Blood `0.0.26` · MIT License · Protocol `1` (`contract/schema.json` `0.2.0-draft`) · macOS ABI `v4` ·
> Windows ABI `v1` · Linux ABI `v1` · C embedding ABI `v1` · **`398` Tier 1 Blood tests** · **`16` blocking
> gate rows (`FAILS: 0`)** · **`77` gate selftest cases (`0` wrong)**.
>
> All deterministic Tier 1 tests, sanitizer checks, schema checks, and C11 smoke tests pass locally on macOS.
> Live OS app rows in [docs/action-support.md](docs/action-support.md) remain **`Untested`** pending
> owner-authorized Tier 2 runs on a disposable window.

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
  at `15,493` bytes under the `18 KB` `tools/list` ceiling, alongside a zero-allocation caller-buffer pure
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

`./scripts/check.sh` is the single blocking gate across all `16` rows and exits `0` only at `FAILS: 0`.
Run `bash scripts/gate/selftest.sh` (`77` break-and-verify cases) after any gate change.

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
| `packages/mcp` | `dracua.mcp` | Stdio JSON-RPC 2.0 MCP server exposing `apps`, `browser`, and `computer` flattened from `contract/schema.json` (`15,493` / `18,000` bytes) |
| `packages/cli` | `dracua.cli` | Zero-policy `dracua` CLI forwarding to the daemon and mapping outcomes to contract exit codes |
| `packages/cabi` | `dracua.cabi` | Pure-C11 caller-buffer embedding ABI (`include/dracua_abi.h`, ABI `v1`, `7` symbols, staticlib + cdylib verified by `G4-CABI`) |
| `ffi/macos` | `dracua.macos` | Thin Objective-C shim behind pure C11 header (ABI `v4`, `12` symbols, `547` ASan/UBSan shim checks: Accessibility, SkyLight per-PID events, ScreenCaptureKit, window frames, and one-shot foreground input) |
| `ffi/windows` | `dracua.windows` | Pure-C11 Windows backend (ABI `v1`, `12` symbols, `167` C11 shim checks + `113` C++17 UIA worker checks, pairwise disjoint Per-Monitor V2 DPI math; live Win32/WGC runtime untested pending Windows CI) |
| `ffi/linux` | `dracua.linux` | Pure-C11 Linux backend (ABI `v1`, `14` symbols, `142` C11 shim checks + `145` POSIX mock checks, `dlopen`-only linking `dl` and `pthread` with zero `$ORIGIN`; live AT-SPI2, PipeWire, and Wayland EIS paths remain fail-closed pending Linux CI) |

Contract and C header artifacts live alongside the workspace in `contract/schema.json` (`50` `$defs`, with
`16` valid and `18` invalid fixtures) and `include/dracua_abi.h`.

## Live Mac & Isolated Chrome Stopwatch Benchmark

Real stopwatch measurements will be recorded once George authorizes Tier 2 runs on a disposable macOS window
and an isolated Chrome profile. Until those runs are captured and logged with OS build dates in
[docs/action-support.md](docs/action-support.md), every cell stays honestly marked pending.

| Benchmark Scenario | `dracua` | Screenshot-first baseline driver | Verification Status |
|---|---|---|---|
| Background `ax_press` on disposable native app (focus untouched) | Pending Tier 2 live Mac run | Pending Tier 2 live Mac run | Untested |
| Text-only element snapshot payload (`image_bytes: 0`) | Pending Tier 2 live Mac run | Pending Tier 2 live Mac run | Untested |
| Isolated Chrome Rung 3 CDP click + DOM verify | Pending Tier 2 live Mac run | Pending Tier 2 live Mac run | Untested |
| Mid-flight window move (`window_changed` halt) | Pending Tier 2 live Mac run | Pending Tier 2 live Mac run | Untested |
| Human takeover interruption (`user_interference`) | Pending Tier 2 live Mac run | Pending Tier 2 live Mac run | Untested |
| Secret input redaction check before disk | Pending Tier 2 live Mac run | Pending Tier 2 live Mac run | Untested |

> **Honesty note:** No live macOS, Windows, or Linux desktop app has been driven by dracua yet. All live OS
> app rows in [docs/action-support.md](docs/action-support.md) remain `Untested` pending Tier 2.

## Upcoming Phase 4: `Dracua.app`

Phase 4 wraps the local Blood daemon in a thin native Swift/AppKit menu-bar host (`apps/Dracua/`,
`com.dracua.app`, `LSUIElement = true`) with zero automation logic of its own:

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
