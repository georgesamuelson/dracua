# Phase 3–4 Locked Architecture and Execution Plan

**Status:** Locked design specification for Phase 3 Wave 2 (`#16`, `#17`, and `#18`), Phase 4 (`#19`), and
Launch Promo (`#22`).
**Date:** 2026-12-30.
**Toolchain and contract baseline:** Blood `0.0.26` (`workspace.blood`), `contract/schema.json`
(`0.2.0-draft`, protocol 1; contract-first evolution required before any wire or manifest change), and
`AGENTS.md` clean-room rules.

## Direction and Locked Decisions

George's direction governs every architectural trade-off below: dracua is written in Blood, beats legacy
60+-tool screenshot-first drivers on latency, safety, and honesty, serves as the default driver across every
workflow, follows the screenmail governance and single-gate discipline, and starts unlocked while building
verifiable walls progressively.

This document synthesizes four technical research reports (R1 Windows, R2 Linux, R3 Substrates, and R4
`Dracua.app` and Promo) and resolves cross-report conflicts into one locked plan.

| Decision | Scope | Locked Choice | Why |
|---|---|---|---|
| **P3-D1** | `#16`, `#17`, `#48` | Unified pure-C11 ABI across `ffi/macos`, `ffi/windows`, and `ffi/linux`: shared 10-symbol core, byte-identical shared structs (with 56-byte `dracua_macos_display_t` in macOS ABI v4 and additive 64-byte extension planned for ABI v5), and non-colliding negative status bands (`0..-16` frozen core and macOS ABI v4, `-17..-19` shared extended, `-20..-29` macOS extended, `-30..-39` Windows, `-40..-49` Linux, `-99` internal) | Prevents cross-OS status collisions in logs and decoders while keeping every header OS-free and syntax-checkable on macOS |
| **P3-D2** | `#16` | Windows UIA3 runs on dedicated per-window MTA workers with one reused `IUIAutomationCacheRequest` (`TreeScope_Subtree`), `IUIAutomation2.AutoSetFocus = FALSE`, 2,000 ms watchdogs, UIPI and secure-desktop pre-checks, WGC `CreateFreeThreaded` with border enabled by default, and Per-Monitor V2 DPI normalization | Avoids cross-thread COM invalidation, silent UIPI drops on `SendInput`, implicit borderless consent prompts, and focus theft during Rung 1 patterns |
| **P3-D3** | `#17` | Linux `ffi/linux` links only `dl` and `pthread` (`-pthread`, no `$ORIGIN`); every X11, Wayland, PipeWire (`libpipewire-0.3.so.0`), `libei` (`libei.so.1`), and `libdbus-1` symbol loads via `dlopen`/`dlsym`; AT-SPI2 uses `Cache.GetItems` with chunked BFS fallback where toolkits omit or throttle cache entries and in-C `ROLE_PASSWORD_TEXT` redaction; Wayland portals never prompt in `doctor` and refuse with `portal_grant_required` | Eliminates distro-specific link failures, protects secrets before FFI, and honors non-prompting read paths across GNOME, KDE, and wlroots |
| **P3-D4** | `#18`, `#47` | Pure `dracua.core` (`caps: []`) defines `Substrates` and `SubstrateCapabilities`; `dracua.daemon` owns `SubstrateManager` with a `0600` WAL lease journal, monotonic watchdog, and crash/panic reaping; under George's locked Option 3 ruling, host `background_only: true` stays an unbreakable wall on `host_desktop`, `virtual_display`, `second_aqua_session`, `xvfb`, and `headless_wayland`, while creation-time `guest_hid: true` on `headless_vm` allows guest-local Rung 4 after Rungs 1–3 fail, enforces destructive confirmations, and pauses immediately with `user_interference` on human takeover | Preserves core purity, prevents leaked virtual displays or VMs on crash, stays honest about `CGVirtualDisplay` sharing host HID and `SecondAquaSession` taking over the host console, and enforces user-wins takeover inside isolated VMs |
| **P4-D1** | `#19` | `Dracua.app` is a **thin native Swift/AppKit menu-bar host** (`com.dracua.app`, `LSUIElement`, `NSStatusItem`, `NSPanel` overlay, `SCStream` peek-in, `SMAppService`, Carbon global panic hotkey) over the local `0600` daemon socket and Phase 3 `dracua_abi.h`; pure Blood `0.0.26` `pkg/ui` is rejected for Phase 4 | Blood `0.0.26` `pkg/ui` lacks `NSStatusItem`, `SMAppService`, `.app` bundle signing, TCC identity, and live `SCStream`; keeping automation in Blood makes the permission host thin and auditable |
| **P4-D2** | `#19`, `#26` | Concurrent daemon IPC (or dedicated high-priority control/panic socket) plus a separate code-signature-verified human-approval channel are hard prerequisites before building `apps/Dracua/` | Current `serve_unix_socket` serializes connections (blocking panic stop during long `act` calls), and `HumanApproval` must remain unreachable from normal RPC and MCP |
| **P5-D1** | `#22` | Promo assets use George's locked v3 palette (`#0A0A0C`, `#171418`, `#F4E9D4`, `#D40828`, `#E0263F`, zero pure white), League Gothic and Inter, finished Wide B and Tall B wolf endings, local off-repo storage, four independent QA checks, and owner-only publishing | Protects brand lock, keeps media and the draft font file out of git, and guarantees George approves samples and publishes every post |

---

## 1. Cross-Platform FFI Parity and Contract Alignment (`#16` and `#17`)

### 1.1 Unified Pure-C11 ABI Matrix

Every native backend (`ffi/macos`, `ffi/windows`, and `ffi/linux`) lives inside its own Blood workspace
package behind one flat, versioned, pure-C11 header (`dracua_<os>_abi.h`).

**Non-negotiable ABI laws across all three backends:**

1. **Header purity:** Every header may include only `<stddef.h>`, `<stdint.h>`, and `<stdbool.h>`. Zero
   Objective-C, Core Foundation, Win32, COM, Xlib, Wayland, PipeWire, or D-Bus types may appear in any
   header. Every header must pass `clang -x c -std=c11 -Wall -Wextra -Werror -fsyntax-only` locally on macOS
   (and in planned `.github/` macOS CI workflows).
2. **Caller-owned buffer protocol:** All strings are UTF-8 without a terminating NUL. If a byte buffer is
   too small, the call returns `ERR_BUFFER_TOO_SMALL (-2)`, writes the required byte count into the length
   out-parameter, and leaves the caller buffer untouched. For array queries such as
   `dracua_macos_list_displays`, the shim writes the first `cap` entries that fit, writes the full count to
   `*out_count`, and returns `ERR_BUFFER_TOO_SMALL (-2)` (`ffi/macos/dracua_macos_abi.h:137-138`). A null buffer
   with zero capacity is a size query.
3. **No surprise prompts:** No ABI read or status call raises an OS permission or consent dialog on
   purpose. Calls that require an ungranted permission check first and return an explicit refusal status.
4. **Four-way symbol lock:** Every exported ABI symbol must match identically across four places: the C11
   header, the compiled shim object, `ffi.symbols` in `package.blood`, and `extern service Native` in
   `native.blood`. Any prototype, struct layout, or status-code change bumps `DRACUA_<OS>_ABI_VERSION`.

#### Symbol Matrix Across Platforms

| Role | `ffi/macos` (ABI v4 landed; v5 planned for substrates) | `ffi/windows` (ABI v1, 12 symbols) | `ffi/linux` (ABI v1, 14 symbols) | Semantics |
|---|---|---|---|---|
| Core 1 | `dracua_macos_abi_version` | `dracua_windows_abi_version` | `dracua_linux_abi_version` | Returns ABI version; reads no OS state |
| Core 2 | `dracua_macos_doctor_probe` | `dracua_windows_doctor_probe` | `dracua_linux_doctor_probe` | Non-prompting OS capability and permission probe |
| Core 3 | `dracua_macos_list_displays` | `dracua_windows_list_displays` | `dracua_linux_list_displays` | Online physical and virtual displays in `logical_screen` |
| Core 4 | `dracua_macos_list_windows_json` | `dracua_windows_list_windows_json` | `dracua_linux_list_windows_json` | Front-to-back window list as `ShimWindow` JSON array |
| Core 5 | `dracua_macos_frontmost_pid` | `dracua_windows_frontmost_pid` | `dracua_linux_frontmost_pid` | Active frontmost process ID |
| Core 6 | `dracua_macos_ax_snapshot_json` | `dracua_windows_ax_snapshot_json` | `dracua_linux_ax_snapshot_json` | Bounded BFS tree walk with in-C password redaction |
| Core 7 | `dracua_macos_ax_perform` | `dracua_windows_ax_perform` | `dracua_linux_ax_perform` | Revalidate `element_id`, run semantic action or `set_value` |
| Core 8 | `dracua_macos_bg_event` | `dracua_windows_bg_event` | `dracua_linux_bg_event` | Per-process or per-window background event only (never global HID) |
| Core 9 | `dracua_macos_human_events` | `dracua_windows_human_events` | `dracua_linux_human_events` | Monotonic human input counter (`window_id == 0` for desktop) |
| Core 10 | `dracua_macos_capture_window_jpeg` | `dracua_windows_capture_window_jpeg` | `dracua_linux_capture_window_jpeg` | Single-window sRGB JPEG with measured pixel-to-logical ratios |
| Additive: Rung 4 | `dracua_macos_fg_event` (landed in macOS ABI v4) | `dracua_windows_foreground_input` (`SendInput`) | `dracua_linux_foreground_event` (`XTest` or active portal EIS) | One-shot granted foreground HID; never aliased onto `bg_event` |
| Additive: Frame | `dracua_macos_set_window_frame` (landed in macOS ABI v4, AX-verified) | `dracua_windows_set_window_frame` (`SetWindowPos`, `SWP_NOACTIVATE`) | `dracua_linux_set_window_frame` (ABI v1; `XMoveResizeWindow` on X11 and Xvfb after a `_NET_WM_PID` and human-event monitor check; Wayland refuses; refuses everywhere until a live monitor ships; Untested on real Linux) | Non-activating window geometry setter with readback |
| Additive: Portal | N/A | N/A | `dracua_linux_portal_query`, `dracua_linux_portal_session_open`, `dracua_linux_portal_session_close` | Non-prompting capability probe plus explicit user-consent lifecycle |
| Additive: Substrates | `dracua_macos_vdisplay_{acquire,release,status}`, `dracua_macos_vm_*` (planned for macOS ABI v5) | Deferred (RDP/VM post-Wave 2) | Managed via daemon process leases (`Xvfb`, headless Wayland) | Daemon-owned isolated display and headless VM lifecycle |

