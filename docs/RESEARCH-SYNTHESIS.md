# Research synthesis

Three research reports from December 29, 2026, synthesized into the engineering constraints that govern
dracua. Other drivers are described only by architecture and behavior, never by product name. "Measured"
means an observed or published number. "Target" means an engineering budget dracua must prove in Phase 1.

## 1. The two designs to beat

**Legacy 60+-tool screenshot-first drivers**

| Dimension | Measured baseline | Dracua's design |
|---|---|---|
| MCP tool list | 63 tools, 167,962 bytes of descriptions (~42,000 tokens before any work) | 3 tools (`apps`, `browser`, and `computer`), under 18 KB total |
| Agent playbook | 9 documents, 206,943 bytes | 1 document (`SKILL.md`), under 24 KB, served on demand |
| Default window read | ~42,000 characters plus a native Retina PNG | Text-only by default (~8,000 chars); image only when helpful |
| Accessibility click | 1,080 to 1,153 ms default (78 ms with watch off), vs. 4 to 9 ms native call | 25 ms p50 target with targeted readback |
| Background pixel click | 282 to 317 ms with fixed sleeps; 94 to 119 ms with sleeps at zero | 18 ms p50 target, state-predicate waits only |
| Snapshot, click, and re-read | 1,326 ms default; 232 ms with watch at zero | Under 100 ms p50 target |
| Screenshot freshness | 12 of 24 background captures stale while 24 of 24 trees were fresh | Single-use `capture_id` bound to capture time, hash, and bounds |

Recurring structural flaws in legacy drivers:

- **Advisory background mode:** callers can pass per-step foreground fallback flags, or agents fall back
  out of band, instead of hitting a daemon-enforced policy wall.
- **Timer-based focus restoration:** restoring the previous frontmost app after a fixed delay fights the
  user when system idle-time APIs lag, undoing app switches the user just made.
- **Six overlapping coordinate spaces:** screen points, window-local pixels, native Retina PNGs,
  downscaled desktop PNGs, browser CSS pixels, and 1:1 virtual displays leak conversion errors to the agent.
- **Weak verification:** echoed values on Electron or Catalyst text views and silent auto-matching of stale
  element tokens produce false confirmations.
- **Weak session boundaries:** labels act as metadata rather than caller-authenticated sessions, one global
  recorder spans all sessions, and raw secrets appear in recorded arguments and images.

**Hybrid AX-projection architectures** prove that a compact surface (2 tools, pruned text projections,
short element references, diffs between reads, and isolated virtual displays) outperforms bloated toolsets
with the same model. Dracua builds on compact projections and diffs while adding daemon-enforced
`background_only`, one-shot foreground grants, caller-authenticated sessions, typed `Evidence` and
`DeliveryReceipt` envelopes, a typed CDP browser channel, in-memory secret redaction, and a clean
cross-platform backend boundary.

## 2. Latency budgets, capture pipeline, and payload caps

Measure every target below in Phase 1 on the build Mac, and replace targets with measured p50 and p95
results.

| Operation | p50 target | p95 target | Pipeline strategy |
|---|---|---|---|
| Daemon RPC decode, policy check, and reply | 1.5 ms | 4 ms | Local Unix socket, compact JSON, zero hot-path disk I/O |
| Accessibility snapshot, 150 elements, warm | 35 ms | 80 ms | Batched multi-attribute read per node, BFS, 100 ms cap |
| Accessibility snapshot, cold app first read | 80 ms | 200 ms | 0.25 s per-app messaging timeout, one retry on lazy init |
| Warm window screenshot (ScreenCaptureKit) | 30 to 70 ms | 150 ms | Single-window filter, downscale configured at capture time |
| Cold window screenshot (incl. shareable list) | 200 ms | 400 ms | Cache shareable content per display generation |
| Downscale and JPEG or WebP encode (1,280 px) | 5 to 15 ms | 25 ms | Hardware-backed image encoder, SDR color clamp |
| Snapshot with image (AX and capture in parallel) | 80 ms | 220 ms | Join concurrent AX worker and capture queue once |
| Rung 1 accessibility action plus readback diff | 25 ms | 70 ms | 2 to 5 ms dispatch plus targeted subtree re-read |
| Rung 2 background pixel click (native app) | 18 ms | 60 ms | State-predicate focus wait, zero fixed sleeps |
| Batch of 10 known steps plus final read | 180 ms | 400 ms | Local pre-step window watch, no per-step fixed wait |
| Bounded micro-script call overhead | 3 ms/call | 8 ms/call | In-process interpreter with hard call, loop, and wall limits |

