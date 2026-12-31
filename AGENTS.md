# Dracua: guide for every agent

## The project

Dracua is George Samuelson's own model-agnostic computer-use driver, written in Blood: a command line, a
local daemon, a stdio MCP server, a versioned C ABI, and later a macOS menu-bar app. The repository,
binary, daemon, MCP server, and Blood namespace are all `dracua`. The Phase 4 app is `Dracua`
(`Dracua.app`).

- Living spec and phases: `SPEC.md`. Decision log: `docs/DECISIONS.tsv`, with a row per decision or unit.
- Architecture: `docs/dracua_blueprint.md`. Research: `docs/RESEARCH-SYNTHESIS.md`.
- Launch backlog and issue mirror: `docs/ISSUES-BACKLOG.md`. GitHub setup: `docs/GITHUB-SETUP.md`.
- What each app and OS really does: `docs/action-support.md`. Where the code came from: `ORIGIN.md`.
- Detailed rules load by file type: `.agents/rules/blood-idioms.md`, `.agents/rules/macos-ffi.md`, and
  `.agents/rules/mcp-contract.md`.

## Clean room (George, 12/29)

Dracua is George's own version, written from scratch.

- Never open another computer-use driver's source code. Work only from this repo, its specs, public
  vendor documentation, and your own tests.
- Never name another computer-use driver, or its files, functions, settings, tools, or issue numbers, in
  code, comments, commits, or docs. Say what kind of thing it is, such as "screenshot-first drivers with
  60 or more tools". Row X6 of the check catches the known names. It cannot catch everything, so read
  your own diff.
- If you are not sure whether something counts, stop and ask in one HALT line.

## The working standard (same as every George repo)

- **Work in a copy:** new worktrees go in `~/.t3/worktrees/dracua/<name>`. Stay inside the folder you
  were given.
- **Branch names say who did the work:** `claude/`, `codex/`, `pi/`, `opencode/`, `antigravity/`, or
  `dsh/`. Rename a T3-named branch to your prefix before the first commit.
- **Workers push a branch only. Ace opens every PR**, ready and never a draft, with `georgesamuelson` as
  reviewer. Never push `main`, never force-push, never skip a hook, and never merge.
- **A branch updates from `main` by rebase**, never by a merge commit.
- **One ask per PR**, about 1,000 added lines at most. Open the PR body with "Does it work on George's Mac
  today?" and the evidence.
- **One review by a model family that did not build it.** Only data loss, a leak, broken core behavior, or
  a made-up fact earns a fix round. Everything else becomes an issue.
- **At most 3 review-and-fix rounds**, then one final check with no fixes. If the same problem fails
  twice, stop patching and plan a different approach.
- **Every commit keeps its model credit line** (`Co-Authored-By`).
- **HALT is narrow:** a step that is George's alone, or a delete or overwrite the brief does not allow.
  Write one line, `HALT: what / from whom / item`, and keep working on everything else.
- **A blocked step stays blocked.** If a hook or guard stops a step, report the exact message, and do not
  do the same thing another way. Unrelated work goes on.
- **Tasks are GitHub issues**, one per item, opened the same day. Close each one with the PR that
  finishes it.
- **When the same mistake happens twice**, the fix PR adds an automatic check, logs an issue labeled
  `repeat-mistake`, and carries a `REPEAT-MISTAKE:` line in its plan.
- **Resume files** (`.session-resume/`) stay current and are never committed.
- **Writing:** plain names first, with codes in brackets after. US English and the Oxford comma
  everywhere, except inside quotes.

## Blood 0.0.26

Blood is pre-alpha and changes between releases. Do not guess from Rust or Zig. Read `blood guide <topic>`
and the skill that ships with the toolchain at `~/.blood/toolchains/v0.0.26/share/skill/`.

- **The pin:** `toolchain: "0.0.26"` in `workspace.blood` is the one the compiler enforces. It is
  root-only; a member `package.blood` that sets `toolchain` is refused. `.blood-version` mirrors it for
  people and directories, and the compiler never reads it. `Workspace` has no `name` field.
- **Members:** `ffi/macos` (`dracua.macos`), `packages/core` (`dracua.core`), `packages/daemon`
  (`dracua.daemon`), `packages/mcp` (`dracua.mcp`), and `packages/cli` (`dracua.cli`). Blood only finds
  code and tests inside a member. `tests/` holds no Blood code until it has a `package.blood`.
- **Syntax that trips people:** no `import`, no `String` (use `str`), no `let mut`, no `/* */`, and no
  `self` in traits. Use dot paths, never `::`. A pattern `{ NAME }` always binds; write `{ NAME: NAME }`
  to match a constant.
- **What `caps` does:** it limits which host services a package may provide, and a package cannot depend
  on one that needs more than its own `caps`. It does not stop a function from asking for a service with
  `needs`, and it does not stop a package from declaring its own `ffi:` block. So `dracua.core` stays pure
  because it has `caps: []`, no `ffi:` block, and no host service in any `needs`. Check all three.
- **FFI lives only in `ffi/macos`.** Every path stays inside that package. A consumer lists
  `Dep { name: "dracua.macos", allow_ffi: true }` and provides `dracua.macos.Native` in `main` or a test.
- **Test layers, by full path:** `std.sys.Clock.Test`, `std.sys.Clock.Fixed`, `std.sys.MemFs`,
  `std.sys.Stdio.Capture`, and `std.tasks.Tasks.Deterministic`. `std.Tape` is not a layer; it is a test
  parameter: `test "name" (seed: u64, mut t: std.Tape) { ... }`.