#### Shared `@repr(C)` Struct Alignment Lock

All shared structs use identical field widths, ordering, alignment, and byte sizes across platforms so
Blood `@repr(C)` declarations stay uniform:

| Struct | Size (bytes) | Cross-OS Parity Lock |
|---|---|---|
| `*_ax_req_t` | 24 | `int32_t pid; uint32_t node_budget, depth_budget, time_budget_ms; uint64_t window_id;` |
| `*_ax_stats_t` | 24 | `uint32_t nodes_visited, nodes_pending, truncated, truncation_reason, elapsed_ms, bytes_written;` |
| `*_capture_meta_t` | 40 | `uint32_t width, height, original_width, original_height; double pixel_to_logical_x, pixel_to_logical_y; uint32_t bytes_written, reserved;` |
| `*_display_t` | 56 (macOS ABI v4); 64 (Windows v1, Linux v1, and additive macOS ABI v5) | macOS ABI v4 ships the 56-byte `dracua_macos_display_t`; an additive 64-byte extension appending `uint32_t is_virtual; uint32_t reserved;` is planned for macOS ABI v5 when native virtual display enumeration lands, matching Windows v1 and Linux v1 |
| `*_doctor_t` | 32 (macOS and Windows); 32 (Linux capability slots + JSON facts buffer) | macOS holds TCC and SkyLight flags; Windows holds `accessibility_scope/screen_recording/direct_capture` (all `3 = not_applicable`), `codesign_kind (0)`, `uia_available`, `wgc_available`, `wgc_borderless_available`, `reserved`; Linux holds `session_kind`, `portal_desktop_owned`, `remote_desktop_version`, `screencast_version`, `input_capture_version`, `atspi_bus_reachable`, `xtest_available`, `xinput2_available`, plus UTF-8 JSON environment facts in the caller buffer slot (never raw restore tokens) |

#### Non-Colliding Negative Status-Code Registry

macOS ABI v4 froze `-14` (`ERR_UNSUPPORTED`), `-15` (`ERR_NOT_IN_FRONT`), and `-16`
(`ERR_USER_INTERFERENCE`) in `ffi/macos/dracua_macos_abi.h`. This specification locks disjoint numeric bands
around that frozen `0..-16` core so no status integer ever carries two meanings across backends, logs, or
decoders:

| Range | Code | Constant Suffix | Contract `RefusalCode` / Effect | Scope |
|---|---|---|---|---|
| `0` | `0` | `OK` | Success | Shared (frozen core / macOS v4) |
| `-1..-16` | `-1` | `ERR_INVALID_ARG` | Caller fallback / `unsupported_action` (has no `invalid_coordinates` mapping in `ffi/macos/platform.blood` today) | Shared (frozen core / macOS v4) |
| | `-2` | `ERR_BUFFER_TOO_SMALL` | Retry buffer growth in `native.blood` | Shared (frozen core / macOS v4) |
| | `-3` | `ERR_PERMISSION_MISSING` | `permission_missing` | Shared (frozen core / macOS v4) |
| | `-4` | `ERR_AX_NOT_AUTHORIZED_TARGET` | `ax_not_authorized_for_target` | Shared (frozen core / macOS v4) |
| | `-5` | `ERR_AX_UNRESPONSIVE` | `window_unresponsive` | Shared (frozen core / macOS v4) |
| | `-6` | `ERR_WINDOW_NOT_FOUND` | `window_changed` | Shared (frozen core / macOS v4) |
| | `-7` | `ERR_BACKGROUND_UNAVAILABLE` | `background_unavailable` | Shared (frozen core / macOS v4) |
| | `-8` | `ERR_CAPTURE_UNAVAILABLE` | `capture_unavailable` | Shared (frozen core / macOS v4) |
| | `-9` | `ERR_CAPTURE_TIMEOUT` | `capture_timeout` | Shared (frozen core / macOS v4) |
| | `-10` | `ERR_DISPLAY_ASLEEP` | `display_asleep` | Shared (frozen core / macOS v4) |
| | `-11` | `ERR_DIRECT_CAPTURE_CONSENT` | `direct_capture_consent_required` | Shared (frozen core / macOS v4) |
| | `-12` | `ERR_ACTION_FAILED` | Post-send `.Unknown` dispatch (`events_sent: 1`), never pre-send refusal | Shared (frozen core / macOS v4) |
| | `-13` | `ERR_ELEMENT_STALE` | `stale_element_token` | Shared (frozen core / macOS v4) |
| | `-14` | `ERR_UNSUPPORTED` | `unsupported_action` | Shared (frozen core / macOS v4) |
| | `-15` | `ERR_NOT_IN_FRONT` | `focus_not_confirmed` | Shared (frozen core / macOS v4) |
| | `-16` | `ERR_USER_INTERFERENCE` | `user_interference` / sets `Dispatch.user_interference = true` | Shared (frozen core / macOS v4) |
| `-17..-19` | `-17` | `ERR_SCREEN_LOCKED` | `screen_locked` (macOS, Windows UAC/lock, Linux lock) | Shared extended |
| | `-18` | `ERR_SUBSTRATE_UNAVAILABLE` | `substrate_unavailable` | Shared extended |
| | `-19` | `ERR_SUBSTRATE_LIMIT_EXCEEDED` | `substrate_limit_exceeded` | Shared extended |
| `-20..-29` | `-20` | `ERR_VDISPLAY_ORPHANED` | Marks lease `Orphaned` and blocks new acquisitions | macOS extended |
| `-30..-39` | `-30` | `ERR_INTEGRITY_LEVEL_MISMATCH` | `integrity_level_mismatch` (UIPI / elevated target) | Windows only |
| `-40..-49` | `-40` | `ERR_PORTAL_GRANT_REQUIRED` | `portal_grant_required` | Linux only |
| | `-41` | `ERR_PORTAL_UNAVAILABLE` | `background_unavailable` (input) or `capture_unavailable` (capture) | Linux only |
| `-99` | `-99` | `ERR_INTERNAL` | Pre-send refusal or post-send `.Unknown` dispatch (`events_sent: 1`) | Shared |

**Shared JSON schemas across all three shims:**

- **`ShimWindow`:** `window_id`, `pid`, `layer`, `display_id`, `is_on_screen`, `x`, `y`, `width`, `height`,
  `bundle_id` (macOS bundle ID; Windows AUMID or normalized executable path; Linux desktop ID or binary
  name), and `title`. On Windows, `window_id` is the `HWND` cast to `uint64_t`; on Linux, `window_id` is a
  shim-issued opaque `uint64_t` mapped to an X11 XID, AT-SPI frame, or ScreenCast source.
- **`ShimElement`:** `index`, `parent`, `element_id` (`1 .. 2^53 - 1`, never `0`), `depth`, `role`,
  `subrole`, `title`, `description`, `identifier`, `enabled`, `focused`, `selected`, `checked` (optional
  `unchecked` / `checked` / `mixed`; not emitted by the macOS shim yet), `expanded` (optional boolean; not
  emitted by the macOS shim yet), `x`, `y`, `width`, `height`, `value` (capped at 512 bytes on a UTF-8
  boundary), `value_truncated`, `value_redacted`, and `actions`.

---

### 1.2 Windows Backend Architecture (`#16`, `ffi/windows`)

#### Blood `0.0.26` Package Layout

```blood
Package {
    name: "dracua.windows"
    caps: []
    deps: [Dep { name: "dracua.core", caps: [] }]
    ffi: Ffi {
        symbols: [
            "dracua_windows_abi_version"
            "dracua_windows_doctor_probe"
            "dracua_windows_list_displays"
            "dracua_windows_list_windows_json"
            "dracua_windows_frontmost_pid"
            "dracua_windows_ax_snapshot_json"
            "dracua_windows_ax_perform"
            "dracua_windows_bg_event"
            "dracua_windows_human_events"
            "dracua_windows_capture_window_jpeg"
            "dracua_windows_foreground_input"
            "dracua_windows_set_window_frame"
        ]
        windows: Link {
            c_sources: ["dracua_windows_shim.cpp"]
            include_dirs: ["."]
            c_flags: ["-std=c++17", "-DUNICODE", "-D_UNICODE", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX"]
            libs: [
                "user32", "gdi32", "ole32", "oleaut32", "advapi32", "shcore",
                "dwmapi", "uiautomationcore", "d3d11", "dxgi",
                "windowsapp", "runtimeobject", "windowscodecs", "wtsapi32"
            ]
            ld_flags: []
        }
    }
}
```

Pure deterministic C11 logic (JSON writer, 53-bit `RuntimeId` table, DPI coordinate math, integrity RID
comparison, password-redaction gate, capture ratio math, and buffer protocol) lives in Windows-header-free
`dracua_windows_core.c` so it compiles and executes directly under `clang -std=c11 -Wall -Wextra -Werror`
in `G2-FFI-WINDOWS` locally on macOS and in planned Windows and macOS `.github/` CI workflows. Because Blood
applies `c_flags` (including
`-std=c++17`) uniformly across `c_sources`, keep `dracua_windows_core.c` valid C11/C++17 and include it from
`dracua_windows_shim.cpp` under `extern "C"` for Windows builds.

#### Single-Round-Trip UIA3 Snapshots and Focus Safety

- **Dedicated MTA worker per window slot:** Maintain a bounded LRU of 16 window slots, each backed by its
  own `COINIT_MULTITHREADED` thread creating its own `CLSID_CUIAutomation8` instance (`IUIAutomation2`).
  Never marshal `IUIAutomationElement` across threads, and never execute UIA calls on a UI thread.
- **Mandatory focus-steal safeguard:** Call `IUIAutomation2::put_AutoSetFocus(FALSE)` once per worker. By
  default, Windows UIA patterns (`Invoke` and `SetValue`) focus controls; leaving `AutoSetFocus` enabled
  breaks `background_only`.