| Budget or cap | Default | Maximum allowed |
|---|---|---|
| Snapshot text | 8,000 characters | 32,000 characters |
| Elements per snapshot | 150 | 600 |
| Tree traversal depth | 20 | 64 |
| Snapshot time limit | 100 ms | 2,000 ms |
| Element value length | 512 characters | 512 characters |
| Screenshot long edge | 1,280 px | 2,576 px |
| Steps per batch | 32 | 64 |
| Micro-script calls | 100 | 500 |
| Micro-script wall timeout | 15,000 ms | 60,000 ms |

Key snapshot and coordinate rules:

- **AX-only default:** `screenshot_policy` defaults to `auto` (skip pixels when AX coverage is strong;
  capture only for sparse or GPU surfaces, or when `always` is requested) and records why an image was or
  was not included.
- **Canonical coordinate space:** internal geometry uses `logical_screen` (points from the top-left corner
  of the main display). Displays left of or above the main display have negative origins and are never
  clamped. Every `CaptureInfo` stores exact `pixel_to_logical_x` and `pixel_to_logical_y` ratios derived
  from `window_logical_size / delivered_image_size`, never a hardcoded `2.0`.
- **Single-use tokens with piggyback refresh:** `view_id` and `capture_id` are spent atomically on first
  use. Mutating responses return `new_view_id` from the post-action readback so chained calls avoid extra
  round trips.

## 3. Blood 0.0.26 verified idioms, FFI, and capability model

Compiler-verified against `blood 0.0.26 (#26b18274, store vintage #33f2e756)`.

**Starter assumptions corrected against the real compiler**

| Starter assumption | Compiler reality in 0.0.26 | Resolution in dracua |
|---|---|---|
| `Workspace` has a `name` field | Refused: `Workspace has no field 'name'` | Removed from `workspace.blood` |
| `toolchain` can live in any manifest | Root-only in a workspace; refused in members | Declared only in `workspace.blood` |
| `.blood-version` pins the compiler | Compiler ignores it completely | Kept as `0.0.26` mirror for people and directories |
| Packages reference root `ffi/macos/` via `../..` | All FFI paths must stay inside their own package | `ffi/macos` is workspace member `dracua.macos` |
| Blood skill lives at `skills/blood/SKILL.md` | Ships inside the installed toolchain | Point to `~/.blood/toolchains/v0.0.26/share/skill/` |
| Short test-layer names (`Clock.Test`, `MemFs`) | Full dot paths required | `std.sys.Clock.Test`, `std.sys.Clock.Fixed`, `std.sys.MemFs`, `std.sys.Stdio.Capture`, and `std.tasks.Tasks.Deterministic` |
| `std.Tape` is a `provide` layer | It is a test parameter | `test "name" (seed: u64, mut t: std.Tape)` |
| `caps: []` alone prevents OS or FFI calls | `caps` bounds what a package may `provide`, not `needs` or its own `ffi:` block | Enforce all three rules in `dracua.core`: `caps: []`, no `ffi:`, and no host `needs` |
| `dracua.mcp` can use `caps: []` while depending on `dracua.daemon` | A dependency's `caps` must fit inside the dependent's `caps` | `dracua.mcp` declares `caps: [.Clock]` because `dracua.daemon` uses `.Clock`, and `dracua.cli` grants `.Clock` |
| Tests under `tests/` auto-discover | Blood reads only workspace members | Place Tier 1 tests inside member packages |
| `blood fmt` formats code | Does not exist in 0.0.26 (exits 2) | Use `blood lint` and `blood rewrite` |

**Verified language, standard library, and FFI rules**

- **Syntax traps:** no `import`, no `String` (owned `str`, borrowed `view str`), no `let mut` (`let` is
  mutable), no `/* */` comments, no `self` keyword in traits, no `dyn`, dot paths only (never `::`), and
  leading-dot variants (`.Some(x)`). In struct patterns, `{ LIMIT }` always binds a local; write
  `{ LIMIT: LIMIT }` to compare against a constant.
