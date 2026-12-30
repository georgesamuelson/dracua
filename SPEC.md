# Dracua: living build spec

Started 2026-12-29. Built only from `ORIGIN.md`, `docs/dracua_blueprint.md`, `docs/RESEARCH-SYNTHESIS.md`,
`contract/schema.json`, the rules in `.agents/rules/`, and public vendor documentation.

## Done predicate

`./scripts/check.sh` prints `FAILS: 0` with every automatable acceptance test present as a passing test.
Any check that needs a real device or a permission grant is listed as MANUAL, with the reason.

## Round command

`./scripts/check.sh`: Blood pin, Blood check, macOS shim and ABI, contract and fixtures, Blood tests,
licenses (X1), keys (X2), US English (X3), serial commas (X4), hygiene (X5), and stale references (X6).
It ends with a PASS/FAIL table and a `FAILS` count.

## Stop rule

Stop at `FAILS: 0` with the automatable tests covered, or after 3 rounds with no progress on the same
failure. At most 3 review-and-fix rounds. The final check allows no fixes.

## Decisions

| # | Decision | Why |
|---|---|---|
| D1 | Pin Blood 0.0.26 in `workspace.blood`, mirrored in `.blood-version` | Pre-alpha releases break each other; the compiler enforces the first and directories read the second |
| D2 | `contract/schema.json` (`0.2.0-draft`, protocol 1) drives daemon RPC, MCP tools, the C ABI, and SDKs | One contract, verified with valid and invalid fixtures and zero-dependency validation |
| D3 | `background_only: true` is the default, and Rung 4 needs a one-shot grant | Dracua never takes the user's focus by surprise |
| D4 | Five outcomes, and `confirmed` needs trustworthy evidence | An agent can act on a result without guessing |
| D5 | `ffi/macos` is its own workspace member behind a pure C11 header | Blood refuses paths outside a package, and OS types stay in one place |
| D6 | `dracua.core` has `caps: []`, no `ffi:` block, and no host service in `needs` | All three together keep the core pure; `caps` alone does not |
| D7 | Agents run Tier 1 deterministic tests only | Rules get proven without touching the live desktop |
| D8 | Secrets are redacted in memory before anything reaches disk | Recordings and logs cannot leak what they never held |
| D9 | The Phase 2 site is static, self-hosted, and labeled as a simulation | Honest demos, and no third-party code |
| D10 | Promo videos follow George's style guide, and George posts them | One look, and only the owner publishes |
| D11 | `georgesamuelson/dracua` is live with Ace access and starts unlocked (`georgesamuelson/gs#1128`) | George still makes the first push of `main` once Stage 2 is confirmed ready |

## Command line

Working verbs: `daemon`, `mcp`, `start`, `stop`, `doctor`, `setup`, `inspect`, `act`, `capture`, `ps`, `version`,
and `help`. All are wired to the macOS layers (ABI version 4) and the local Unix-socket daemon (mode
`0600`, local-only). `dracua start` opens a labeled session in the running daemon and prints its caller
token once; `dracua stop` ends one session or panic-stops all sessions. `call` is still to come.

`setup --json` and `doctor --json` each print one line. The commands are listed once, in `COMMANDS` in
`packages/cli/main.blood`, and `setup` reads that list to say whether this build has an MCP server.

`act` takes one `ActionStep` as JSON. Text that must stay private comes from standard input with
`--secret-stdin`; a step that carries `secret: true` without that flag is a command error.

`--session <label>` is how the command line names a session. The CLI copies it into the request as
`session_label`, so JSON typed at a shell can leave that field out. If both are given and they differ, the
CLI refuses the request with `session_label_mismatch`.

| Exit status | Meaning |
|---|---|
| 0 | `confirmed`, or the command succeeded |
| 1 | The command itself failed |
| 2 | `refused` |
| 3 | `partial` |
| 4 | `unverifiable` |
| 5 | `suspected_noop` |

## Requirements