- **Single cross-process fetch:** Reuse one `IUIAutomationCacheRequest` per slot configured with
  `TreeScope_Subtree` (`7`), `AutomationElementMode_Full` (required to keep live pattern handles), the
  identity/state/geometry properties (`30000` `RuntimeId`, `30001` `BoundingRectangle`, `30002` `ProcessId`,
  `30003` `ControlType`, `30004` `LocalizedControlType`, `30005` `Name`, `30008` `HasKeyboardFocus`,
  `30009` `IsKeyboardFocusable`, `30010` `IsEnabled`, `30011` `AutomationId`, `30012` `ClassName`, `30013`
  `HelpText`, `30016` `IsControlElement`, `30017` `IsContentElement`, `30019` `IsPassword`, `30020`
  `NativeWindowHandle`, `30022` `IsOffscreen`, `30024` `FrameworkId`, `30026` `ItemStatus`, `30159`
  `FullDescription`, plus pattern-state properties `30045`, `30046`, `30070`, `30079`, and `30086`), and
  five patterns (`Invoke` `10000`, `Value` `10002`, `ExpandCollapse` `10005`, `SelectionItem` `10010`, and
  `Toggle` `10015`). Execute `ElementFromHandleBuildCache` once, then walk locally with
  `GetCachedChildren` and `get_Cached*` honoring `node_budget`, `depth_budget`, and `time_budget_ms`.
- **Timeout and thread quarantine:** Configure `put_ConnectionTimeout(2000)` and
  `put_TransactionTimeout(2000)` plus a 2,000 ms outer wait event on the public ABI call. If the watchdog
  expires, return `ERR_AX_UNRESPONSIVE (-5)`, quarantine the wedged slot worker without ever calling
  `TerminateThread`, cap total quarantined workers, and spawn a fresh worker so one hung app never blocks
  unrelated windows.
- **Reused-`RuntimeId` identity guard:** Hash the `VT_I4` `SAFEARRAY` bytes from `UIA_RuntimeIdPropertyId`
  with slot epoch and twin ordinal into `[1, 2^53 - 1]` (`0x1FFFFFFFFFFFFF`). Because Windows can recycle
  `RuntimeId` values over time, store each element's `(ControlType, AutomationId, Name)` fingerprint; if a
  reappearing `RuntimeId` changed fingerprint after disappearing, retire the old `element_id` and mint a
  new one. Before `ax_perform`, run `BuildUpdatedCache` (`TreeScope_Element`) on the target element and
  refuse with `ERR_ELEMENT_STALE (-13)` if it disappeared or drifted.
- **In-C password redaction:** Gate every element on cached `UIA_IsPasswordPropertyId (30019)` before
  reading any value getter or copying bytes into JSON. When true, emit `"value":"[redacted]"` and
  `"value_redacted":true`, skip `ValuePattern`, and never log raw strings.

#### Security Pre-Checks, Input Routes, WGC Capture, and Per-Monitor V2 DPI

- **UIPI integrity guard (mandatory before every call):** Read caller and target integrity RIDs via
  `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)` -> `OpenProcessToken(TOKEN_QUERY)` ->
  `GetTokenInformation(TokenIntegrityLevel)` (`TOKEN_MANDATORY_LABEL`). Refuse with
  `ERR_INTEGRITY_LEVEL_MISMATCH (-30)` (`integrity_level_mismatch`) whenever `target_rid > caller_rid`,
  `target_rid >= SECURITY_MANDATORY_HIGH_RID (0x3000)`, or `ProcessIdToSessionId(pid)` differs from the
  current session. Never call `ChangeWindowMessageFilterEx` to bypass UIPI, and never silently elevate.
  This pre-check is mandatory because Microsoft documents that `SendInput` fails silently under UIPI with
  zero error indication.
- **Secure desktop and lock screen guard:** Call `OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS |
  DESKTOP_SWITCHDESKTOP)`, verify `GetUserObjectInformationW(UOI_NAME)` equals `"Default"`, and verify
  `WTSQuerySessionInformationW(WTSConnectState)` is active (not `WTSDisconnected`). Any failure returns
  `ERR_SCREEN_LOCKED (-17)` (`screen_locked`) across every rung. Track `GUID_CONSOLE_DISPLAY_STATE` for
  `ERR_DISPLAY_ASLEEP (-10)` (`display_asleep`).
- **Background vs. foreground input:** Restrict `dracua_windows_bg_event` (`PostMessageW`, route
  `win32_message`) strictly to verified classic Win32 surfaces (`uia_win32`) with client coordinates inside
  `[-32768, 32767]`. Refuse `uia_xaml` (UWP/WinUI), `uia_wpf`, Chromium/Electron web content, and
  pointer-reading apps with `background_unavailable` or `pointer_reading_toolkit`. Implement Rung 4 in
  `dracua_windows_foreground_input` using an atomic `SendInput` array (`MOUSEEVENTF_MOVE |
  MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK`, `KEYEVENTF_UNICODE` for text, and matched key-down/key-up).
  Verify `sent == cInputs` and check the foreground window before and after for `user_interference`.
- **Non-activating `SetWindowFrame`:** Convert `logical_screen` to physical pixels, call `SetWindowPos`
  with `SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER`, verify visible frame via
  `DwmGetWindowAttribute(DWMWA_EXTENDED_FRAME_BOUNDS)`, and check foreground unchanged.
- **Human-interference counting:** Prefer a dedicated message-loop thread with `WH_KEYBOARD_LL` and
  `WH_MOUSE_LL` hooks ignoring `LLKHF_INJECTED (0x10)` and `LLMHF_INJECTED (0x01)` with O(1) callbacks that
  record `GetAncestor(GetForegroundWindow(), GA_ROOT)`. Fall back to `RIDEV_INPUTSINK` (only if low-level
  hooks are unavailable, suppressing synthetic windows) and `GetLastInputInfo` last (accounting for 32-bit
  tick wrap and non-monotonic behavior, never as the sole interference source).
- **WGC single-window capture:** Probe `GraphicsCaptureSession::IsSupported()`, reject minimized
  (`IsIconic`) and cloaked (`DWMWA_CLOAKED`) windows with `ERR_CAPTURE_UNAVAILABLE (-8)`, create capture
  item via `IGraphicsCaptureItemInterop::CreateForWindow`, use `D3D11CreateDevice` with `WARP` fallback and
  `Direct3D11CaptureFramePool::CreateFreeThreaded` (no `DispatcherQueue` dependency), set
  `IsCursorCaptureEnabled = false`, and clamp HDR (`R16G16B16A16_FLOAT`) to SDR before downscaling and WIC
  JPEG encoding. **Keep `IsBorderRequired = true` by default:** disabling the yellow border requires
  `GraphicsCaptureAccess.RequestAccessAsync(Borderless)`, which raises a user consent dialog and violates
  dracua's non-prompting capture rule. Fall back to `PrintWindow(..., PW_RENDERFULLCONTENT)` only with a
  non-black pixel sanity check; otherwise return `ERR_CAPTURE_UNAVAILABLE (-8)`.
- **Per-Monitor V2 DPI math (`#49` non-overlapping coordinate contract):** Initialize
  `SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)` before any window or DPI call.
  Do **not** construct a synthetic global DIP plane by dividing each display's physical origin `P_d` by the
  primary scale `s_p` while dividing its span by its own scale `s_d`: when a 100% secondary (`-1920..0`)
  sits left of a 150% primary (`0..3840`), that flawed formula maps the left display to `-1280..640` and
  overlaps the primary's `0..2560` span (and two 100% secondaries to the right similarly collide on
  `3840..4480`). Instead, enforce a two-level non-overlapping coordinate contract:
  - **Global desktop space (`physical_pixels`):** Store global display origins, global window bounds, and
    cross-monitor hit testing in **physical virtual-desktop pixels** (`MONITORINFOEX.rcMonitor`, anchored at
    the primary top-left `(0, 0)`). Windows guarantees monitor rectangles in physical virtual-desktop space
    are pairwise disjoint, and they map directly without distortion to `SendInput`
    (`MOUSEEVENTF_VIRTUALDESK` normalized over `SM_XVIRTUALSCREEN..SM_CYVIRTUALSCREEN` into `0..65535`) and
    `SetWindowPos`.
  - **Per-display logical DIP space (display-local):** Express 96-DPI logical coordinates strictly as a
    `(display_id, local_dip)` pair anchored at that display's own physical origin `P_d` with scale
    `s_d = dpi_d / 96.0`:
    - Forward: `local_dip = (p_phys - P_d) / s_d`
    - Inverse: `p_phys = P_d + local_dip * s_d`
  - **Worked multi-monitor proof (zero overlap, exact round-trip):** Consider a 3840x2160 primary at 150%
    (`s_p = 1.5`, physical `0..3840`, local DIP `0..2560`), a 1920x1080 left secondary at 100% (`s_1 = 1.0`,
    physical `-1920..0`, local DIP `0..1920`), and two 1920x1080 right secondaries at 100% (`s_2 = s_3 = 1.0`;
    physical spans `3840..5760` and `5760..7680`; each local DIP `0..1920`). Every physical span (`[-1920, 0)`,
    `[0, 3840)`, `[3840, 5760)`, and `[5760, 7680)`) is pairwise disjoint, monitor lookup in physical space
    is unambiguous, and every `(display_id, local_dip)` pair round-trips exactly to its physical pixel. Use
    `GetDpiForWindow(hwnd)` for DPI-aware windows and isolate `GetDpiForMonitor` to monitor enumeration and
    DPI-unaware legacy windows.

---

### 1.3 Linux Backend Architecture (`#17`, `ffi/linux`)

#### Blood `0.0.26` Manifest and Zero Hard Distro-Link Failures

Blood `0.0.26` refuses `$ORIGIN` in Linux `ld_flags`. To avoid hard package dependencies across Debian,
Ubuntu, Fedora, and Arch desktops or headless servers, `ffi/linux` links only libc, `dl`, and `pthread`:

```blood
Package {
    name: "dracua.linux"
    caps: []
    deps: [Dep { name: "dracua.core", caps: [] }]
    ffi: Ffi {
        symbols: [
            "dracua_linux_abi_version"
            "dracua_linux_doctor_probe"
            "dracua_linux_list_displays"
            "dracua_linux_list_windows_json"
            "dracua_linux_frontmost_pid"
            "dracua_linux_ax_snapshot_json"
            "dracua_linux_ax_perform"
            "dracua_linux_bg_event"
            "dracua_linux_human_events"
            "dracua_linux_capture_window_jpeg"
            "dracua_linux_foreground_event"
            "dracua_linux_portal_query"
            "dracua_linux_portal_session_open"
            "dracua_linux_portal_session_close"
        ]
        linux: Link {
            c_sources: [
                "dracua_linux_core.c"
                "dracua_linux_shim.c"
                "dracua_linux_x11.c"
                "dracua_linux_atspi.c"
                "dracua_linux_capture.c"
                "dracua_linux_portal.c"
            ]
            include_dirs: ["."]
            c_flags: ["-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror", "-fvisibility=hidden"]
            libs: ["dl", "pthread"]
            ld_flags: ["-pthread"]
        }
    }
}
```