- **Built-in stdlib features:** `std.json` (`@derive(std.Json)`, `@std.Json(rename: ..., omit_empty)`),
  `cli` (`@derive(cli.Command)`, `std.os.args()` omits argv0 so strip the subcommand token), `std.Redacted`
  for secrets, `std.SecureMap` for untrusted keys (`std.Map` is unseeded), and `pub linear struct` sealed
  to its own package for in-process single-use tokens. Avoid `str.clear()` in pure code (it taints pure
  tests to `HostEffectful`; reuse `std.bytes.Bytes` or bind a fresh `""`). In binary packages, mark
  test-only helpers `priv fn` so `blood lint` does not flag `unwired_export`.
- **macOS FFI (`ffi/macos`):** Objective-C `.m` files compile through `c_sources` with
  `c_flags: ["-fobjc-arc"]` and `include_dirs: ["."]`. `-mmacosx-version-min` and `-F` are refused by the
  manifest validator. Framework names must be bare (`"Foundation"`, `"ApplicationServices"`,
  `"CoreGraphics"`, and `"ScreenCaptureKit"`); `.framework` suffixes pass check and fail link. Private
  frameworks load at run time via `dlopen` and `dlsym`. Consumers list
  `Dep { name: "dracua.macos", allow_ffi: true }` and `provide { dracua.macos.Native }` in `main` or tests.
  In `extern service` signatures, bare flat `@repr(C)` struct `x: S` lowers to `const S *`, `mut x: S` to
  `S *`, `move x: S` passes by value, and `[T]` / `mut [T]` lowers to `(ptr, size_t)`.
- **Exported C ABI (Phase 3):** `@export("sym")` with `ffi: Ffi { symbols: [...] }` and
  `blood build <pkg> --emit cdylib --emit-header dracua_abi.h` generates the versioned C library and header.
- **Codesigning:** Blood `0.0.26` emits linker-signed ad-hoc binaries only; persistent signing runs as a
  post-build `codesign` step.

## 4. macOS 27.2.1 and 27.3 technical caveats (Apple Silicon)

Host baseline: **macOS 27.2.1 (26B131), arm64 (Apple M1)**.

**Accessibility (`AXUIElement`)**

- Every attribute read is a synchronous Mach IPC call to the target app's main run loop. Reading all node
  attributes in one `AXUIElementCopyMultipleAttributeValues` call cuts round trips 5 to 7 times. Target
  apps serialize queries, and 8 concurrent threads against one app measured 20 to 26% slower than one; fan
  out only across different processes.
- Set `AXUIElementSetMessagingTimeout` to 0.25 seconds per target app/window, walk breadth-first within
  node, depth, and time budgets, cap values at 512 characters, redact password fields (`AXSecureTextField`),
  and never expand closed `AXMenuBarItem` subtrees (they invoke app menu builders and can hang).
- Never make synchronous accessibility calls on an event-tap thread or the main UI thread; unbounded waits
  there have frozen input system-wide.
- Some AppKit controls return error codes (`-25200`, `-25205`, or `-25206`) after a press already took
  effect; always re-read before retrying. Occluded Electron and Chromium trees can pause unless kept alive
  or placed on an active virtual display; treat Electron and Catalyst text views as `echo_risk: true`.
- **macOS 27.3 scoped Accessibility:** non-assistive apps move under **System & App Protection Override**
  with per-app choices (**Ask First** with 24-hour temporary grants, **At Any Time**, or **Not Allowed**)
  and separate authorization for nested helper bundles. Plain `AXIsProcessTrusted()` returns true whenever
  at least one app is allowed, masking missing targets. Resolve `kAXTrustedCheckOptionTargetBundleIdentifier`
  and `kAXTrustedCheckTargetAllApplications` when available, report `accessibility_scope` as `all_apps`,
  `per_app`, or `none`, and list unauthorized targets. Clean 27.3 Macs require manual app addition in System
  Settings and show a blue menu-bar transparency indicator during AX control.

**Background events and private symbols (Rung 2)**

