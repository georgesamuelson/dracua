# Dracua Owner-Only Launch Copy Sheet (`#22`)

> **Owner-only publishing:** Agents never post publicly. George Samuelson reviews, edits, and posts every
> message, video description, and release note himself.
>
> **Copy locks enforced across every draft below:** US English, Oxford comma everywhere, verified facts
> only, lowercase `georgesamuelson.com`, zero hashtags, zero release dates, zero "stay tuned", zero
> "like", zero "comment", zero "share", zero "Recorded with Screenmail", and zero names of competing
> computer-use drivers.

---

## 1. X Post Drafts (Owner-Posted Only)

### Draft X-1: General Project Introduction (Verified Tier 1 and macOS 27.2.1 Tier 2 State)

> Built dracua from scratch in Blood 0.0.26: a model-agnostic, background-first desktop driver for AI agents.
>
> - 4-rung ladder: accessibility actions, per-process background events, isolated browser CDP, and one-shot
>   foreground input only with explicit approval
> - Hard `background_only` wall enforced by a local `0600` Unix-socket daemon
> - Honest outcomes (`confirmed`, `refused`, `partial`, `unverifiable`, and `suspected_noop`) backed by fresh
>   reads instead of echoed values
> - 3 compact MCP tools under 18 KB and a pure C11 embedding ABI
> - 468 Tier 1 Blood tests, 42 Swift tests, 17 blocking gate rows, and zero third-party dependencies
> - Verified live on macOS 27.2.1 for TextEdit, Calculator, Finder inspect, Outlook (partial), isolated Chrome CDP,
>   and Dracua.app idle footprint (Windows, Linux, and untested macOS rows stay Untested)
>
> Interactive 3D playground: https://georgesamuelson.github.io/dracua/
> Source (MIT): https://github.com/georgesamuelson/dracua
> More: georgesamuelson.com

### Draft X-2: M1 Short (`DRC-37` — Tier 2 TextEdit Run Verified on macOS 27.2.1)

> Most desktop agents hijack your cursor, take full screenshots, and guess whether a click worked.
>
> Dracua drives a disposable macOS app in the background while your active window stays untouched, refuses
> foreground focus theft by default, and reports `suspected_noop` when two fresh reads show zero change.
>
> Written in Blood 0.0.26. MIT licensed.
>
> https://github.com/georgesamuelson/dracua
> georgesamuelson.com

### Draft X-3: M2 Wide + Interactive Site (`DRC-38`)

> Three MCP tools under 18 KB, short text snapshots first, an isolated browser DevTools profile with no
> signed-in cookies, and a static 3D playground that replays schema-valid contract fixtures right in your
> browser.
>
> Try the 4-rung ladder and policy wall yourself: https://georgesamuelson.github.io/dracua/
> Repo: https://github.com/georgesamuelson/dracua
> georgesamuelson.com

### Draft X-4: M3 Multi-Session & Redaction (`DRC-39`)

> Two labeled agent sessions on one machine, separate app allowlists, a single live-cursor lock, and
> in-memory secret redaction before any trajectory JSONL line ever reaches disk.
>
> Written in Blood 0.0.26 with pure C11 headers and a single zero-dependency gate.
>
> https://github.com/georgesamuelson/dracua
> georgesamuelson.com

### Draft X-5: M4 `Dracua.app` (`DRC-40` — Post Only After Signed & Notarized `v1.0.0`)

> `Dracua.app` puts the local Blood daemon behind one signed macOS menu-bar host.
>
> One persistent permission identity, live single-window peek-in with secret masks, screen-share-private
> one-shot approval prompts, instant human takeover, read-only trajectory replay, and one global panic
> hotkey that stops every session at once.
>
> https://github.com/georgesamuelson/dracua
> georgesamuelson.com

---

## 2. YouTube Descriptions (Owner-Posted Only)

### YouTube M2 Description (Phase 2 Agent-Ready + Site)

```text
Dracua is a model-agnostic, background-first desktop control driver for AI agents, written in Blood 0.0.26
and released under the MIT License.

In this walkthrough:
0:00 Three MCP tools under 18 KB
0:15 Read-only setup and doctor probes (zero surprise permission prompts)
0:40 Text-first snapshots, single-use view tokens, and background accessibility actions
1:15 Isolated Chrome DevTools (Rung 3 CDP) with in-memory secret redaction
1:50 Interactive 3D 4-rung ladder site (simulated from static contract fixtures)
2:25 Single blocking gate (17 rows, zero third-party packages)

Links:
Interactive 3D showcase: https://georgesamuelson.github.io/dracua/
GitHub repository: https://github.com/georgesamuelson/dracua
Site: georgesamuelson.com
```

### YouTube M4 Description (Phase 4 `Dracua.app` — Hold Until Signed & Notarized `v1.0.0`)

```text
Dracua.app is a thin native macOS menu-bar host for the dracua Blood daemon. All policy checks, single-use
tokens, redaction walls, and schedules stay inside Blood while the signed .app bundle holds one persistent
macOS permission identity.

Chapters:
0:00 Menu-bar host overview
0:20 Signed Developer ID TCC identity and non-prompting doctor probe
0:55 Live single-window peek-in with automatic secret redaction masks
1:35 Human takeover: the user always wins
2:15 Per-app allowlist editor and screen-share-private one-shot approvals
2:55 Labeled schedules and read-only trajectory replay
3:25 Global panic hotkey stopping every session, token, lease, browser, and substrate

Links:
Interactive 3D showcase: https://georgesamuelson.github.io/dracua/
GitHub repository: https://github.com/georgesamuelson/dracua
Site: georgesamuelson.com
```