Every optional desktop library loads lazily once per process via `pthread_once` and `dlopen(..., RTLD_NOW |
RTLD_LOCAL)` with verified Linux SONAMEs:

- **X11 stack:** `libX11.so.6`, `libXtst.so.6`, `libXi.so.6`, `libXext.so.6`, `libXcomposite.so.1`, and
  `libXrandr.so.2`. Always install a non-fatal `XSetErrorHandler` on every `Display*` (default Xlib exits
  on `BadWindow`), mapping `BadWindow`/`BadDrawable` to `ERR_WINDOW_NOT_FOUND (-6)`.
- **Wayland, PipeWire, EIS, and D-Bus:** `libwayland-client.so.0`, `libpipewire-0.3.so.0` (verified
  PipeWire 0.x SONAME; note R2 draft typo `0.0` corrected here), `libei.so.1` (verified `libei` SONAME),
  and `libdbus-1.so.3` (always call `dbus_connection_set_exit_on_disconnect(conn, FALSE)`). Missing
  libraries degrade cleanly to zeroed `doctor` capability flags or `ERR_*_UNAVAILABLE` status codes.

#### AT-SPI2 Snapshots, Password Redaction, and Stable Element IDs

- **Non-activating bus discovery:** Connect to `DBUS_SESSION_BUS_ADDRESS` (fallback
  `$XDG_RUNTIME_DIR/bus`). In `doctor_probe`, check `NameHasOwner("org.a11y.Bus")` and `AT_SPI_BUS_ADDRESS`
  presence only; never invoke `org.a11y.Bus.GetAddress()` when the bus launcher is unowned, because D-Bus
  activation spawns processes. During live reads, obtain the accessibility bus address and enumerate
  applications from `/org/a11y/atspi/accessible/root`.
- **Bulk cache with toolkit fallbacks:** Call `org.a11y.atspi.Cache.GetItems()` on `/org/a11y/atspi/cache`
  with a 2,000 ms outer deadline (pinning the exact positional tuple signature from the target distro's
  `at-spi2-core` XML into a contract test fixture before decoding).
  - **GTK 3:** upstream `at-spi2-core` implements `Cache.GetItems`, while chunked BFS fallback via
    `Accessible.GetChildren` and batched `Properties.GetAll` (4 to 8 in-flight calls, each timeout derived
    from remaining budget, never fixed sleeps) stays safe whenever an app or older toolkit omits or
    throttles cache entries. On budget exhaustion, emit partial tree with `truncated = 1` and exact
    `truncation_reason`.
  - **GTK 4:** supports `Cache.GetItems` and `AddAccessible`/`RemoveAccessible`; treat `DoAction` return
    values solely as "request sent" and require a fresh readback before claiming `confirmed`.
  - **Qt:** requires `QT_LINUX_ACCESSIBILITY_ALWAYS_ON=1` (Qt 6) or `QT_ACCESSIBILITY=1` (Qt 5); probe
    cache support per app and fall back to chunked BFS when absent.
  - **Chromium and Electron:** route web content to Rung 3 CDP (`echo_risk = true`); never issue whole-app
    `Cache.GetItems()` against Chromium.
- **In-C password redaction:** Whenever role is `ROLE_PASSWORD_TEXT` or state includes sensitive/protected,
  never call `Text.GetText`, `Value`, or `EditableText`, strip content from cached tuples before JSON
  serialization, emit `"value":"[redacted]"` and `"value_redacted":true`, and explicitly wipe temporary
  buffers before freeing.
- **Monotonic 53-bit `element_id` allocator:** Map `(unique_bus_name, object_path, lifecycle_generation)`
  monotonically from `1` within `[1, 2^53 - 1]`. Never recycle an ID after `Cache.RemoveAccessible`, bus
  owner change, or object disappearance. Before `ax_perform`, re-resolve the object on the accessibility
  bus and verify role and parent identity; return `ERR_ELEMENT_STALE (-13)` on any mismatch.

#### Wayland Portals, Restore Tokens, and X11 Fallback

- **Request-response discipline:** Subscribe to `org.freedesktop.portal.Request.Response` with a unique
  `handle_token` *before* calling any method on `org.freedesktop.portal.Desktop`. Map response `1`
  (canceled) to `ERR_PORTAL_GRANT_REQUIRED (-40)` (`portal_grant_required`).
- **Non-prompting wall:** `doctor_probe` and background reads never call `CreateSession`, `SelectSources`,
  `SelectDevices`, `Start`, or `OpenPipeWireRemote`. Only an explicit user-invoked command (`dracua setup
  --grant-portal`) may open a portal consent dialog. Report `portal_grant: "granted"` only while a live
  portal session FD is held, `"required"` on Wayland when no live session exists, `"denied"` only after an
  explicit user denial, and `"not_applicable"` on pure X11.
- **Restore tokens as credentials:** Store `persist_mode = 2` restore tokens solely under
  `$XDG_STATE_HOME/dracua/` (`0700` dir, `0600` file, atomic write), redact in memory as
  `[redacted-portal-token]`, never log or expose them in `doctor` or errors, and delete rejected tokens
  immediately.
- **RemoteDesktop v2 (EIS) and ScreenCast (PipeWire):** Attach the `ConnectToEIS` Unix FD to `libei`
  (`portal_eis` route; older portals fall back to D-Bus `portal_dbus`). Treat EIS as foreground-equivalent
  compositor input (never invent global window coordinates on Wayland). For ScreenCast, negotiate
  CPU-mappable `SPA_DATA_MemFd` (`BGRx`/`RGBx`/`BGRA`/`RGBA`) over `libpipewire` and encode JPEG; refuse
  DMA-BUF-only streams with `ERR_CAPTURE_UNAVAILABLE (-8)` rather than linking GBM/EGL. Map
  `EI_EVENT_DEVICE_PAUSED` and `InputCapture.Deactivated` immediately to `ERR_USER_INTERFERENCE (-16)`, and
  `EI_EVENT_DISCONNECT` to `ERR_PORTAL_GRANT_REQUIRED (-40)`.
- **Compositor support reality (to record in `docs/action-support.md`):** GNOME Mutter supports
  RemoteDesktop v2 EIS and ScreenCast without global window coordinates; KDE KWin supports EIS, ScreenCast,
  and restore tokens (verify MemFd negotiation); wlroots (`xdg-desktop-portal-wlr`) supports ScreenCast
  only and refuses input with `background_unavailable`.
- **X11 fallback:** Enumerate windows via `_NET_CLIENT_LIST_STACKING`, `_NET_WM_PID`, `_NET_FRAME_EXTENTS`,
  and RandR `XRRGetMonitors`. Route `XTest` through `dracua_linux_foreground_event` (`x11_xtest`,
  foreground-equivalent, refused under `background_only` on a host desktop). Keep `dracua_linux_bg_event`
  returning `ERR_BACKGROUND_UNAVAILABLE (-7)` by default until an explicit `x11_send_event` contract route
  is measured. Count human input via XInput2 (`XI_RawKeyPress | XI_RawButtonPress`) after excluding `XTEST`
  virtual slave `sourceid`s so dracua never self-counts. Capture via `XCompositeNameWindowPixmap` +
  `XShmGetImage` (on a private `Display*` worker with timeout, or `xcb_shm_get_image` + `poll()`).

---

### 1.4 Cross-Platform Tier 1 Testing and CI Gate Matrix

To keep macOS developer workflows and `./scripts/check.sh` fast and unbroken while verifying Windows and
Linux continuously:

| Check / Runner | Runs On | What It Proves |
|---|---|---|
| **`G2-FFI-WINDOWS` (header + pure core)** | Local macOS and planned `.github/` macOS/Windows CI | Header include purity, `clang -x c -std=c11 -Wall -Wextra -Werror -fsyntax-only`, ABI version parity, 3-way symbol parity (header, `package.blood`, `native.blood`), and compilation plus execution of `dracua_windows_core.c` unit tests (and `sizeof`/`offsetof` layout checks) |
| **`G2-FFI-WINDOWS` (native shim)** | Planned Windows CI (`windows-latest`) | Full `clang`/`clang-cl` build of `dracua_windows_shim.cpp`, object export diff (`llvm-nm`/`dumpbin`), `blood check`, `blood lint`, `blood test`, and headless Session-0 invariant-only ABI smoke tests |
| **`G2-FFI-LINUX` (header + pure core)** | Local macOS and planned `.github/` macOS/Linux CI | Header include purity, `clang -x c -std=c11 -Wall -Wextra -Werror -fsyntax-only`, ABI version parity, 3-way symbol parity, and compilation plus execution of `dracua_linux_core.c` unit tests (53-bit allocator, `ROLE_PASSWORD_TEXT` redaction, buffer protocol, and layout sizes) |
| **`G2-FFI-LINUX` (native shim + `Xvfb`)** | Planned Linux CI (`ubuntu-latest`) | Full C11 compile of `ffi/linux/*.c`, `nm` export diff, `blood check`, `blood lint`, `blood test`, plus `xvfb-run -a -s "-screen 0 1280x800x24 -nolisten tcp +extension RANDR +extension MIT-SHM +extension XTEST"` and `dbus-run-session` + `at-spi-bus-launcher` integration tests against tiny GTK 3 and GTK 4 fixture apps (polling AT-SPI registry, zero sleeps) |
| **Pure Blood platform decoders** | Local macOS and planned `.github/` 3-OS CI | `ffi/windows/platform_tests.blood` and `ffi/linux/platform_tests.blood` test canned window/element JSON, mixed-scale DPI round trips, UIPI RID logic, portal state transitions, restore-token redaction, and doctor env parsing with `std.sys.Clock.Fixed` and `std.tasks.Tasks.Deterministic` |