| Slice | Proof | State |
|---|---|---|
| 1 Pinned workspace, governance, `.gitignore` secret patterns, and gate | G0, G1, G2, BLOOD-TESTS, X1 to X6, S1, and `scripts/gate/selftest.sh` | built 2026-12-29 |
| 2 Contract `0.2.0-draft`, 10 valid + 11 invalid fixtures, and zero-dependency checker | G3 and 6 G3 cases in `scripts/gate/selftest.sh` | built 2026-12-29 |
| 3 Core policy, linear tokens, ladder, `VerifyPredicate` expectations, waits, bounded `run_script`, outcomes, and coordinates | Deterministic tests in `packages/core` and linear-handle compile checks | built 2026-12-29 |
| 4 macOS shim (ABI 4, 12 symbols) and platform layers: accessibility, stable element ids, background and one-shot foreground input, window frames, letter shortcuts, capture, and permissions | G2 with the shim unit tests, tests in `ffi/macos`, plus MANUAL Tier 2 | built 2026-12-30; Tier 2 not run |
| 5 Command line and local Unix-socket daemon (`daemon`, `start`, `stop`, `setup`, `inspect`, `act`, `capture`, `ps`, `doctor`) | Deterministic tests in `packages/cli` and `packages/daemon` | built 2026-12-29 |
| 6 MCP stdio server, browser DevTools channel, batches, scripts, and waits | `expect`, waits, `run_script`, the MCP server, and the browser CDP protocol and client, all in Tier 1 | built except the live browser channel |
| 7 Interactive site | S1-SITE | built 2026-12-29 |
| 8 Multi-session daemon, recording, C ABI, Windows, and Linux | Tier 1 on three systems | planned (Phase 3) |
| 9 `Dracua.app` | Fixture daemon tests, plus MANUAL permission checks | planned (Phase 4) |

## Scores

| Round | FAILS | Blood tests | Changed |
|---|---|---|---|
| 1 | 3 | 10 | Initial workspace, stubs, gate, and docs; G3, X5, and X6 waited on George's guard approval |
| 2 | 0 | 10 | Landed `.gitignore` secret patterns, `contract/schema.json` `0.2.0-draft`, 16 fixtures, `schema-check.mjs`, full `selftest.sh` (37 cases), and Stage 1 synthesis; ready for Stage 3 fan-out |
| 3 | 0 | 180 | Action ladder, policy and redaction tests, `handle_act`, `dracua act`, macOS layers moved into `ffi/macos`, and the ABI self-test fix |
| 4 | 0 | 196 | Renamed `view_handles.blood` with handle and grant tests, re-read clock before grant expiry in `run_step`, tightened `ActionResponse` `partial` and `suspected_noop` schema rules with two invalid fixtures, and synced docs |
| 5 | 0 | 199 | Moved `Browser.read_page` before final policy re-check, user-interference check, and grant spend in `run_step`, with three Tier 1 regression tests |
| 6 | 0 | 238 | Landed Phase 2 interactive site (`S1-SITE`), local Unix-socket daemon (`daemon`, `start`, `stop`), macOS ABI v3 (`setup`), `VerifyPredicate` expectations, event-driven waits, bounded `run_script`, core evidence hardening (`judge_frame` sample counting, post-spend `safe_to_retry`, ticking-clock mitigation, missing-samples invalid fixture), and linear-handle negative compile checks |
| 7 | 0 | 279 | macOS ABI v4 (one-shot foreground input, window frames, and letter shortcuts by keyboard layout), a filter for dracua's own presses, permanent shim unit tests in G2, `unsupported_action` for a refused argument, and one-line `setup --json` |

## Phases

| # | Phase | State | Issues |
|---|---|---|---|
| 1 | Core driver (macOS) | built (Tier 2 live-Mac runs still manual) | DRC-01 to DRC-15 |
| 2 | Agent-ready: MCP, browser, batches, waits, scripts, and site | built except the live browser channel and `call` | DRC-16 to DRC-23 |
| 3 | Multi-session and cross-platform | in progress | DRC-24 to DRC-30 |
| 4 | `Dracua.app` | planned | DRC-31 to DRC-35 |
| 5 | Promo and Blood ecosystem | planned | DRC-36 to DRC-45 |

## Waiting on George

1. Review `ORIGIN.md` and `AGENTS.md`, and make the first push of `main` to `georgesamuelson/dracua` once
   the main thread confirms `main` is ready (`docs/GITHUB-SETUP.md`, step 3).
2. Add the repository description and topics after the first push (`docs/GITHUB-SETUP.md`, step 4; DRC-41).
3. Choose the finished website font before the Phase 2 site ships (DRC-20).