---

## 3. GitHub Release Notes Templates (Owner-Published Only)

### Pre-Release Template: Phase 3 Foundation (Tier 1 + macOS 27.2.1 Tier 2 Verified)

```markdown
## Summary

Phase 3 workspace foundation for `dracua`, written in Blood `0.0.26` under the MIT License.

### Verified in this build (Tier 1 deterministic suite and 2026-12-30 macOS 27.2.1 Tier 2)

- **8 Blood packages:** `dracua.core` (`caps: []`), `dracua.daemon`, `dracua.mcp`, `dracua.cli`,
  `dracua.cabi`, `dracua.macos`, `dracua.windows`, and `dracua.linux`.
- **Contract & MCP:** `contract/schema.json` `0.2.0-draft` (protocol `1`, `50` `$defs`, `21` valid and `24`
  invalid fixtures), plus `3` compact stdio MCP tools (`apps`, `browser`, and `computer`) currently at
  `16,316` bytes under the `18 KB` `tools/list` budget (`15,571` bytes during the measured `2026-12-30`
  cold-boot run).
- **Daemon & isolation:** concurrent `std.sys.Poll` local Unix-socket (`0600`) daemon with inode-verified
  `flock` lockfile, isolated Chrome CDP lifecycle, in-memory redacted JSONL trajectories with offline
  replay, and `SubstrateManager` WAL lease journal enforcing George's Option 3 `guest_hid` ruling.
- **Native ABIs & C11 embedding:** macOS ABI `v4` (`12` symbols, `547` ASan/UBSan checks), Windows ABI `v1`
  (`12` symbols, `329` C11 checks + `123` C++17 worker checks), Linux ABI `v1` (`14` symbols, `142` C11
  checks + `171` POSIX mock checks), and `include/dracua_abi.h` C embedding ABI `v1` (`7` symbols, staticlib
  and cdylib smoke verified).
- **Single gate:** `468` Tier 1 Blood tests, `42` Swift tests, `17` blocking gate rows (`FAILS: 0`), and
  `91` selftest cases (`0` wrong).
- **Verified macOS `27.2.1` (`26B131`) Tier 2 runs (`2026-12-30`):** background `TextEdit`, `Calculator`,
  `Finder` inspect, `Outlook` (partial), isolated Chrome CDP, `dracua mcp` cold boot (`9.0 ms` median with the
  `15,571`-byte measured schema), and `Dracua.app` idle footprint (`40.2 MB` combined RSS at `0.0%` CPU),
  all with `0` focus steals (full details in `docs/action-support.md`).

### Honest verification limits

- Live macOS `27.2.1` Tier 2 runs are verified only for the `2026-12-30` rows in `docs/action-support.md`
  (`TextEdit`, `Calculator`, `Finder` inspect, `Outlook` (partial), isolated Chrome CDP, and `Dracua.app` idle
  footprint). Untested macOS rows (`Notes`, `Mail`, `Safari`, `System Settings`, Electron, Catalyst,
  Rung 2, Rung 4, mid-flight window move, and human takeover interruption), Windows rows, and real Linux
  runtime runs remain `Untested` (with unimplemented live Linux paths failing closed as `Not implemented`).

### Links

- Interactive 3D showcase: https://georgesamuelson.github.io/dracua/
- Site: georgesamuelson.com
```

### Release Template: `v1.0.0` `Dracua.app` (Fill `[PENDING VERIFICATION]` Slots Before Publishing)

```markdown
## Summary

First signed and notarized release of `Dracua.app` alongside the `dracua` Blood daemon, stdio MCP server,
CLI, and pure C11 embedding ABI.

### Highlights

- **Signed macOS menu-bar host (`com.dracua.app`):** persistent Developer ID TCC identity, `LSUIElement`
  status item, and launch-at-login via `SMAppService`.
- **Human controls:** live single-window `SCStream` peek-in with secret redaction masks, screen-share-private
  one-shot approval dialogs, per-app allowlist editing, labeled schedules, read-only trajectory replay, and
  a global panic hotkey.
- **Verified checks:** `[PENDING VERIFICATION: exact Tier 1 test count, gate row count, macOS build number,
  notarization ticket ID, and Tier 2 live stopwatch numbers from docs/action-support.md]`.

### Links

- Interactive 3D showcase: https://georgesamuelson.github.io/dracua/
- Site: georgesamuelson.com
```

---

## 4. Pre-Publish Copy Audit Checklist

Run before George publishes any item above:

- [ ] Every metric matches the latest `./scripts/check.sh` and `docs/action-support.md` output verbatim.
- [ ] Zero `[PENDING VERIFICATION]` placeholders remain in any published text.
- [ ] Zero hashtags (`#`), zero release dates, and zero "stay tuned", "like", "comment", or "share" prompts.
- [ ] Zero "Recorded with Screenmail" mentions and zero competing computer-use driver names.
- [ ] US English, Oxford commas, and lowercase `georgesamuelson.com` verified across every line.