**Blood `0.0.26` workspace isolation rule:** Before adding `ffi/windows` or `ffi/linux` to root
`workspace.blood`, verify whether `blood --json check` on macOS skips compiling `Ffi.windows` and
`Ffi.linux` `c_sources`. If Blood compiles foreign `c_sources` unconditionally or links foreign `Native`
symbols during `blood test`, keep OS-specific `ffi/*` packages wired via target-guarded platform roots and
CI workspace overlays while running pure Blood decoder tests on every host OS. Never loosen `G1` or `G2`
to work around a link mismatch.

---

## 2. Execution Substrates and `SubstrateManager` (`#18`)

### 2.1 Contract-First Schema Updates and George's Locked Option 3 Ruling (`#47`)

`contract/schema.json` locks the substrate contract and George's Option 3 `guest_hid` ruling:

1. **Substrate enum values:** `ExecutionSubstrate` includes `"host_desktop"`, `"virtual_display"`,
   `"second_aqua_session"`, `"headless_vm"`, `"xvfb"`, and `"headless_wayland"`. Note that
   `allow_virtual_display` defaults to `true` in `contract/schema.json` (and is explicitly checked when
   acquiring a `virtual_display` lease).
2. **Locked Option 3 `guest_hid` opt-in (`CapabilityManifest` only):**
   - `guest_hid` (boolean, default `false`) exists strictly on `CapabilityManifest` at session creation time
     and is forbidden on `ActionStep` and `ComputerToolRequest`.
   - Schema `if`/`then` validation enforces that `guest_hid: true` is valid **only** when
     `execution_substrate == "headless_vm"`. Any manifest requesting `guest_hid: true` on `host_desktop`,
     `virtual_display`, `second_aqua_session`, `xvfb`, or `headless_wayland` fails schema and policy checks.
   - **Host `background_only: true` never bends:** `rung_ceiling` remains capped at `rung1..rung3` when
     `background_only: true`. On `headless_vm` with `guest_hid: false` (default), Rung 4 stays refused
     under `background_only: true`. With `guest_hid: true`, the ladder still tries Rungs 1–3 first, allows
     guest-local Rung 4 only when Rungs 1–3 cannot execute, still enforces guest window identity/bounds
     re-checks, rate limits, and destructive confirmations (`destructive_confirmation_required` is never
     bypassed), and immediately pauses `guest_hid` (`guest_hid_paused = true`) with `user_interference` on
     human takeover until explicitly resumed.
3. **Substrate refusal codes:** `RefusalCode` includes `substrate_unavailable` and
   `substrate_limit_exceeded` so missing SPIs, non-APFS volumes, or the 2-VM macOS cap fail closed with
   honest codes.

### 2.2 Pure Core `Substrates` Service (`dracua.core`, `caps: []`)

`packages/core/substrates.blood` lives in pure `dracua.core` with zero host `needs` and zero `ffi:`:

```blood
@derive(Eq, Show)
pub struct SubstrateSpec {
    pub lease_id: u64 = 0
    pub session_id: str
    pub session_label: str
    pub kind: ExecutionSubstrate
    pub width_points: u64 = 1920
    pub height_points: u64 = 1080
    pub scale: f64 = 1.0
    pub guest_hid: bool = false
    pub guest_image: Option<str> = .None
    pub ttl_ms: u64 = 900_000
}

@derive(Eq, Show, std.Json)
pub struct SubstrateLease {
    pub lease_id: u64
    pub session_id: str
    pub session_label: str
    pub kind: ExecutionSubstrate
    pub state: SubstrateState = .Active
    pub display_ids: Vec<str> = []
    pub display_generation: u64 = 0
    pub guest_hid: bool = false
    pub guest_hid_paused: bool = false
    pub shares_host_hid: bool = true
    pub configure_display_origin_forbidden: bool = false
    pub created_mono_ms: u64 = 0
    pub expires_mono_ms: u64 = 0
    @std.Json(omit_empty) pub vsock_endpoint: Option<str> = .None
    @std.Json(omit_empty) pub clone_path: Option<str> = .None
}

@derive(Copy, Eq, Show)
pub struct SubstrateCapabilities {
    pub visuals_isolated: bool
    pub capture_isolated: bool
    pub host_input_isolated: bool
    pub shares_host_hid: bool
    pub guest_hid_supported: bool
}

pub service Substrates {
    fn acquire(spec: SubstrateSpec, now_mono_ms: u64) -> Result<SubstrateLease, SubstrateError>;
    fn release(lease_id: u64) -> Result<bool, SubstrateError>;
    fn renew(lease_id: u64, new_expires_mono_ms: u64) -> Result<SubstrateLease, SubstrateError>;
    fn pause_guest_hid(lease_id: u64) -> Result<SubstrateLease, SubstrateError>;
    fn resume_guest_hid(lease_id: u64) -> Result<SubstrateLease, SubstrateError>;
    fn health(kind: ExecutionSubstrate) -> SubstrateHealth;
    fn reap_orphans(now_mono_ms: u64) -> u64;
    fn capabilities(kind: ExecutionSubstrate) -> SubstrateCapabilities;
}
```

- **Pure policy helpers:** `substrate_capabilities(kind)` marks `guest_hid_supported: true` only for
  `HeadlessVm`, marks `shares_host_hid: true` for `HostDesktop`, `VirtualDisplay`, and `SecondAquaSession`
  (because console switching takes over the host console), and marks `host_input_isolated: true` with
  `guest_hid_supported: false` for Linux `Xvfb` and `HeadlessWayland`. `validate_substrate_manifest(m)`
  enforces Option 3 `guest_hid` rules and `allow_virtual_display` (which defaults to `true` in
  `contract/schema.json`), and `substrate_lease_expired(lease, now_mono_ms)` checks monotonic expiry.
- **Ladder and Option 3 gating:** `select_rung` always tries Rungs 1 through 3 before considering guest-local
  Rung 4 on `HeadlessVm` with `guest_hid: true`. `evaluate_policy` and `run_step` enforce `guest_hid_paused`
  takeover gating, window identity/bounds checks, rate limits, and destructive confirmations uniformly across
  every substrate.
- **Deterministic fakes:** `FakeSubstrates` (`packages/core/substrates.blood`) injects deterministic lease
  IDs, missing-SPI and 2-VM quota failures, `pause_guest_hid`/`resume_guest_hid`, expiry, and orphan reaping.

### 2.3 Daemon `SubstrateManager` Lifecycle (`dracua.daemon`)

Add `packages/daemon/substrates.blood` mirroring `DesktopLeaseManager` (`packages/daemon/leases.blood`):

- **Daemon-owned leases:** `SessionStore.create_session` acquires the substrate *before* marking a session
  `Active`; acquisition failure leaves no active session. CLI processes never own a virtual display, VM, or
  headless display server directly.
- **Renewal and monotonic watchdog:** `SubstrateManager.renew` updates `expires_mono_ms` on every
  authorized `inspect`, `capture`, `act`, and heartbeat. `SubstrateManager.tick` runs on the daemon poll
  loop and releases expired leases immediately.
- **Ordered teardown and panic reap:** `SessionStore.close` revokes all session tokens first, then calls
  `SubstrateManager.release_session` so no in-flight call can target a dying substrate. `panic_stop` and
  `stop --panic` synchronously release every lease (with deadlines) and run `reap_orphans()`.
- **Crash recovery journal:** Persist a `0600` write-ahead lease journal in the daemon runtime directory
  (`lease_id`, `session_id`, `native_display_id` or VM clone path, descriptor serial or child PID plus
  start time, daemon PID plus start time, and state). On startup before serving, `reap_orphans()`
  reconciles the journal against live OS state (`CGGetOnlineDisplayList`, APFS clone directories, or
  verified `/proc/<pid>/stat` start times), deletes stale resources, marks stuck displays `Orphaned` for
  `dracua doctor`, and fails closed for new acquisitions of that kind until resolved.
- **Global `display_generation` and session scoping:** Adding or removing a virtual display changes
  `Displays.generation()`, invalidating stale views with `display_layout_changed`. For `VirtualDisplay`
  sessions, session-scoped `Windows` and `Displays` expose only windows on the leased display IDs so a
  session can never bind a host window token by ID.

### 2.4 Honest Isolation Matrix

| Substrate | Visual and Capture Isolation | Host Pointer, HID, and Focus Isolation | TCC, Keychain, Clipboard, and FS Isolation | GPU Fidelity | Ephemeral Cost | Rung 4 Under `background_only: true` |
|---|---|---|---|---|---|---|
| `HostDesktop` | None | None | None | Native | Instant | **Blocked** (hard wall) |
| `VirtualDisplay` (macOS `CGVirtualDisplay`) | Windows and `SCScreenshotManager` content hidden from physical screens; host `SCShareableContent` still lists all windows (daemon filters by lease) | **None:** shares host pointer, single HID queue, frontmost app, menu bar, and host-wide `human_events` | **None:** shares host Aqua user, TCC DB, clipboard, keychain, and filesystem | Native full fidelity; occluded windows stay live | Fast (~200 ms lease); serialized and rate-limited | **Blocked** (still touches host HID; safe for Rung 1, verified Rung 2, and capture only) |
| `HeadlessVm` (Apple `Virtualization.framework`) | Complete: zero host windows (`VZVirtualMachineView` never created); capture runs inside guest | **Complete:** isolated guest OS, pointer, focus, and HID queue; zero host cursor movement | **Complete:** separate guest OS, guest TCC, no shared clipboard or host dir, offline or NAT only | macOS guest paravirtualized Metal (pin macOS 15; 26/27 fail compositing); Linux guest 2D virtio | Instant APFS CoW disk clone (`clonefile(2)`); boot latency; **2-VM macOS EULA cap** | **Blocked by default (`guest_hid: false`)**; creation-time `guest_hid: true` allows guest-local Rung 4 after Rungs 1–3 fail, with takeover pause (`user_interference`) and full destructive confirmation |
| `SecondAquaSession` | Separate Aqua console; switching consoles displaces the user unless on dedicated headless Mac | **Not isolated from host console:** console switch takes over the host and inactive sessions may throttle | Separate TCC/keychain/home only if distinct macOS user | Native full fidelity | Pre-provisioned operator setup only (no silent public API) | **Blocked** (`guest_hid: true` forbidden; never loosens `background_only: true`) |
| Linux `Xvfb` / `HeadlessWayland` (`weston` / `cage`) | Complete: isolated display socket and private D-Bus / AT-SPI bus | **Complete:** `XTest` or `wlr-virtual-pointer`/`zwp_virtual_keyboard_v1` targets only the headless server | Separate display/AT-SPI namespace; process shares host user unless sandboxed | Mesa software (`llvmpipe`/`pixman`) by default | Fast process spawn; `PR_SET_PDEATHSIG` cleanup | **Blocked under `background_only: true`** (`guest_hid: true` is restricted strictly to `headless_vm`) |