- **The loop:** `blood test` while you work, then `blood --json check`, `blood lint`, and
  `./scripts/check.sh`. `blood test` can skip code no test reaches, such as `main`. There is no
  `blood fmt` in this version.

## The contract

`contract/schema.json` is the single source of truth for daemon RPC, the three MCP tools (`apps`,
`browser`, and `computer`), the C ABI, and SDK bindings. Change the schema and its fixtures first, then
the code. No package may add a field the schema does not have.

## Driver rules that never bend

- **The 4-rung ladder:** (1) background accessibility action, (2) background event to one process,
  (3) browser DevTools channel with an isolated profile, (4) one foreground action. Try them in the order
  the app supports; skip a rung known not to work there.
- **`background_only` is a hard wall.** It is on by default, the daemon enforces it, and no request field
  loosens it. Rung 4 needs a one-shot grant that dies after one action. There is no automatic foreground
  retry.
- **Honest outcomes:** `confirmed` only after a fresh, trustworthy read shows the change. Otherwise
  `unverifiable`, `suspected_noop`, `partial`, or `refused`, each with an `escalation` hint. A value that
  an app merely echoes back proves nothing.
- **Deny by default:** every session has a label, a caller token, and an app allowlist. The label is a
  name, never a permission. A signed-in browser profile needs its own grant.
- **Single-use tokens:** one `view_id` or `capture_id` feeds one call. Before every step of a batch or
  script, check the window's identity, bounds, and policy again.
- **The user wins.** If a person takes over during an action, stop and report `user_interference`. Never
  switch their app back.
- **No fixed sleeps.** Wait on a state, with a deadline.
- **Redact in memory** before any log, recording, or error reaches disk.
- **Listen locally only:** a Unix socket or loopback. Remote use goes through SSH or a private network.

## Testing on a real Mac

- Agents run Tier 1 only: deterministic tests with fake layers. They never touch the live desktop, steal
  focus, or raise a permission prompt.
- Tier 2 is one disposable window of one allowlisted app with `background_only: true`, and only when the
  task says so. Never use the editor, terminal, or browser George is working in.
- Log every verified quirk in `docs/action-support.md` the same day, with the date and OS build. Write
  "Untested" for anything dracua itself has not run.

## Secrets

- No secrets in the repo, ever. Row X2 refuses secret-shaped file names without opening them, then scans
  the rest for credential-shaped strings.
- Never read a file with token, secret, key, or credential in its name, any `.env` or `.dev.vars` file, or
  the SSH and AWS folders. If a task needs a credential, ask George.

## The check

`./scripts/check.sh` is the one gate. A change is done only when it prints `FAILS: 0`.

| Row | Proves |
|---|---|
| G0-PIN | Blood 0.0.26 is pinned in both places and installed |
| G1-BLOOD-CHECK | `blood --json check` is clean |
| G2-FFI-MACOS | The macOS shim compiles, its header is pure C11, ABI names agree, and sanitizer checks pass |
| G2-FFI-WINDOWS | The Windows header is pure C11, the portable core and C++17 worker compile, ABI names agree, and sanitizer checks pass |
| G2-FFI-LINUX | The Linux header is pure C11, the portable core compiles, ABI names agree, and sanitizer plus POSIX mock checks pass |
| G3-SCHEMA | The contract is well formed and its fixtures pass or fail as stated |
| G3-MCP-SCHEMA | The three flattened MCP tool schemas match `contract/schema.json` and stay within the 18 KB `tools/list` budget |
| G4-CABI | `include/dracua_abi.h` is pure C11, staticlib and cdylib exports agree, and the C11 smoke test passes |
| G4-APP-BUNDLE | `apps/Dracua` has no outside dependency or automation code, its Swift tests pass, and a temporary signed bundle verifies |
| BLOOD-TESTS | `blood test` passed, with at least one test |
| X1-LICENSES | MIT at the root, and only local or permissive dependencies |
| X2-KEYS | No secret-shaped name or string |
| X3-US-ENGLISH | US spelling |
| X4-OXFORD | Serial commas in prose |
| X5-HYGIENE | Required files, sizes, and no stray artifacts |
| X6-STALE-REFS | No retired owner or banned name, and a canonical schema `$id` |
| S1-SITE | Runs only once `site/` exists |

`scripts/gate/selftest.sh` proves the gate can fail: it breaks a temporary copy one way at a time. Run it
after any change to the gate.

Every bug fix starts with a failing test, saved under `docs/evidence/red/`, and then the fix.

## Never

- Loosen a test or a check to make it pass. A check that is wrong goes to George with the reason.
- Stop or kill a process you did not start.
- Commit `.blood/`, recordings, trajectories, screenshots, or videos. Media goes only in `site/assets/`.
- Post anything publicly. George posts everything himself.
- Recolor, redraw, or stretch George's wolf, or ship his draft font file.
- Gate default local agent session starts (`dracua start`) behind manual GUI typing or manual token
  copy-paste on macOS, Windows, or Linux. Default local same-user CLI and MCP `start` stays zero-friction
  (`--require-human-start` is strictly opt-in), while hard safety walls (`background_only: true`, hard
  denylist, per-session token isolation, operator-only `shutdown`, and live Stop and Panic Kill Switch)
  stay enforced.
