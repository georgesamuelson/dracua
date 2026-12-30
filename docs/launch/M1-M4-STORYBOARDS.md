# Dracua Milestone Video Storyboards: M1 through M4 (`#22`)

> **Production locks:** Every cut obeys [docs/launch/PROMO-KIT.md](PROMO-KIT.md): locked v3 palette
> (`#0A0A0C`, `#171418`, `#F4E9D4`, `#D40828`, `#E0263F`, zero pure white), zero music, zero flashing,
> 4 to 6 s shot cadence, zoomed proof crops (never a whole cluttered desktop), sound-off readability,
> mutual exclusion between big phrases and captions, zero "Recorded with Screenmail" overlays, zero
> competing driver names, and **zero faked footage**. George approves the sample cut and posts everything
> himself.

## Shared Beat Rules

- **Open on the punch:** No greeting, no channel intro, and no slow ramp. Frame 1 is the hook.
- **Big phrase vs. caption mutual exclusion:** When a big phrase (`League Gothic`, uppercase, max 2 words)
  slams on screen (~0.9 to 1.1 s), captions hide completely. Finish the spoken setup sentence in captions
  first so a sound-off viewer reads every sentence in order without losing meaning.
- **Tall safe zone (`1080x1920`):** Keep visuals and text out of the top `8%` (`0–154 px`), bottom `26%`
  (`1,421–1,920 px`), and lower-right `15%`. Place captions strictly at `y = 1,300–1,395 px`.
- **Wide safe zone (`1920x1080`):** Captions near bottom (`y = 920–1,005 px`) or beside George's round
  red-ringed camera frame; never over his face or over terminal proof text.

---

## M1 (`DRC-37`): Phase 1 Core Driver — Vertical Short (`1080x1920`, ~27 s)

- **Hard prerequisite:** `#2` / `DRC-15` live disposable TextEdit Tier 2 run explicitly authorized by
  George. **Hold all live shots until that real run exists; never stage or fake footage.**
- **Big hits budget:** 2 `Trailer hit.wav` hits (Beat 1 and Beat 2) + `Wolf - quick growl.wav` at ending.

| Beat | Time | Visual (Zoomed Proof) | Spoken / Caption Line (`Inter Bold`, 76 px) | Big Phrase (`League Gothic`, exclusive) | Audio / Motion |
|---|---|---|---|---|---|
| 1 | `0.0–4.5 s` | Split close-up: untouched active window in front + disposable TextEdit behind receiving a real `ax_press`; JSON line zooms on `"activation_detected": false` | "Your AI agent clicks behind your active window without touching your cursor." -> *(captions hide)* | `CONFIRMED.` (`#D40828`, 1.0 s) | `Trailer hit.wav` on `CONFIRMED.`, brief 4-frame shake, slow fade |
| 2 | `4.5–10.5 s` | Terminal crop showing a Rung 4 foreground request against a `background_only: true` session returning `"outcome": "refused"`, `"refusal_code": "background_only_violation"`, exit `2` | "Ask it to steal focus by default, and the daemon blocks it before dispatch." -> *(captions hide)* | `REFUSED.` (`#D40828`, 1.0 s) | `Trailer hit.wav` on `REFUSED.`, slow fade under next voice line |
| 3 | `10.5–16.5 s` | Two-column zoomed JSON comparison: `confirmed` (`ax_diff`, `changed: true`) vs. `suspected_noop` (`stable_samples: 2`, `changed: false`, exit `5`) | "Echoed input proves nothing. Dracua reads fresh state and admits when nothing changed." | *(Captions only; no big phrase)* | Soft thud on split reveal; zero flashing |
| 4 | `16.5–21.5 s` | Tight terminal crop of real `./dracua version` (`Blood 0.0.26`, `protocol=1`, `macos_abi=4`) and MIT `LICENSE` header | "Model-agnostic, written in Blood, and licensed under MIT." -> *(captions hide)* | `IN BLOOD.` (`#F4E9D4` + `#D40828`, 1.0 s) | Soft thud on slam |
| 5 | `21.5–24.5 s` | Plain `#0A0A0C` with lowercase `georgesamuelson.com/dracua` repo pointer text in Aged Bone `#D7C5A4` | "One local daemon. Four rungs. Zero surprise focus theft." | *(Captions only; fade voice before breath)* | Clean voice finish |
| 6 | `24.5–27.05 s` | **Tall B Ending:** `0.75 s` ivory wolf eyes stare (no blink) -> zero-gap slam to `1.80 s` `Tall B - website.png` | *(None)* | *(Approved `Tall B` artwork)* | `Wolf - quick growl.wav` on slam at `25.25 s` |