### 2.5 Platform Substrate Implementation Locks

- **macOS `CGVirtualDisplay` (private SPI, fail-closed):** Load all four classes
  (`CGVirtualDisplayDescriptor`, `CGVirtualDisplayMode`, `CGVirtualDisplaySettings`, and `CGVirtualDisplay`)
  via `NSClassFromString` and check every required selector via `respondsToSelector:` before reporting
  available. Define zero Objective-C classes and zero block literals in `dracua_macos_shim.m` (preserving
  `G2-FFI-MACOS`). **Never call `CGConfigureDisplayOrigin` or a `CGDisplayConfigRef` begin/commit cycle**
  on a virtual display, because it poisons later creations to zero bounds. Let WindowServer choose initial
  placement, read live bounds via `CGDisplayBounds`, launch session-owned non-activating app instances
  (`NSWorkspace.OpenConfiguration`), move windows via verified AX `set_frame`, record original frames in
  the lease journal, restore moved pre-existing windows on release, and verify the display ID disappears
  from `CGGetOnlineDisplayList` before clearing the journal.
- **macOS Apple `Virtualization.framework` (`HeadlessVm`):** Link public `"Virtualization"` in
  `ffi/macos/package.blood`. Keep immutable read-only golden images on internal APFS (pin macOS guests to
  Sequoia / pre-26 due to macOS 26 and 27 guest window compositing failures; Linux guests boot via
  `VZLinuxBootLoader`). Clone root disk and `VZMacAuxiliaryStorage` per lease with `clonefile(2)` (fail
  closed on non-APFS; never fall back to full copies), mint a fresh `VZMacMachineIdentifier` per lease, and
  communicate exclusively over `VZVirtioSocketDevice` (`vsock`, newline JSON, 4 MiB cap, random per-lease
  seed token). Pack the lease slot into the high bits of guest `window_id` and prefix guest displays as
  `vm<lease_id>:<guest_display_id>` so the host daemon remains the single `TokenRegistry` and policy
  authority. Enforce Apple's two-macOS-VM concurrency limit across all daemons with a system-wide `flock`
  lockfile and slot directory (`~/Library/Caches/dracua/vm-macos.lock`). Reset equals stop, delete clone
  directory, and create a fresh CoW clone.
- **Linux headless substrates:** Allocate `Xvfb` displays atomically with `Xvfb -displayfd <fd>`, `-nolisten
  tcp`, and a per-lease random `XAUTHORITY` in a `0700` directory alongside a private D-Bus and AT-SPI
  session bus. For headless Wayland, spawn `weston --backend=headless-backend.so` or `cage`
  (`WLR_BACKENDS=headless`, `WLR_RENDERER=pixman`, `WLR_LIBINPUT_NO_DEVICES=1`) under a short
  `XDG_RUNTIME_DIR` path (strictly under the 108-byte Unix socket cap). Spawn every server in its own
  process group with `PR_SET_PDEATHSIG(SIGTERM)` and verify `/proc/<pid>/stat` start times before reaping.

---

## 3. `Dracua.app` Architecture Decision (`#19`)

### 3.1 Evidence-Locked Verdict: Thin Native Swift/AppKit Host

**Decision:** Build `Dracua.app` in `apps/Dracua/` as a **thin native Swift/AppKit menu-bar host**
(`com.dracua.app`, `LSUIElement = true`, hardened runtime) communicating with the Blood `dracua daemon`
over its local `0600` Unix socket (and optional Phase 3 `include/dracua_abi.h` bindings). Reject pure
Blood `0.0.26` `pkg/ui` as the Phase 4 host, and defer any optional Blood GPU replay canvas until after
`v1.0.0`.

#### Verified Blood `0.0.26` `pkg/ui` Capability Audit

Inspected directly against `~/.blood/toolchains/v0.0.26/share/guide/ui.md` and `~/.blood/toolchains/v0.0.26/share/skill/pkg.sig`:

| Required Phase 4 Surface | Blood `0.0.26` `pkg/ui` / `ui.app` / `ui.desktop` Reality | Verdict |
|---|---|---|
| Menu-bar status item (`NSStatusItem`) and anchored popover | **Absent.** `ui.WindowKind` supports only `Standard`, `FloatingPanel`, and `OverlayHud`; `ui.desktop` covers dialogs, links, Dock badges, notifications, stored credentials, and clipboard only | Blocking gap |
| Non-activating floating overlay across Spaces and full-screen (`NSPanel`) | **Partial.** `FloatingPanel` and `OverlayHud` expose `ignores_mouse` and window levels behind conditional `HostCap`s, without AppKit `NSPanel` collection behavior | Insufficient |
| Persistent `.app` bundle, `Info.plist`, `LSUIElement`, Developer ID signing, and notarization | **Absent.** Blood emits ad-hoc linker-signed executables; runtime `set_dock_icon_visible` is no substitute for a signed `.app` bundle, which macOS 26.1+ requires for Screen Recording and macOS 27 requires for stable TCC | Blocking gap |
| Live `SCStream` peek-in preview | **Absent.** No ScreenCaptureKit streaming API; only texture upload or unsafe `bind_external` | Blocking gap |
| Launch at login (`SMAppService`) | **Absent.** Zero login-item or launch-agent APIs in `pkg.sig` | Blocking gap |
| Global panic hotkey with no key window | **Conditional and unverified.** `Window.register_hotkey` is gated on `HostCap.Hotkeys` and unverified without a key window | Risky |
| Screen-share privacy for approval dialogs | **Present** (`screen_share_private`), matched by native `NSWindow.sharingType = .none` (must be tested live against ScreenCaptureKit on current macOS before relying on it for approval-dialog privacy) | Needs verification |