- Resolve `SLEventPostToPid` at startup from `/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight`
  via `dlopen(..., RTLD_LAZY | RTLD_LOCAL)` and `dlsym`. Never direct-link private frameworks. Compare or
  fall back to public `CGEventPostToPid` when available, and fail closed with `background_unavailable` if
  unavailable.
- Never call private focus-getter symbols through guessed signatures; mismatched ABI assumptions have
  corrupted memory on macOS 27. Use public `NSWorkspace.frontmostApplication`, `CGWindowListCopyWindowInfo`,
  and `AXFocusedWindow` on the frontmost app.
- Any private focus-without-raise record layout from community code is intentionally excluded from this
  repository; DRC-07 must either verify a clean path through dracua's own standalone probes or refuse
  focus-dependent background clicks cleanly.
- On macOS 27, window-local mouse stamps placed at `(-1, -1)` hit the resize edge of resizable windows and
  can trigger a stray second press; stamp valid window-local coordinates explicitly. Synthetic per-pid mouse
  events are unreliable against Chromium web content on macOS 27 while keyboard events arrive; route browser
  pages to Rung 3 CDP first.
- `CGEventSourceSecondsSinceLastEventType` lagged about 0.5 seconds in macOS 27.2.1 measurements. Combine
  event counters, cursor displacement, and a 1.5-second grace window to detect `user_interference`. When
  the user switches apps or moves the pointer, stop immediately and never switch their app back.

**ScreenCaptureKit and TCC permissions**

- Use `SCScreenshotManager` (`captureImage(contentFilter:configuration:completionHandler:)` on macOS 14+,
  and `captureImage(in:)` / `captureScreenshot` on macOS 15.2+) with `SCContentFilter`
  (`desktopIndependentWindow`) for one-shot captures, reserving `SCStream` for recording. Configure target
  dimensions at capture time and clamp macOS 26+ HDR presets to SDR (`B8G8R8A8` / sRGB) before encoding.
- Call Objective-C completion-handler forms directly, backed by a heap-allocated atomic single-settlement
  request raced against a `dispatch_after` deadline timer on a private serial queue. Because a sleeping
  display can cause ScreenCaptureKit to never call back (or return null image and null error), map timeouts
  honestly to `display_asleep` or `capture_timeout`.
- Screen Recording (`CGPreflightScreenCaptureAccess`), recurring ScreenCaptureKit direct-capture consent
  (macOS 15+), and macOS 27's Remote Desktop permission are separate states. Calling `SCShareableContent`
  during status checks can raise prompts on macOS 27, so `dracua doctor` never probes capture live; it
  reports `direct_capture: "not_determined"` until a real capture verifies it for the current signing
  identity. Since macOS 26.1, plain binaries no longer appear in Screen Recording settings, so persistent
  capture belongs in a signed `.app` bundle.

**Virtual displays, VMs, and local codesigning**

- Private `CGVirtualDisplay` classes create a 1:1 composited display in about 200 ms, keeping occluded
  windows alive without touching the user's screen. Never call `CGConfigureDisplayOrigin` on a virtual
  display (it poisons later creations to zero bounds), rate-limit creation, verify removal against
  `CGGetOnlineDisplayList`, and reap owned displays on session end or crash. macOS 26 and 27 guests under
  Virtualization.framework do not composite app windows reliably; pin macOS guests to Sequoia or use a
  second Aqua login session.
- Ad-hoc signatures (`codesign --sign -`) produce a `cdhash` designated requirement that changes on every
  rebuild, causing `tccd` to invalidate grants. Sign local builds inside-out (never `--deep`) using a
  long-lived self-signed code-signing certificate (`Dracua Local Signing`) and fixed `CFBundleIdentifier`,
  and fail the build if `codesign -d -r-` shows `cdhash` instead of `certificate leaf`. Public releases
  require a Developer ID Application signature, hardened runtime, and notarization.

**Cross-platform backend parity (Phase 3)**

- **Windows:** UIA3 on MTA threads with one `IUIAutomationCacheRequest` per window (cutting walks from
  seconds to ~200 ms), 2-second call watchdogs, classic Win32 `PostMessage` only where verified,
  Windows.Graphics.Capture (`CreateFreeThreaded`, WARP fallback, no minimized capture), Per-Monitor V2 DPI
  awareness, and UIPI elevation refusals (`integrity_level_mismatch`).