---

## M2 (`DRC-38`): Phase 2 Agent-Ready + Site — Wide (`1920x1080`, ~3 min) + Vertical Short (`1080x1920`, ~25 s)

- **Hard prerequisite:** `DRC-23` release readiness and synced `site/` (displaying its permanent
  `"Simulated from static contract fixtures"` disclosure clearly on screen).

### M2 Wide Storyboard (`1920x1080`, ~180 s)

- **Big hits budget:** 3 `Trailer hit.wav` hits maximum (Beats 1, 4, and 7) + `Wolf - quick growl.wav` at
  ending.

| Beat | Time | Chapter Lower Third | Visual (Zoomed Proof) | Narrative & On-Screen Copy | Big Phrase (Exclusive) |
|---|---|---|---|---|---|
| 1 | `0:00–0:15` | *(None)* | Cold open: one-line "what is that?" title card (`dracua — Background-first desktop control for AI agents`) over zoomed 3-tool MCP schema metric (`15,493 / 18,000 bytes`) | "Most desktop drivers dump sixty tools and full screenshots into every prompt. Dracua ships three tools under eighteen kilobytes." | `THREE TOOLS.` (Hit 1) |
| 2 | `0:15–0:40` | `01 · READ-ONLY SETUP` | Zoomed terminal running `./dracua setup --json` (one line) and highlighting the clean MCP client JSON block | Show that `setup` and `doctor` change nothing and raise zero OS permission dialogs; show `DRACUA_TOKEN` guidance | *(None — captions only)* |
| 3 | `0:40–1:15` | `02 · TEXT-FIRST SNAPSHOT` | Zoomed `apps` + `computer` snapshot JSON highlighting `"image_bytes": 0` and bounded element list, followed by background `ax_press` returning `confirmed` | Contrast short text element lists against screenshot-first loops; show `view_id` consumed atomically and replaced by `new_view_id` | *(None — captions only)* |
| 4 | `1:15–1:50` | `03 · ISOLATED BROWSER CDP` | Zoomed Rung 3 CDP browser call against an isolated temporary Chrome profile (zero signed-in cookies) showing `dom_diff` and sensitive input masked as `[redacted]` | Explain why isolated profiles protect personal sessions and why signed-in browser profiles require a separate explicit grant | `NO COOKIES.` (Hit 2) |
| 5 | `1:50–2:25` | `04 · INTERACTIVE 3D SITE` | Screen capture of `https://georgesamuelson.github.io/dracua/` with `"Simulated from static contract fixtures"` pill clearly visible; click Rung 1, Rung 4 shield rebound, and Poke takeover | Demonstrate the 4-rung ladder, the crimson `background_only` shield, and schema-valid JSON wire inspector on the live static site | *(None — captions only)* |
| 6 | `2:25–2:48` | `05 · CONTRACT FIRST` | Zoomed `./scripts/check.sh` terminal run ending at `FAILS: 0` across all 16 rows | Show single-gate discipline: Blood `0.0.26` check, pure C11 headers, schema parity, and zero third-party packages | `FAILS: 0.` (Hit 3) |
| 7 | `2:48–2:50` | *(None)* | Wide Question Card: `WHAT SHOULD WE MAKE QUIT NEXT?` (~2.0 s) on `#0A0A0C` | *(Card hold)* | *(Approved question card)* |
| 8 | `2:50–3:00` | *(None)* | **Wide B Ending:** Slow-blink wolf eyes during George's sign-off ("Always remember, I got your back. Once I do, I got it from here.") -> `Wolf - quick growl.wav` (hit at `0.55 s`) -> zero-gap slam to `Wide B - website.png` (~3.0 s) | Spoken sign-off (fade voice before trailing breath) | *(Approved `Wide B` artwork)* |

### M2 Vertical Short (`1080x1920`, ~25 s)