Keeping `Dracua.app` a thin AppKit container enforces the blueprint boundary ("`Dracua.app` contains no
automation of its own"): every policy check, linear view handle, approval receipt, schedule execution, and
in-memory redaction wall remains inside Blood (`dracua.core` and `dracua.daemon`).

### 3.2 Hard Prerequisites Before Creating `apps/Dracua/`

1. **Concurrent daemon IPC and priority panic path (`#26`):** `serve_unix_socket`
   (`packages/daemon/ipc.blood:437`) currently serves one accepted connection serially, so an active `act`
   or `wait` call blocks a panic stop behind it. Upgrade daemon IPC to concurrent connection handling (or a
   dedicated high-priority control/panic socket) with read deadlines and cancellation checkpoints before
   dispatch and inside wait loops so global panic stop is truly instant under load.
2. **Trusted human-approval channel:** `HumanApproval` (`packages/daemon/sessions.blood:184`) deliberately
   omits `std.Json`, and normal RPC/MCP refuses `grant_foreground*` and `grant_destructive*`. Expose a
   separate local human-facing channel (an XPC service inside `Dracua.app` or a dedicated `0600` control
   socket verifying peer UID plus code-signing audit token) that converts an explicit click on **Approve
   once** into `HumanApproval.record(.MenuBar, user, wall_ms())` -> `grant_foreground_once` /
   `grant_destructive_once`. Never expose self-grant to MCP or normal RPC, and never add an "always allow
   foreground" toggle.
3. **Contract-first RPC schemas (`#28`):** Define `SessionSummary` (currently internal to
   `packages/daemon/sessions.blood`), `ApprovalRequest`, `ApprovalDecision`, `Schedule`, `ScheduleRun`,
   `TrajectoryEvent`, secret-step redaction-mask events, and daemon RPC request/response envelopes in
   `contract/schema.json` with valid and invalid fixtures before coding `apps/Dracua/`.
4. **Native-app rule amendment:** Amend `.agents/rules/macos-ffi.md` in the first Phase 4 PR to authorize
   `apps/Dracua/` as the Swift/AppKit shell home while reiterating that zero automation, AX traversal, or
   policy logic may live in `apps/Dracua/`.

### 3.3 Phase 4 Module Map (`apps/Dracua/`)

| Module | Location | Responsibility | Key Constraints and Existing Hooks |
|---|---|---|---|
| **Bundle host and signing** | `apps/Dracua/App/` | `com.dracua.app`, `LSUIElement = true`, hardened runtime, `SMAppService` launch-at-login, inside-out signing (never `--deep`), reject `cdhash` | Extends `ffi/macos/codesign.sh`; single persistent TCC identity (DRC-32, DRC-35) |
| **Permissions and daemon host** | `apps/Dracua/PermissionsController.swift` | Own/launch embedded daemon or XPC helper under `Dracua.app`'s TCC identity; render `PermissionReport` (`accessibility_scope`, `authorized_targets_missing`, `screen_recording`, `direct_capture`, `codesign_requirement_kind`, and `responsible_bundle_id`) | Verify macOS 27.3 nested-helper per-app Accessibility attribution before finalizing XPC vs. in-process helper |
| **Menu-bar host** | `apps/Dracua/StatusItemController.swift` | `NSStatusItem` badge (idle, active sessions, approval pending, panic) plus popover listing health, sessions, schedules, permissions, replay, and quit | Zero policy mutation locally; sends commands to daemon |
| **Daemon client** | `apps/Dracua/DaemonClient.swift` | Local `0600` Unix socket newline-JSON client (and optional `dracua_abi.h` bindings) with auto-reconnect after daemon restart | Tested against a deterministic fake daemon in Tier 1 XCTests |
| **Human-approval dialog** | `apps/Dracua/ApprovalController.swift` | Screen-share-private `NSPanel` (`sharingType = .none`) showing session label, caller, target app/window, exact Rung 4 or destructive scope, 30 s countdown (`DEFAULT_GRANT_TTL_MS`), **Approve once**, and **Deny** | Uses trusted approval channel only; single-use expiring grant |
| **Per-app allowlist editor** | `apps/Dracua/AllowlistController.swift` | Edit session `allow_apps`, `deny_apps`, `rung_ceiling`, and `background_only`, plus display missing macOS 27.3 authorized apps | Applies on the next action step (DRC-33) |
| **Live peek-in** | `apps/Dracua/PeekInController.swift` | Human-only single-window `SCStream` + `SCContentFilter` viewer with LIVE badge, pause/stop, and in-memory redaction mask driven by daemon secret-step events | Never feeds frames to any agent; daemon one-shot `SCScreenshotManager` stays the only agent capture path |
| **Takeover cursor and badge overlay** | `apps/Dracua/OverlayController.swift` | Non-activating `NSPanel` across Spaces and full-screen (`ignoresMouseEvents` for badge) showing active live-cursor owner (`DesktopLeaseManager`), session label, **Take over**, and explicit **Hand back** | Enforces "the user wins": interference stops the action and never switches the user's app back |
| **Schedules** | `packages/daemon/schedules.blood` + `apps/Dracua/ScheduleController.swift` | Blood daemon `ScheduleRunner` (using `pkg/schedule` or std clock, deterministic fake-clock tests, owner-only persistence) plus native UI for labeled scheduled sessions | Each run opens its own labeled session with its own `CapabilityManifest`; panic cancels pending runs (DRC-34) |
| **Visual trajectory replay viewer** | `apps/Dracua/ReplayController.swift` | Strictly read-only timeline over `#14` redacted trajectories: step index, op, rung, outcome, evidence diff, refusal/escalation, duration, redacted args, and optional `redacted_only` images | Never re-executes actions; raw secrets never exist on disk |
| **Global panic stop** | `apps/Dracua/PanicHotkeyController.swift` | Carbon `RegisterEventHotKey` global chord plus menu item and overlay button calling priority panic path; renders `PanicReport` (`sessions`, `tokens`, `leases`, `browsers`, and planned `substrates` field) | Works with no key window and while long actions run |
| **App gate and tests** | `apps/Dracua/Tests/` + `G4-APP-BUNDLE` | Fake-daemon XCTests (reconnect, approvals, panic, allowlist, schedules, replay) plus gate asserting `Info.plist`, non-`cdhash` requirement, zero automation code, and zero stray media/fonts | Tier 2 live permission checks stay MANUAL with dates in `docs/action-support.md` |

---

## 4. Promo Kit, Milestone Videos, and Owner-Only Launch Plan (`#22`)

### 4.1 Locked Visual, Audio, and Repository Rules

All promo deliverables follow George's `special-attraction/docs/style-guide.md` and `docs/RESEARCH-SYNTHESIS.md`
sections 6 and 7:

- **Locked v3 palette (zero pure white):** Background `#0A0A0C` (plain black when only words remain),
  elevated/inset `#171418` and `#100E12`, ivory text `#F4E9D4`, supporting `#D7C5A4` and `#AAA49D`, main red
  `#D40828`, lit caption red `#E0263F` (videos only), antique gold `#B08A46` and `#D2B66F` (light use), and
  faint radial glow `rgba(212, 8, 40, 0.18)`. Pure white (`#fff`, `#ffffff`, `rgb(255,255,255)`) and retired
  v1/v2 tokens (`#B50C24`, `#990D20`, `#E00724`, `#F0E7D4`) are forbidden. Every `special-attraction/studio`
  spec for dracua must explicitly override `THEME` to v3 RGB values `(244, 233, 212)`, `(212, 8, 40)`, and
  `(224, 38, 63)`.
- **Typography:** Big words use uppercase **League Gothic** (two words maximum per slam); captions use
  **Inter Bold** (82 wide, 76 tall, minimum 57; 3 to 5 words per line; one word lit at a time in `#E0263F`;
  never repeats a big word and never shares screen time with a big phrase); small labels and handles use
  **Inter Medium** with 17% tracking. The `georgesamuelson.com` wordmark is always lowercase and rendered
  from an approved raster picture (`.com` in red). **Never copy, ship, commit, or embed the draft font
  file**; draft-font hit words appear only as pre-rendered raster artwork.
- **Wolf mark and endings:** Use only finished Slim wolf files (`r17` or `r26`) with ivory eyes; **never
  redraw, recolor, or stretch the wolf**. Default endings are `Wide B - website.png` (1920x1080) and
  `Tall B - website.png` (1080x1920).
  - *Full videos:* Wide question card `WHAT SHOULD WE MAKE QUIT NEXT?` (~2 s) -> George's sign-off over
    slow-blink wolf eyes with `Wolf - quick growl.wav` (hit at 0.55 s) -> logo slam to `Wide B` (~3 s),
    zero black gap.
  - *Short clips:* 0.75 s wolf eyes stare (no blink) -> hit with quick growl -> 1.8 s `Tall B`; omit the
    sign-off and question card.
- **Audio:** Zero music. Use only iCloud brand-kit sound effects (`Trailer hit.wav`, `Wolf - quick growl.wav`,
  and `Wolf - slow growl.wav`, staying outside git). Mix around **-16 LUFS** with peaks under **-1.5 dB**,
  1 to 2 big hits in shorts and at most 3 in full videos, soft thud pairs elsewhere, slow fade on big hits,
  and mandatory phone-speaker review.
- **Repository and site hygiene:** Store every working cut, card, sound file, and render in a local folder
  outside git (for example, `~/Movies/Dracua promo/`). Commit zero media outside `site/assets/`
  (`X5-HYGIENE` and `S1-SITE`). Before filming the site for M2, update `site/index.html` from its Phase 1
  copy to match shipped reality while keeping its permanent "Simulated from static contract fixtures"
  disclosure visible on screen. Never use "Recorded with Screenmail" in dracua promos.

### 4.2 Promo Kit (`DRC-36`) and Milestone Video Storyboards (`DRC-37` to `DRC-40`)

**Promo kit deliverables (off-repo):** Wide B and Tall B endings plus wolf-eyes clips, four static promo
card sizes (`1200x630`, `1280x720`, `1080x1080`, and `1080x1920`, max two lines / five words, one real
dracua screen, nothing in bottom right, checked at 168 px wide), two YouTube thumbnails (`1280x720`),
1920x1080 chapter lower thirds, OFL-only editing font bundle (League Gothic and Inter), and a verified copy
sheet. Deliver one card, one 8 to 12 s sample clip, and one thumbnail mock for George's sign-off before
producing full cuts.

| Milestone | Issue / Format | Hard Prerequisites | On-Screen Proof Beats (4–6 s per shot; zoom to action, never full desktop) | Ending Cut |
|---|---|---|---|---|
| **M1: Phase 1 Core Driver** | `DRC-37`, vertical `1080x1920` (~27 s) | `#2` / `DRC-15` live disposable TextEdit Tier 2 run authorized by George (hold live shots until then; never fake footage) | `CONFIRMED.` on real TextEdit AX press with `activation_detected: false` -> `REFUSED.` on `background_only` Rung 4 request (exit 2) -> split proof of `confirmed` vs. `suspected_noop` (`stable_samples: 2`) -> real `dracua version` (`Blood 0.0.26`, `MIT`) | 0.75 s wolf stare + quick growl + 1.8 s `Tall B` |
| **M2: Phase 2 Agent-Ready + Site** | `DRC-38`, wide `1920x1080` (~3 min) + vertical short (~25 s) | `DRC-23` release readiness + synced `site/` (with visible simulation disclosure) | One-line "what is that?" opener -> 3 MCP tools under 18 KB -> `dracua setup --json` read-only MCP snippet -> real `apps` + text-only `computer` snapshot (`image_bytes: 0`) + background `ax_press` -> isolated Rung 3 CDP browser call -> site ladder, refusal, and schema demo | Wide: question card -> sign-off + slow blink -> `Wide B`; Short: `Tall B` stare |
| **M3: Phase 3 Multi-Session** | `DRC-39`, vertical `1080x1920` (~27 s; wide optional if 3-OS CI green) | `DRC-24`, `DRC-25`, and `DRC-30` (claim 3-OS CI only if actually passing) | `dracua ps --json` with two labeled sessions (`alpha` and `beta`) -> `live_cursor_locked` refusal -> `--secret-stdin` typed secret rendered as `[redacted]` in trajectory JSON (`"redacted": true`) -> passing CI matrix or Tier 1 count | 0.75 s wolf stare + quick growl + 1.8 s `Tall B` |
| **M4: Phase 4 `Dracua.app`** | `DRC-40`, wide `1920x1080` (3–5 min) + 4 vertical shorts (20–30 s each) | `DRC-35` signed and notarized `v1.0.0` `Dracua.app` | Menu-bar popover -> one-time signed TCC host (`doctor`, no prompts) -> live `SCStream` peek-in with secret mask -> human takeover (`user_interference`, no app switch-back, **Hand back**) -> allowlist edit + screen-share-private one-shot approval dialog -> schedules + read-only replay -> global panic hotkey zeroing `PanicReport`. Four shorts: `ONE APP HOLDS THE KEYS`, `WATCH IT WORK`, `IT ASKS YOU FIRST`, and `STOP EVERYTHING` | Wide: question card -> sign-off + slow blink -> `Wide B`; Shorts: `Tall B` stare |

### 4.3 QA Gates, Owner-Only Publishing, and Open Decisions for George

- **Independent QA before George reviews:** Someone other than the editor runs four checks on every cut:
  words vs. captions (`transcript_check.py`), privacy and `PRIVATE` boxes (`privacy_check.py`), sound
  (`quiet_points.py`, `join_check.py`, `-16 LUFS`, peaks `< -1.5 dB`, and phone speaker), and edges/safe
  zones (`word_edges.py`, 168 px thumbnail test, tall safe margins clearing top 8%, bottom 26%, and
  lower-right 15%, captions at `1300–1395 px`).
- **Owner-only publishing:** Agents draft locally only. **George approves every sample and posts everything
  himself.** Copy uses US English, Oxford commas, verified facts only, zero hashtags, zero release dates,
  and no "stay tuned", "like", "comment", or "share" prompts.
- **Six open decisions waiting on George before final edit specs lock:**
  1. Voiceover and sign-off recording (George's voice leads per style guide; confirm whether any short runs
     captions-only).
  2. Approval of big-word copy for M1 through M4.
  3. Tall question-card ruling (currently undecided; full wide videos use the locked Wide question card,
     while shorts omit it).
  4. On-camera appearance (real footage in a round red-ringed frame, zero AI face edits) vs. screen-only
     cuts with voiceover.
  5. Confirmation of the four M4 vertical short titles and winning thumbnail variant.
  6. Posting order and whether the Phase 2 site ships with George's finished website font (`DRC-20`) before
     filming M2.

---

## 5. Sequenced Phase 3 Wave 2 and Phase 4 Execution Plan

### 5.1 Dependencies on Active Wave 3A, 3B, and 3C Worktrees

| Upstream Stream | Active Branch / Issues | Unlocked Downstream Slices |
|---|---|---|
| **Wave 3A** | `claude/p3-macos-abi-complete` (`#1`, `#30`, `#31`) | Finalized macOS ABI v4 (`dracua_macos_fg_event` and `dracua_macos_set_window_frame`), C shim unit harness, and event semantics before macOS ABI v5 (`CGVirtualDisplay`) lands |
| **Wave 3B** | `antigravity/p3-live-cdp` (`#11`, `#42`, `#43`, `#44`) | Completes live Rung 3 Browser CDP transport and viewport mapping shared across macOS, Windows, and Linux Chromium/Electron surfaces |
| **Wave 3C** | `antigravity/p3-trajectories-cabi` (`#14`, `#15`) | Ships redacted trajectory storage/replay (required by `ReplayController` and M3) and versioned `dracua_abi.h` static/cdylib builds (optional linking for `Dracua.app`) |
| **Phase 2 Hygiene** | `#26` (concurrent IPC + deadlines), `#28` (daemon RPC schemas) | Mandatory foundation before `SubstrateManager` watchdog and `Dracua.app` instant panic stop |

### 5.2 Disjoint PR Slices (< 1,000 Added Lines Each)

Every parallel slice owns disjoint package and FFI directories; shared gate hooks (`scripts/check.sh` and
`scripts/gate/selftest.sh`) and `docs/action-support.md` updates are append-only and rebase cleanly in
sequence.

| Slice | Issues | Disjoint File Ownership | Est. Size | Prerequisites | Model Routing (Build / Single Review) | Verification Gate |
|---|---|---|---|---|---|---|
| **P3-W2-0** | `#26`, `#28`, `#18` | `contract/schema.json`, `contract/fixtures/**`, `packages/core/enums.blood`, `packages/core/types.blood`, `packages/daemon/ipc.blood`, `packages/daemon/daemon_tests.blood` | ~650 | Wave 3C merged | Neon High / Opus 5.6 | `./scripts/check.sh` (`FAILS: 0`), concurrent panic-under-load Tier 1 test |
| **P3-W2-1** | `#18` | `packages/core/substrate.blood`, `packages/core/fakes.blood`, `packages/core/ladder.blood`, `packages/daemon/substrates.blood`, `packages/daemon/sessions.blood` | ~700 | P3-W2-0 | Neon High / Opus 5.6 | `./scripts/check.sh` (`FAILS: 0`), deterministic lease/watchdog/panic-reap and `caps: []` tests |
| **P3-W2-2** | `#18` | `ffi/macos/dracua_macos_abi.h`, `ffi/macos/dracua_macos_shim.m`, `ffi/macos/package.blood`, `ffi/macos/native.blood`, `ffi/macos/platform.blood`, `ffi/macos/platform_tests.blood` | ~750 | Wave 3A, P3-W2-1 | Opus 5.6 Medium / separate `gemini-4-neon` | `./scripts/check.sh` (`G2-FFI-MACOS` ABI v5, `FAILS: 0`), zero `CGConfigureDisplayOrigin` check |
| **P3-W2-3** | `#18` | `ffi/macos/dracua_macos_vm.m`, `ffi/macos/package.blood`, `packages/daemon/vm_proxy.blood` | ~850 | P3-W2-2 | Opus 5.6 Medium (Obj-C) + Neon High (proxy) / cross-family | `./scripts/check.sh` (`FAILS: 0`), fake-vsock + 2-VM `flock` Tier 1 tests |
| **P3-W2-4** | `#16` | `ffi/windows/dracua_windows_abi.h`, `ffi/windows/dracua_windows_core.c`, `ffi/windows/package.blood`, `ffi/windows/native.blood`, `ffi/windows/platform.blood`, `ffi/windows/platform_tests.blood`, `scripts/gate/ffi-windows.sh` (+ append hooks in `scripts/check.sh`, `selftest.sh`) | ~900 | P3-W2-0 | Opus 5.6 Medium (C11/ABI) + Neon High (Blood decoder) / cross-family | `./scripts/check.sh` (`G2-FFI-WINDOWS`, `FAILS: 0`) + `selftest.sh` locally on macOS and in planned `.github/` macOS CI |
| **P3-W2-5** | `#16` | `ffi/windows/dracua_windows_shim.cpp`, `.github/workflows/windows-ci.yml`, `docs/action-support.md` | ~950 | P3-W2-4 | Opus 5.6 Medium / separate `gemini-4-neon` | Planned Windows CI (`windows-latest`): shim compile, export diff, `blood test`, Session-0 smoke |
| **P3-W2-6** | `#17` | `ffi/linux/dracua_linux_abi.h`, `ffi/linux/dracua_linux_core.c`, `ffi/linux/package.blood`, `ffi/linux/native.blood`, `ffi/linux/platform.blood`, `ffi/linux/platform_tests.blood`, `scripts/gate/ffi-linux.sh` (+ append hooks in `scripts/check.sh`, `selftest.sh`) | ~900 | P3-W2-0 | Opus 5.6 Medium (C11/ABI) + Neon High (Blood decoder) / cross-family | `./scripts/check.sh` (`G2-FFI-LINUX`, `FAILS: 0`) + `selftest.sh` locally on macOS and in planned `.github/` macOS CI |
| **P3-W2-7** | `#17`, `#18` | `ffi/linux/dracua_linux_shim.c`, `ffi/linux/dracua_linux_x11.c`, `ffi/linux/dracua_linux_atspi.c`, `ffi/linux/dracua_linux_capture.c`, fail-closed `ffi/linux/dracua_linux_portal.c` stub, `packages/daemon/linux_substrates.blood`, `.github/workflows/linux-ci.yml` | ~950 | P3-W2-1, P3-W2-6 | Opus 5.6 Medium / separate `gemini-4-neon` | Linux CI (`ubuntu-latest`): `nm` diff, `blood test`, `Xvfb` + GTK 3/4 AT-SPI harness |
| **P3-W2-8** | `#17` | `ffi/linux/dracua_linux_portal.c`, `packages/cli/setup.blood` (Linux portal flag), `docs/action-support.md` | ~750 | P3-W2-7 | Opus 5.6 Medium / separate `gemini-4-neon` | Linux CI + pure Blood portal state-machine and restore-token redaction tests |
| **P4-1** | `#19` (`DRC-31`) | `contract/schema.json` (app RPC/approvals/schedules/mask events), `.agents/rules/macos-ffi.md`, `apps/Dracua/` skeleton (`StatusItemController`, `DaemonClient`, fake-daemon XCTests), `scripts/gate/app-bundle.sh` | ~850 | P3-W2-0, Wave 3C | Neon High (contract/daemon channel) + Opus 5.6 Medium (AppKit) / cross-family | `./scripts/check.sh` (`FAILS: 0`), `xcodebuild test` against fake daemon |
| **P4-2** | `#19` (`DRC-32`) | `apps/Dracua/PermissionsController.swift`, `apps/Dracua/App/Signing/`, `apps/Dracua/Resources/Info.plist` | ~650 | P4-1 | Opus 5.6 Medium / separate `gemini-4-neon` | `G4-APP-BUNDLE` (non-`cdhash`), fake-daemon permission UI tests + MANUAL macOS 27.3 check |
| **P4-3** | `#19` (`DRC-33`) | `apps/Dracua/PeekInController.swift`, `apps/Dracua/OverlayController.swift`, `apps/Dracua/AllowlistController.swift` | ~850 | P4-2 | Opus 5.6 Medium / separate `gemini-4-neon` | Fake-daemon mask/takeover/allowlist XCTests + `./scripts/check.sh` |
| **P4-4** | `#19` (`DRC-34`) | `packages/daemon/schedules.blood`, `apps/Dracua/ScheduleController.swift`, `apps/Dracua/ReplayController.swift`, `apps/Dracua/PanicHotkeyController.swift` | ~900 | P4-3, Wave 3C (`#14`) | Neon High (Blood scheduler) + Opus 5.6 Medium (AppKit) / cross-family | Fake-clock schedule tests, read-only replay tests, instant panic XCTest |
| **P4-5** | `#19` (`DRC-35`) | `apps/Dracua/Scripts/notarize.sh`, release checklist, `docs/action-support.md` | ~450 | P4-4 | Opus 5.6 Medium / separate `gemini-4-neon` | Signed and notarized bundle gate + MANUAL fresh-Mac install with George |
| **P5-Promo** | `#22` (`DRC-36..40`) | Local `~/Movies/Dracua promo/` only (zero repo media; optional `site/` sync PR only) | Off-repo | `#2` (M1), `DRC-23` (M2), `DRC-30` (M3), `DRC-35` (M4) | DeepSeek (copy/spec audit) + independent QA reviewer | Four studio QA scripts + George sample sign-off + owner-only posting |

### 5.3 Model Routing, Governance, and Review Discipline

- **Worker routing:** Route Blood `0.0.26` core logic, contract schemas, daemon IPC/state machines,
  `SubstrateManager`, and pure Blood decoders to **Gemini Neon (High)**. Route C11, C++17/Win32/UIA3/WGC,
  Linux `dlopen`/X11/AT-SPI2/PipeWire/EIS, Objective-C `CGVirtualDisplay`/`Virtualization.framework`, and
  Swift/AppKit `Dracua.app` shells to **Opus 5.6 (Medium)**. Route bulk audits and vendor-doc research to
  **DeepSeek**.
- **Single cross-family review:** Every PR receives one review from a model family that did not build it.
  Opus 5.6 reviews Neon-built Blood PRs; a separate `gemini-4-neon` session (never the orchestrator,
  verifying `executedModel` starts with `gemini-4-neon`) reviews Opus-built native FFI and AppKit PRs. Only
  data loss, leaks, broken core behavior, or made-up facts earn a fix round; everything else is filed as a
  GitHub issue. Enforce the maximum of three review-and-fix rounds plus one final no-fix check, and re-plan
  on any second consecutive failure of the same defect.
- **Branch, PR, and safety rules:** Workers push branches only (`antigravity/*` or `claude/*`), Ace opens
  every PR ready for `georgesamuelson`, every branch updates by rebase, every bug fix starts with a failing
  red-evidence test under `docs/evidence/red/`, and agents run Tier 1 deterministic tests exclusively until
  George explicitly authorizes a Tier 2 disposable-window run.