- **Linux:** AT-SPI2 over the dedicated accessibility bus using `Cache.GetItems` with chunked `GetChildren`
  fallback for GTK 3, unconditional readback after `DoAction`, Wayland `xdg-desktop-portal` RemoteDesktop
  v2 (EIS) and ScreenCast (PipeWire) with explicit `portal_grant_required`, and Xvfb for headless CI.

## 5. Governance walls and single gate

The repository follows George's shared wall model: one `AGENTS.md` under 24,000 bytes, real `CLAUDE.md`
containing `@AGENTS.md`, MIT `LICENSE`, clean-room `ORIGIN.md`, living `SPEC.md`, tab-separated
`docs/DECISIONS.tsv`, issue mirror `docs/ISSUES-BACKLOG.md`, and one blocking `./scripts/check.sh`.

- **Zero npm dependencies:** all 11 gate rows (`G0-PIN`, `G1-BLOOD-CHECK`, `G2-FFI-MACOS`, `G3-SCHEMA`,
  `BLOOD-TESTS`, `X1-LICENSES`, `X2-KEYS`, `X3-US-ENGLISH`, `X4-OXFORD`, `X5-HYGIENE`, and `X6-STALE-REFS`)
  plus Phase 2 `S1-SITE` run with Blood, Clang, Bash, and built-in Node.js only.
- **Fail-closed checks:** a missing compiler, silent helper, zero passing tests, or unimplemented schema
  keyword in `contract/schema.json` fails the gate. `scripts/gate/selftest.sh` proves every row can fail on
  a temporary copy (37 clean and mutated checks).
- **Clean-room enforcement:** banned product terms live only in `scripts/gate/banned-terms.txt`, and the
  retired owner handle is assembled from fragments in `scripts/gate/doc-hygiene.mjs` so it appears nowhere
  in the repository.

## 6. Phase 2 interactive GitHub Pages site and brand lock sheet

**Static site architecture (`site/`)**

- Zero framework, zero cookies, zero analytics, and zero third-party runtime requests. Self-hosted League
  Gothic and Inter WOFF2 fonts (with OFL license files) and plain ES modules, deployed from `site/` to
  `_site/` via GitHub Actions with full-SHA pinned actions and minimal permissions (`contents: read`,
  `pages: write`, and `id-token: write`).
- Strict CSP meta policy: `default-src 'self'; img-src 'self' data:; style-src 'self'; script-src 'self';
  font-src 'self'; connect-src 'none'; frame-ancestors 'none'`.
- **Six sections:** (1) Hero with "what is that?" one-liner, simulated session strip, and copyable MCP
  config; (2) Interactive 4-rung ladder with `background_only` toggle and outcome replay; (3) Single-use
  `view_id`, window-move refusal, and `live_cursor_locked` playground; (4) Read-only contract explorer
  driven by synced `contract/schema.json`; (5) Honest roadmap synced from `SPEC.md`; (6) Quickstart, skill
  link, MIT license, and `georgesamuelson.com` footer.
- Every demo replays committed contract fixtures and carries a permanent label: "Simulation. No desktop is
  being controlled." All tabs use semantic buttons, arrow-key navigation, visible ivory focus rings, one
  `<h1>`, `prefers-reduced-motion` compliance, and readable static HTML with JavaScript disabled.
- **Gate row `S1-SITE`:** verifies internal links, zero external scripts or fonts, no draft font files, no
  pure-white text colors, one `<h1>`, valid JSON data, CSP meta, reduced-motion CSS, and sync parity with
  `contract/schema.json`.

**Style-guide lock sheet (`special-attraction/docs/style-guide.md`)**