| Beat | Time | Visual | Caption Line | Big Phrase (Exclusive) |
|---|---|---|---|---|
| 1 | `0.0–5.5 s` | Zoomed MCP `tools/list` byte readout (`15,493 bytes`, 3 tools: `apps`, `browser`, `computer`) | "Three MCP tools. Under eighteen kilobytes. Zero bloated tool lists." | `THREE TOOLS.` (Hit 1) |
| 2 | `5.5–12.0 s` | Zoomed `computer` snapshot (`"image_bytes": 0`) + background `ax_press` (`confirmed`) | "Short text snapshots first, so your agent acts in the background without stealing focus." | *(Captions only)* |
| 3 | `12.0–18.5 s` | Zoomed 3D site playground (`Simulated from static contract fixtures` visible) rebounding a Rung 4 click off the crimson shield | "Test the four-rung ladder and policy wall yourself in the browser." | `HARD WALL.` (Hit 2) |
| 4 | `18.5–22.4 s` | Lowercase URL card `georgesamuelson.github.io/dracua` on `#0A0A0C` | "Built in Blood. Open source under MIT." | *(Captions only)* |
| 5 | `22.4–25.0 s` | **Tall B Ending:** `0.75 s` wolf stare + `Wolf - quick growl.wav` + `1.80 s` `Tall B - website.png` | *(None)* | *(Approved `Tall B` artwork)* |

---

## M3 (`DRC-39`): Phase 3 Multi-Session & Redaction — Vertical Short (`1080x1920`, ~27 s)

- **Hard prerequisite:** `DRC-24`, `DRC-25`, and `DRC-30`. **Claim 3-OS CI only if Windows and Linux CI runs
  are actually green at filming time; otherwise show the verified macOS Tier 1 test and sanitizer counts.**
- **Big hits budget:** 2 `Trailer hit.wav` hits + `Wolf - quick growl.wav` at ending.

| Beat | Time | Visual (Zoomed Proof) | Caption Line | Big Phrase (Exclusive) |
|---|---|---|---|---|
| 1 | `0.0–5.5 s` | Zoomed `dracua ps --json` showing two isolated labeled sessions (`alpha` and `beta`) with separate allowlists | "Two agents, one Mac, separate allowlists, and separate caller tokens." | `ISOLATED.` (Hit 1) |
| 2 | `5.5–11.5 s` | Zoomed refusal JSON when session `beta` tries to grab the live cursor held by `alpha`: `"refusal_code": "live_cursor_locked"`, exit `2` | "Only one session holds the live cursor at a time. Everyone else gets refused cleanly." | *(Captions only)* |
| 3 | `11.5–18.5 s` | Split terminal: `--secret-stdin` piped into `dracua act` -> opt-in JSONL trajectory showing `"redacted": true` and `[redacted]` everywhere | "Secrets are scrubbed in memory before a single byte touches disk." -> *(captions hide)* | `REDACTED.` (Hit 2) |
| 4 | `18.5–24.4 s` | Zoomed `./scripts/check.sh` summary showing `398` Tier 1 Blood tests, `16` gate rows, `FAILS: 0` (or live 3-OS CI checkmarks ONLY if green) | "Eight Blood packages, pure C11 headers, and zero third-party dependencies." | *(Captions only)* |
| 5 | `24.4–27.0 s` | **Tall B Ending:** `0.75 s` wolf stare + `Wolf - quick growl.wav` + `1.80 s` `Tall B - website.png` | *(None)* | *(Approved `Tall B` artwork)* |

---

## M4 (`DRC-40`): Phase 4 `Dracua.app` — Wide (`1920x1080`, 3–5 min) + 4 Vertical Shorts (`1080x1920`, 20–30 s)

- **Hard prerequisite:** `DRC-35` signed and notarized `v1.0.0` `Dracua.app` bundle running cleanly on a
  real Mac. **Never film mock UI pretending to be the shipped notarized app.**

### M4 Wide Storyboard (`1920x1080`, ~240 s)

- **Big hits budget:** 3 `Trailer hit.wav` hits maximum (Beats 1, 4, and 7) + `Wolf - quick growl.wav` at
  ending.

