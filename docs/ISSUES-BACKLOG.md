# Issue backlog

Each entry becomes one GitHub issue with the same title. Once it is filed, add its number after the ID here,
and close it with the PR that finishes it. Titles, labels, and "done when" lists are ready to paste.

```bash
gh issue create --repo georgesamuelson/dracua --title "<title>" --label "<label>,<label>" --body "<the rest of the entry>"
```

Create the labels first (`docs/GITHUB-SETUP.md`, step 5). File in order, so dependencies have numbers.
Every issue also needs `./scripts/check.sh` to print `FAILS: 0`.

## Phase 1: core driver (macOS)

### DRC-01 Pin Blood 0.0.26 and build the five workspace members

- **Labels:** `phase-1`
- **Depends on:** nothing
- **State:** built 2026-12-29
- **Done when:**
  - [x] `workspace.blood` pins `0.0.26`, and `.blood-version` matches.
  - [x] `ffi/macos`, `core`, `daemon`, `mcp`, and `cli` compile, and each has a passing test.
  - [x] Rows G0, G1, G2, and BLOOD-TESTS pass.

### DRC-02 Add governance files and scrub the starter

- **Labels:** `phase-1`, `docs`
- **Depends on:** nothing
- **State:** built 2026-12-29 (pending George's review of `ORIGIN.md` before the first public push)
- **Done when:**
  - [x] Every file row X5 requires is present.
  - [x] Row X6 finds no retired owner and no banned name.
  - [x] `.gitignore` covers environment files, developer variable files, and private keys.
  - [ ] George has read `ORIGIN.md` and agrees with it.

### DRC-03 Build the single check gate and prove it can fail

- **Labels:** `phase-1`
- **Depends on:** DRC-02
- **State:** built 2026-12-29
- **Done when:**
  - [x] `./scripts/check.sh` prints one row per check and `FAILS: N`, and exits 0 only at zero.
  - [x] `scripts/gate/selftest.sh` catches at least one bad input for every helper, including G3 (37 cases, 0 wrong).
  - [x] No helper needs an npm package.

### DRC-04 Write contract 0.2.0-draft with fixtures and its checker

- **Labels:** `phase-1`
- **Depends on:** DRC-01, DRC-03
- **State:** built 2026-12-29
- **Done when:**
  - [x] The schema has the canonical `$id`, version `0.2.0-draft`, protocol 1, and all 38 definitions.
  - [x] `confirmed` without trustworthy, changed evidence is invalid. So is any other outcome without an
    escalation hint.
  - [x] 8 valid fixtures pass, and 8 invalid fixtures fail for their stated reason only.
  - [x] The zero-dependency checker rejects any schema keyword it does not implement.

### DRC-05 Define PlatformBackend and session manifests in the core

- **Labels:** `phase-1`
- **Depends on:** DRC-04
- **Done when:**
  - [ ] Services exist for accessibility, windows, input, capture, display, and browser, with no OS type.
  - [ ] A fake backend runs in tests.
  - [ ] `dracua.core` has `caps: []`, no `ffi:` block, and no host service in `needs`.

### DRC-06 Read a window's accessibility tree through the macOS shim

- **Labels:** `phase-1`
- **Depends on:** DRC-05
- **Done when:**
  - [ ] Attributes are read in one call per element, with a 0.25-second message timeout.
  - [ ] Node, depth, time, and character limits work, and a partial tree says why.
  - [ ] Password fields come back redacted, and closed menus are never opened.
  - [ ] Row G2 passes with the new symbols.

### DRC-07 Send background keyboard and mouse events on macOS

- **Labels:** `phase-1`
- **Depends on:** DRC-06
- **Done when:**
  - [ ] Symbols resolve at startup, and a missing one turns into `background_unavailable`.
  - [ ] Any private call is backed by this project's own probe, saved as evidence.
  - [ ] Coordinate tests cover Retina, mixed scales, and displays with negative origins.
  - [ ] No fixed sleep appears in the path.

### DRC-08 Capture one window with ScreenCaptureKit

- **Labels:** `phase-1`
- **Depends on:** DRC-06
- **Done when:**
  - [ ] A window image arrives at a 1280-pixel long edge as JPEG, with exact pixel ratios.
  - [ ] Every request settles once, including on timeout and display sleep.
  - [ ] An older capture token is refused after a newer capture or a window move.

### DRC-09 Sign local builds and report permissions in doctor

- **Labels:** `phase-1`
- **Depends on:** DRC-06
- **Done when:**
  - [ ] Two builds in a row have the same designated requirement, and a `cdhash` one fails the build.
  - [ ] `dracua doctor` reports accessibility scope, Screen Recording, direct capture, and signing.
  - [ ] `doctor` never raises a prompt.
  - [ ] The README explains the one-time certificate.

### DRC-10 Enforce session policy in the core

- **Labels:** `phase-1`
- **Depends on:** DRC-05
- **Done when:**
  - [ ] Tests cover the allowlist, denylist, rate limit, idle limit, rung ceiling, and caller token.
  - [ ] An empty allowlist refuses everything.
  - [ ] No request can turn off `background_only`.

### DRC-11 Make view and capture tokens single-use, with a live window check

- **Labels:** `phase-1`
- **Depends on:** DRC-10
- **Done when:**
  - [ ] A second use is refused, and so is another session's token.
  - [ ] A moved, resized, or replaced window is refused before anything is sent.
  - [ ] A changed tree gives `stale_element_token`, never a guess at a similar element.

### DRC-12 Run the action ladder and return honest outcomes

- **Labels:** `phase-1`
- **Depends on:** DRC-07, DRC-10, DRC-11
- **Done when:**
  - [ ] All five outcomes are tested with a fake backend.
  - [ ] An echo-risk surface never yields `confirmed` from its own value.
  - [ ] Two stable equal reads are needed for `suspected_noop`.
  - [ ] A person taking over stops the action, and their app is not switched.

### DRC-13 Prove the core rules with seeded tests

- **Labels:** `phase-1`
- **Depends on:** DRC-12
- **Done when:**
  - [ ] `std.Tape` tests cover token reuse, ladder choice, and coordinate round trips.
  - [ ] `std.tasks.Tasks.Deterministic` tests show at most one live cursor owner per display.
  - [ ] No test touches the live desktop.

### DRC-14 Ship the Phase 1 commands

- **Labels:** `phase-1`
- **Depends on:** DRC-08, DRC-09, DRC-13
- **Done when:**
  - [ ] `doctor`, `inspect`, `act`, `capture`, `ps`, `version`, and `help` work.
  - [ ] Output is JSON that matches the contract, and exit statuses match `SPEC.md`.
  - [ ] `--session` fills in `session_label`, and a mismatch is refused.
  - [ ] A secret can come in on standard input, and never as an argument.

### DRC-15 Try dracua on one real TextEdit window

- **Labels:** `phase-1`
- **Depends on:** DRC-14
- **Done when:**
  - [ ] George has said when to run it.
  - [ ] One disposable TextEdit window is used, with `background_only: true`.
  - [ ] `docs/action-support.md` has measured rows with dates, and section 2 of the research has real times.

## Phase 2: agent-ready

### DRC-16 Serve apps, browser, and computer over MCP

- **Labels:** `phase-2`
- **Depends on:** DRC-14
- **Done when:**
  - [ ] An MCP client can connect over stdio, list three tools, and call each one.
  - [ ] The tool list is under 18 KB, with flattened schemas that match the contract.
  - [ ] `skill://dracua/SKILL.md` is served, and `dracua call` takes the same JSON.

### DRC-17 Add the browser channel with isolated profiles

- **Labels:** `phase-2`
- **Depends on:** DRC-16
- **Done when:**
  - [ ] An isolated browser opens, navigates, reads, clicks, types, and closes.
  - [ ] A signed-in profile is refused without a live grant.
  - [ ] Tests use a local page only.

### DRC-18 Add batches, bounded scripts, and event-driven waits

- **Labels:** `phase-2`
- **Depends on:** DRC-12, DRC-16
- **Done when:**
  - [ ] A stopped batch reports each step and the failed index.
  - [ ] A script stops at its call, loop, time, and size limits.
  - [ ] Waits end on a state or a deadline.

### DRC-19 Add dracua setup

- **Labels:** `phase-2`
- **Depends on:** DRC-16
- **Done when:**
  - [ ] It prints the change by default and writes only when told to.
  - [ ] It backs up a file before changing it, and running it twice changes nothing.
  - [ ] Tests use a temporary home folder.

### DRC-20 Start the interactive site

- **Labels:** `phase-2`, `github-pages`
- **Depends on:** DRC-02
- **Done when:**
  - [ ] `site/` matches the style lock in `docs/RESEARCH-SYNTHESIS.md`, section 6.
  - [ ] The Pages workflow uses pinned actions and the smallest permissions.
  - [ ] George has picked the website font.

### DRC-21 Build the ladder, token, and contract demos

- **Labels:** `phase-2`, `github-pages`
- **Depends on:** DRC-04, DRC-20
- **Done when:**
  - [ ] Demos replay contract fixtures and carry the simulation label.
  - [ ] They work by keyboard, and the text reads with JavaScript off.
  - [ ] They show a `background_only` refusal and a stale token.

### DRC-22 Sync site content and add the S1 check

- **Labels:** `phase-2`, `github-pages`
- **Depends on:** DRC-20, DRC-21
- **Done when:**
  - [ ] The schema, fixtures, and phase status are copied by a script, and drift fails the check.
  - [ ] S1 covers links, outside requests, colors, fonts, one `h1`, and reduced motion.
  - [ ] The self-test breaks each S1 rule once.

### DRC-23 Release v0.2.0

- **Labels:** `phase-2`, `docs`
- **Depends on:** DRC-16, DRC-17, DRC-18, DRC-19, DRC-22
- **Done when:**
  - [ ] A clean checkout reaches its first MCP call by following the README alone.
  - [ ] The site is live and linked from the repo.
  - [ ] Release notes say what works and what does not.

## Phase 3: many sessions and more systems

### DRC-24 Run many labeled sessions with one live cursor owner

- **Labels:** `phase-3`
- **Depends on:** DRC-10, DRC-16
- **Done when:**
  - [ ] Sessions run side by side over a socket only the owner can open.
  - [ ] A second live session is refused with `live_cursor_locked`.
  - [ ] A crash or restart leaves nothing behind, or `doctor` reports it.

### DRC-25 Record sessions with secrets redacted in memory

- **Labels:** `phase-3`
- **Depends on:** DRC-24
- **Done when:**
  - [ ] A test that searches every written byte never finds the secret.
  - [ ] A redaction error writes nothing.
  - [ ] Images are off by default, and replay tests pass.

### DRC-26 Run headless and over a private network

- **Labels:** `phase-3`
- **Depends on:** DRC-24
- **Done when:**
  - [ ] A virtual display session starts, works, and is confirmed gone afterward.
  - [ ] The same requests work through SSH.
  - [ ] Nothing listens on a public address.

### DRC-27 Export a versioned C ABI and prove one binding

- **Labels:** `phase-3`
- **Depends on:** DRC-04, DRC-24
- **Done when:**
  - [ ] `dracua_abi.h` is generated, and drift from the contract fails the check.
  - [ ] A C program and one other language send a request and read the reply.

### DRC-28 Add the Windows backend

- **Labels:** `phase-3`
- **Depends on:** DRC-05, DRC-27
- **Done when:**
  - [ ] Element reads use one cached request per window, and every call has a time limit.
  - [ ] Mixed display scales are tested, and elevated windows are refused.
  - [ ] Tier 1 passes on Windows, and one real result is in `docs/action-support.md`.

### DRC-29 Add the Linux backend

- **Labels:** `phase-3`
- **Depends on:** DRC-05, DRC-27
- **Done when:**
  - [ ] Element reads work on X11, and an action's own success reply is never trusted alone.
  - [ ] An Xvfb session passes in CI.
  - [ ] Wayland asks for portal approval, and its limits are written down.

### DRC-30 Release v0.3.0

- **Labels:** `phase-3`, `docs`
- **Depends on:** DRC-24, DRC-25, DRC-26, DRC-27, DRC-28, DRC-29
- **Done when:**
  - [ ] Tier 1 passes on macOS, Windows, and Linux in CI.
  - [ ] The support tables have measured rows for all three.

## Phase 4: Dracua.app

### DRC-31 Build the menu-bar app on the daemon socket

- **Labels:** `phase-4`
- **Depends on:** DRC-24
- **Done when:**
  - [ ] It lists sessions and daemon health, and reconnects after a restart.
  - [ ] It contains no automation logic.
  - [ ] Tests run against a fake daemon.

### DRC-32 Make Dracua.app the one holder of macOS permissions

- **Labels:** `phase-4`
- **Depends on:** DRC-09, DRC-31
- **Done when:**
  - [ ] A person grants each permission once, and it survives an update.
  - [ ] App-by-app accessibility is explained, and missing apps are listed.

### DRC-33 Add live view, takeover, and app limits

- **Labels:** `phase-4`
- **Depends on:** DRC-31
- **Done when:**
  - [ ] A person can watch a session, take over, and hand it back.
  - [ ] Changing an allowlist takes effect on the next step.

### DRC-34 Add schedules, replay, and panic stop

- **Labels:** `phase-4`
- **Depends on:** DRC-25, DRC-31
- **Done when:**
  - [ ] Panic stop ends every action and cancels every token at once.
  - [ ] A schedule runs under a labeled session with its own manifest.

### DRC-35 Release v1.0.0

- **Labels:** `phase-4`, `docs`
- **Depends on:** DRC-32, DRC-33, DRC-34
- **Done when:**
  - [ ] The app is signed with a Developer ID and notarized.
  - [ ] It installs and runs on a Mac that has never had dracua.

## Promo

George posts everything. Rules are in `docs/RESEARCH-SYNTHESIS.md`, section 7. Media stays out of this repo.

### DRC-36 Build the promo kit

- **Labels:** `promo`, `docs`
- **Depends on:** DRC-02
- **Done when:**
  - [ ] Question card, wide and tall endings, and a thumbnail layout match the style lock.
  - [ ] George has approved a sample.

### DRC-37 Make the Phase 1 short

- **Labels:** `promo`, `phase-1`
- **Depends on:** DRC-15, DRC-36
- **Done when:**
  - [ ] It shows a real background action, a refusal, and a confirmed result.
  - [ ] Words, privacy, sound, and edges were checked by someone other than the maker.
  - [ ] George has the final cut and the post draft.

### DRC-38 Make the Phase 2 video and site launch posts

- **Labels:** `promo`, `phase-2`, `github-pages`
- **Depends on:** DRC-23, DRC-36
- **Done when:**
  - [ ] A wide video and a vertical short show a real agent using dracua.
  - [ ] The same four checks passed, and George has the final cut and drafts.

### DRC-39 Make the Phase 3 short

- **Labels:** `promo`, `phase-3`
- **Depends on:** DRC-30, DRC-36
- **Done when:**
  - [ ] It shows two labeled sessions, the cursor lock, and a redacted recording.
  - [ ] The same four checks passed, and George has the final cut and draft.

### DRC-40 Make the Dracua.app launch video

- **Labels:** `promo`, `phase-4`
- **Depends on:** DRC-35, DRC-36
- **Done when:**
  - [ ] A wide video and shorts show the shipped app, with real footage only.
  - [ ] The same four checks passed, and George has the final cut and drafts.

## Blood ecosystem

### DRC-41 Set the repo description, website, and topics

- **Labels:** `ecosystem`
- **Depends on:** the first push
- **Done when:**
  - [ ] The eight topics in `docs/GITHUB-SETUP.md` are set, and a readback matches.

### DRC-42 Get listed on awesome-blood

- **Labels:** `ecosystem`
- **Depends on:** DRC-41
- **Done when:**
  - [ ] Its contribution rules were read and followed, and George approved any PR text.
  - [ ] The listing link is in `docs/DECISIONS.tsv`.

### DRC-43 Check the blood.so entry

- **Labels:** `ecosystem`
- **Depends on:** DRC-41
- **Done when:**
  - [ ] Name, license, and toolchain are right, and the link is in `docs/DECISIONS.tsv`.

### DRC-44 Check the build-on-blood/blood-agents entry

- **Labels:** `ecosystem`
- **Depends on:** DRC-41
- **Done when:**
  - [ ] License and toolchain pass its checks, the name collides with nothing, and the link is in
    `docs/DECISIONS.tsv`.

### DRC-45 Audit the public repo for indexing

- **Labels:** `ecosystem`, `docs`
- **Depends on:** DRC-42, DRC-43, DRC-44
- **Done when:**
  - [ ] A fresh clone passes `./scripts/check.sh`.
  - [ ] The README matches what works today, and every link opens.