| Element | Locked rule |
|---|---|
| Tone | Dark, blunt, and fast. George's face and words lead, one idea hits at a time, and the wolf closes it |
| Background | `#0A0A0C`, with at most a faint deep red glow behind the hero; plain black when only words remain |
| Primary colors | Ivory `#F4E9D4` for text (never pure white); red `#D40828` for the one word that matters; lit caption word `#E0263F` |
| Supporting colors | Light use only: Pitch Black `#171418`, Aged Bone `#D7C5A4`, Pale Ash `#AAA49D`, Antique Gold `#B08A46`, and Gilt Highlight `#D2B66F` |
| Big words | League Gothic, uppercase, two words maximum; draft hit font used only as approved artwork, never shipped as a font file |
| Captions | Inter Bold, 76 tall and 82 wide (tall down to 70, minimum 57), 3 to 5 words per line, one word lit at a time; never repeats a big word |
| Small labels | Inter Medium with 17% (`0.17em`) letter spacing |
| Website wordmark | `georgesamuelson.com`, always lowercase, rendered from an approved picture (`.com` in red), never the draft font file |
| Wolf mark | Slim wolf with ivory eyes from finished files (`r17` or `r26`); never redrawn, recolored, or stretched |
| Undecided | Finished website display font, tall question card, post format, skull thumbnail, and grays — ask George before locking |

## 7. Promo videos and milestone posts

All dracua promos are tech or building pieces using The Disappointment look, the wolf, the question card
"What should we make quit next?" on full videos, and `georgesamuelson.com`. Edits are produced in Special
Attraction tooling. Every release starts with a plan and short sample, passes an independent word, privacy,
sound, and edge check, and is **posted only by George**. Media files stay out of GitHub.

| Milestone | Formats | Beats and proof shown |
|---|---|---|
| M1, Phase 1: Core driver | Vertical 20 to 30 s short (1080x1920), optional wide cut | Best line first; real TextEdit AX press, background action without raising, `background_only` refusal, `confirmed` vs. `suspected_noop`, Blood `0.0.26`, and quick wolf growl |
| M2, Phase 2: Agent-ready + site | Wide 2 to 4 min (1920x1080) plus vertical short | One MCP config block, live `apps` and `computer` calls, isolated CDP profile, `dracua setup`, live site URL, question card, sign-off, and Wide B / Tall B wolf ending |
| M3, Phase 3: Multi-session | Vertical 20 to 30 s short (wide if cross-platform ready) | Two labeled sessions in `dracua ps`, `live_cursor_locked` refusal, `[redacted]` before disk, and quick wolf growl |
| M4, Phase 4: `Dracua.app` | Wide 3 to 5 min plus vertical shorts | Real `Dracua.app`: one-time TCC host, live peek-in, takeover cursor, guardrails, panic stop, and Wide B / Tall B endings |

- **Picture and pacing:** start on the strongest line; change something every 4 to 6 seconds; zoom to the
  action instead of showing the whole desktop; keep tall captions between 1,300 and 1,395 px from top and
  clear of top 8%, bottom 26%, and lower-right 15%; shake briefly only on a big hit.
- **Audio:** George's voice first at about `-16 LUFS` with peaks under `-1.5 dB`, no music, 1 to 2 big hits
  in a short and 3 at most in a full video, soft thud pairs elsewhere, and check on a phone speaker.
- **Thumbnails and copy:** 1280x720, dark with faint red glow, one big close-up (George or cropped wolf),
  two lines / five words maximum, one real product screen, nothing in the bottom right, checked at 168 px
  wide. Posts use US English, Oxford commas, plain verified facts, zero hashtags, and no "like/comment/share"
  prompts.

## 8. Blood ecosystem indexing

Public repository, MIT `LICENSE`, `workspace.blood` `toolchain: "0.0.26"`, matching `.blood-version`, and
topics (`blood-lang`, `computer-use`, `mcp`, `macos`, `automation`, `cua`, `ai-agents`, and
`desktop-automation`) prepare dracua for `awesome-blood`, `blood.so`, and `build-on-blood/blood-agents`.
Add the `blood-lang` topic only after George's first push of `main` so automated crawlers index a complete,
licensed, and pinned repository. Verify each directory against its own contribution rules and record proof
in `docs/DECISIONS.tsv`.

## 9. Still open

- Measured Phase 1 latency numbers replacing every target in section 2.
- Empirical Tier 2 measurements replacing "Expected" and "Untested" cells in `docs/action-support.md`.
- Clean-room standalone probe in DRC-07 for macOS background focus-without-raise behavior.
- How Blood ecosystem directories parse `.blood-version` alongside `workspace.blood`.
- Phase 4 `pkg/ui` menu-bar capability verification on Blood.
- George's choice of the finished website font before Phase 2 site release (DRC-20).