| Beat | Time | Chapter Lower Third | Visual (Zoomed Proof) | Narrative Focus | Big Phrase (Exclusive) |
|---|---|---|---|---|---|
| 1 | `0:00–0:20` | *(None)* | Cold open: tight crop of macOS menu bar clicking `Dracua` status icon -> clean obsidian popover listing active sessions, health, and panic button | Introduce `Dracua.app`: one thin native menu-bar host over the local Blood daemon | `ONE HOST.` (Hit 1) |
| 2 | `0:20–0:55` | `01 · SIGNED TCC IDENTITY` | Zoomed `PermissionsController` + `dracua doctor` showing persistent Developer ID signing (`certificate leaf`, never `cdhash`) and zero surprise permission dialogs | Explain why one signed `.app` bundle keeps macOS Accessibility and Screen Recording stable across rebuilds | *(Captions only)* |
| 3 | `0:55–1:35` | `02 · LIVE PEEK-IN` | Zoomed `PeekInController` `SCStream` window showing live background work with a visible `LIVE` badge; secret step triggers automatic in-memory redaction mask | Prove humans can watch background automation live while agents still receive only bounded snapshots | *(Captions only)* |
| 4 | `1:35–2:15` | `03 · THE USER WINS` | George touches the mouse/keyboard -> overlay immediately reports `user_interference`, aborts the step, leaves George's app untouched, and waits for an explicit **Hand back** click | Demonstrate "the user wins" in real time with zero focus-stealing fight-back | `YOU WIN.` (Hit 2) |
| 5 | `2:15–2:55` | `04 · ALLOWLIST & APPROVALS` | Zoomed `AllowlistController` editing `allow_apps`, followed by screen-share-private `ApprovalController` (`Approve once` / `Deny`, 30 s countdown) granting one single-use action | Show deny-by-default rules and why no "always allow foreground" toggle exists | *(Captions only)* |
| 6 | `2:55–3:25` | `05 · SCHEDULES & REPLAY` | Zoomed scheduled labeled session run + read-only `ReplayController` timeline stepping through redacted args, rungs, outcomes, and evidence diffs | Show auditable automation that never re-executes during review | *(Captions only)* |
| 7 | `3:25–3:48` | `06 · GLOBAL PANIC STOP` | Hit the global Carbon panic chord while a long action runs -> instant `PanicReport` zeroing active sessions, tokens, leases, browsers, and substrates | Prove instant priority panic stop works from any app with zero key window | `STOP ALL.` (Hit 3) |
| 8 | `3:48–4:00` | *(None)* | Wide Question Card (`2.0 s`) -> George sign-off over slow-blink wolf eyes -> `Wolf - quick growl.wav` (`0.55 s`) -> zero-gap slam to `Wide B - website.png` (`3.0 s`) | Closing question, sign-off, and wolf slam | *(Approved `Wide B` artwork)* |

### Four M4 Vertical Shorts (`1080x1920`, 20–30 s each, Tall B Ending)

Every short follows the same structure: hook on Frame 1, 3 zoomed proof beats (4 to 6 s each), 1 to 2 big
hits max, zero flashing, sound-off readable, and `0.75 s` wolf stare + `Wolf - quick growl.wav` + `1.80 s`
`Tall B - website.png`.

| Short | Working Title (Pending George Sign-Off) | Target Runtime | Proof Sequence (Zoomed Crops Only) | Big Phrases (Max 2 Words, Exclusive) |
|---|---|---|---|---|
| **M4-S1** | `ONE APP HOLDS THE KEYS` | ~24 s | Menu-bar popover -> `PermissionsController` showing signed Developer ID bundle (`certificate leaf`, zero `cdhash` churn) -> `dracua doctor` green with zero prompts | `ONE HOST.` -> `SIGNED.` |
| **M4-S2** | `WATCH IT WORK` | ~25 s | Live `SCStream` peek-in panel showing background app updating while main workspace stays untouched -> secret step activates live redaction mask -> user clicks to take over (`user_interference`) | `LIVE PEEK.` -> `YOU WIN.` |
| **M4-S3** | `IT ASKS YOU FIRST` | ~25 s | Blocked Rung 4 refusal (`background_only_violation`) -> screen-share-private `ApprovalController` (`Approve once` / `Deny`, 30 s timer) -> single-use grant dies immediately after one step | `BLOCKED.` -> `ONCE ONLY.` |
| **M4-S4** | `STOP EVERYTHING` | ~22 s | Active multi-session work running in background -> press global panic hotkey from another app -> instant `PanicReport` zeros sessions, tokens, leases, browsers, and substrates | `ONE CHORD.` -> `STOP ALL.` |
