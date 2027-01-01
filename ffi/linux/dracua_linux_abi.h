/*
 * dracua Linux shim: flat, versioned, pure C11 ABI.
 *
 * Only fixed-width integers, plain structs, and caller-owned buffers may cross this
 * boundary. Only <stddef.h> and <stdint.h> may be included here; zero X11, Wayland,
 * PipeWire, libei, or D-Bus headers or types may appear. The G2-FFI-LINUX gate enforces
 * this rule on every build.
 *
 * Shared conventions
 * - Every call that can fail returns a DRACUA_LINUX_* status from the non-colliding
 *   cross-platform status bands (0..-16 frozen core, -17..-19 shared extended,
 *   -40..-49 Linux band, -99 internal).
 * - Points use logical_screen coordinates on X11/Xvfb; Wayland does not expose global
 *   window coordinates and reports window-local or compositor-scoped bounds honestly.
 * - Text is UTF-8 without a terminating NUL. JSON output is one complete array or object.
 * - If a byte buffer is too small, the call returns DRACUA_LINUX_ERR_BUFFER_TOO_SMALL,
 *   reports the required byte length, and leaves the caller buffer untouched. A null
 *   buffer with a zero capacity is a size query.
 * - No read or doctor probe ever opens a Wayland portal consent dialog or activates
 *   D-Bus services on purpose. Missing grants fail closed with
 *   DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED (-40).
 */
#ifndef DRACUA_LINUX_ABI_H
#define DRACUA_LINUX_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Raise this number whenever a prototype, struct layout, or status code changes. */
#define DRACUA_LINUX_ABI_VERSION 3

/* Frozen core status codes (0..-16). */
#define DRACUA_LINUX_OK 0
#define DRACUA_LINUX_ERR_INVALID_ARG (-1)
#define DRACUA_LINUX_ERR_BUFFER_TOO_SMALL (-2)
#define DRACUA_LINUX_ERR_PERMISSION_MISSING (-3)
#define DRACUA_LINUX_ERR_AX_NOT_AUTHORIZED_TARGET (-4)
#define DRACUA_LINUX_ERR_AX_UNRESPONSIVE (-5)
#define DRACUA_LINUX_ERR_WINDOW_NOT_FOUND (-6)
#define DRACUA_LINUX_ERR_BACKGROUND_UNAVAILABLE (-7)
#define DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE (-8)
#define DRACUA_LINUX_ERR_CAPTURE_TIMEOUT (-9)
#define DRACUA_LINUX_ERR_DISPLAY_ASLEEP (-10)
#define DRACUA_LINUX_ERR_DIRECT_CAPTURE_CONSENT (-11)
#define DRACUA_LINUX_ERR_ACTION_FAILED (-12)
#define DRACUA_LINUX_ERR_ELEMENT_STALE (-13)
#define DRACUA_LINUX_ERR_UNSUPPORTED (-14)
#define DRACUA_LINUX_ERR_NOT_IN_FRONT (-15)
#define DRACUA_LINUX_ERR_USER_INTERFERENCE (-16)

/* Shared extended status codes (-17..-19). */
#define DRACUA_LINUX_ERR_SCREEN_LOCKED (-17)
#define DRACUA_LINUX_ERR_SUBSTRATE_UNAVAILABLE (-18)
#define DRACUA_LINUX_ERR_SUBSTRATE_LIMIT_EXCEEDED (-19)

/* Linux-specific status band (-40..-49). */
#define DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED (-40)
#define DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE (-41)
#define DRACUA_LINUX_ERR_COMPOSITOR_UNSUPPORTED (-42)
#define DRACUA_LINUX_ERR_PIPEWIRE_UNAVAILABLE (-43)
#define DRACUA_LINUX_ERR_X11_UNAVAILABLE (-44)
#define DRACUA_LINUX_ERR_DLOPEN_MISSING (-45)
#define DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE (-46)

/* Internal failure status (-99). */
#define DRACUA_LINUX_ERR_INTERNAL (-99)

/* dracua_linux_ax_stats_t.truncation_reason */
#define DRACUA_LINUX_TRUNCATED_NONE 0
#define DRACUA_LINUX_TRUNCATED_NODES 1
#define DRACUA_LINUX_TRUNCATED_DEPTH 2
#define DRACUA_LINUX_TRUNCATED_TIME 3
#define DRACUA_LINUX_TRUNCATED_UNRESPONSIVE 4

/* Session environment kinds reported by dracua_linux_doctor_t and portal state. */
#define DRACUA_LINUX_SESSION_UNKNOWN 0
#define DRACUA_LINUX_SESSION_WAYLAND 1
#define DRACUA_LINUX_SESSION_X11 2
#define DRACUA_LINUX_SESSION_XVFB 3
#define DRACUA_LINUX_SESSION_HEADLESS_WAYLAND 4

/* Wayland portal grant states. */
#define DRACUA_LINUX_PORTAL_NOT_APPLICABLE 0
#define DRACUA_LINUX_PORTAL_REQUIRED 1
#define DRACUA_LINUX_PORTAL_GRANTED 2
#define DRACUA_LINUX_PORTAL_DENIED 3

/* Linux input route kinds selected by the background vs. foreground router. */
#define DRACUA_LINUX_ROUTE_NONE 0
#define DRACUA_LINUX_ROUTE_ATSPI 1
#define DRACUA_LINUX_ROUTE_X11_BG 2
#define DRACUA_LINUX_ROUTE_XVFB_SCOPED 3
#define DRACUA_LINUX_ROUTE_PORTAL_EIS 4
#define DRACUA_LINUX_ROUTE_X11_XTEST 5

/* dracua_linux_list_windows_json flags. */
#define DRACUA_LINUX_WINDOWS_OFFSCREEN 1
#define DRACUA_LINUX_WINDOWS_ALL_LAYERS 2

/* Event kinds for dracua_linux_bg_event and dracua_linux_foreground_event. */
#define DRACUA_LINUX_EVENT_MOUSE_CLICK 1
#define DRACUA_LINUX_EVENT_TEXT_UNICODE 2
#define DRACUA_LINUX_EVENT_KEY_CODE 3
#define DRACUA_LINUX_EVENT_KEY_NAME 4
#define DRACUA_LINUX_EVENT_MOUSE_MOVE 5
#define DRACUA_LINUX_EVENT_MOUSE_SCROLL 6
#define DRACUA_LINUX_EVENT_MOUSE_DRAG 7

/* Modifier bitmask for Linux input events. */
#define DRACUA_LINUX_MODIFIER_SUPER 1
#define DRACUA_LINUX_MODIFIER_SHIFT 2
#define DRACUA_LINUX_MODIFIER_ALT 4
#define DRACUA_LINUX_MODIFIER_CONTROL 8

/* Normalized AT-SPI2 role and sensitivity bits used by the redaction engine.
 * GNOME AT-SPI2 defines ATSPI_ROLE_PASSWORD_TEXT as 40 (26 is ATSPI_ROLE_ICON). */
#define DRACUA_LINUX_ATSPI_ROLE_PASSWORD_TEXT 40u
#define DRACUA_LINUX_NODE_FLAG_SECRET (1u << 0)
#define DRACUA_LINUX_NODE_FLAG_PROTECTED (1u << 1)
#define DRACUA_LINUX_NODE_FLAG_FOCUSED (1u << 2)
#define DRACUA_LINUX_NODE_FLAG_ENABLED (1u << 3)
#define DRACUA_LINUX_NODE_FLAG_SELECTED (1u << 4)
#define DRACUA_LINUX_NODE_FLAG_CHECKED (1u << 5)
#define DRACUA_LINUX_NODE_FLAG_EXPANDED (1u << 6)

/* 32-byte Linux capability probe (matches cross-platform doctor struct size). */
typedef struct dracua_linux_doctor {
    int32_t session_kind;           /* DRACUA_LINUX_SESSION_* */
    int32_t portal_desktop_owned;   /* 1 if org.freedesktop.portal.Desktop has an owner */
    int32_t remote_desktop_version; /* RemoteDesktop portal interface version, or 0 */
    int32_t screencast_version;     /* ScreenCast portal interface version, or 0 */
    int32_t input_capture_version;  /* InputCapture portal interface version, or 0 */
    int32_t atspi_bus_reachable;    /* 1 if org.a11y.Bus is owned or AT_SPI_BUS_ADDRESS is set */
    int32_t xtest_available;        /* 1 if XTest extension is available */
    int32_t xinput2_available;      /* 1 if XInput2 extension is available */
} dracua_linux_doctor_t;

/* 64-byte display entry with is_virtual (cross-platform ABI parity lock). */
typedef struct dracua_linux_display {
    uint32_t display_id;
    uint32_t is_main;
    double x;
    double y;
    double width;
    double height;
    uint32_t pixel_width;
    uint32_t pixel_height;
    double scale_factor;
    uint32_t is_virtual; /* 1 for Xvfb or headless Wayland virtual output */
    uint32_t reserved;   /* 0 */
} dracua_linux_display_t;

/* 24-byte AT-SPI2 snapshot request (cross-platform ABI parity lock). */
typedef struct dracua_linux_ax_req {
    int32_t pid;
    uint32_t node_budget;    /* 1 or more */
    uint32_t depth_budget;   /* levels below the root; 0 reads the root only */
    uint32_t time_budget_ms; /* 1 or more */
    uint64_t window_id;      /* 0 walks the target application root */
} dracua_linux_ax_req_t;

/* 24-byte AT-SPI2 snapshot statistics (cross-platform ABI parity lock). */
typedef struct dracua_linux_ax_stats {
    uint32_t nodes_visited;
    uint32_t nodes_pending;
    uint32_t truncated;
    uint32_t truncation_reason;
    uint32_t elapsed_ms;
    uint32_t bytes_written;
} dracua_linux_ax_stats_t;

/* 48-byte synthetic input event descriptor. */
typedef struct dracua_linux_event {
    int32_t pid;
    uint32_t kind;        /* DRACUA_LINUX_EVENT_* */
    uint64_t window_id;
    double local_x;
    double local_y;
    uint32_t button;      /* 0 left, 1 right, 2 middle; or keycode for KEY_CODE */
    uint32_t click_count; /* 1..3 for clicks, 1..100 for key presses */
    uint32_t modifiers;   /* bitmask of DRACUA_LINUX_MODIFIER_* */
    uint32_t flags;       /* 0 */
} dracua_linux_event_t;

/* 48-byte window frame move/resize request. */
typedef struct dracua_linux_frame {
    int32_t pid;
    uint32_t flags; /* 0 */
    uint64_t window_id;
    double x;
    double y;
    double width;
    double height;
} dracua_linux_frame_t;

/* 40-byte single-window capture metadata (cross-platform ABI parity lock). */
typedef struct dracua_linux_capture {
    uint32_t width;
    uint32_t height;
    uint32_t original_width;
    uint32_t original_height;
    double pixel_to_logical_x;
    double pixel_to_logical_y;
    uint32_t bytes_written;
    uint32_t reserved; /* 0 */
} dracua_linux_capture_t;

/* 32-byte Wayland portal session state (never contains raw restore token bytes). */
typedef struct dracua_linux_portal_state {
    int32_t session_kind;          /* DRACUA_LINUX_SESSION_* */
    int32_t portal_grant_state;    /* DRACUA_LINUX_PORTAL_* */
    int32_t remote_desktop_active; /* 1 when live RemoteDesktop portal session is open */
    int32_t screencast_active;     /* 1 when live ScreenCast PipeWire stream is active */
    int32_t eis_connected;         /* 1 when RemoteDesktop v2 EIS FD is attached */
    int32_t has_restore_token;     /* 1 when opaque restore metadata exists (never raw bytes) */
    uint32_t persist_mode;         /* 0 none, 1 running, 2 explicit revoke */
    uint32_t reserved;             /* 0 */
} dracua_linux_portal_state_t;

/* 1. Returns DRACUA_LINUX_ABI_VERSION. Reads no OS state and raises no prompt. */
int32_t dracua_linux_abi_version(void);

/*
 * 2. Non-prompting capability probe. Never activates D-Bus services and never invokes
 * CreateSession/Start on org.freedesktop.portal.Desktop. facts_buf receives a UTF-8
 * JSON object summarizing environment capabilities (never raw restore tokens).
 */
int32_t dracua_linux_doctor_probe(dracua_linux_doctor_t *out, uint8_t *facts_buf,
                                  size_t facts_cap, uint64_t *facts_len);

/* 3. Lists online physical or virtual displays (X11 RandR, Xvfb, or Wayland outputs). */
int32_t dracua_linux_list_displays(dracua_linux_display_t *out, size_t cap, uint64_t *out_count);

/* 4. Lists windows as a ShimWindow JSON array, front to back where the compositor reports it. */
int32_t dracua_linux_list_windows_json(uint32_t include_offscreen, uint8_t *json_buf,
                                       size_t json_cap, uint64_t *bytes_written);

/* 5. Reads the frontmost/active window process ID where exposed (X11/Xvfb). */
int32_t dracua_linux_frontmost_pid(int32_t *out_pid);

/*
 * 6. Walks one application or window via AT-SPI2 under strict node, depth, and time
 * budgets, redacting password (ATSPI_ROLE_PASSWORD_TEXT = 40) and sensitive descendants
 * in C before serialization.
 * Status: redaction and budget rules are implemented and tested in dracua_linux_core.c;
 * the live AT-SPI2 tree walk in dracua_linux_posix.c is Not implemented yet and fails
 * closed with DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE (or DLOPEN_MISSING / UNSUPPORTED).
 */
int32_t dracua_linux_ax_snapshot_json(const dracua_linux_ax_req_t *req,
                                      dracua_linux_ax_stats_t *stats, uint8_t *json_buf,
                                      size_t json_cap);

/*
 * 7. Revalidates element_id against the active AT-SPI2 snapshot and runs DoAction or
 * EditableText set_value. Returns DRACUA_LINUX_ERR_ELEMENT_STALE on drift.
 * Status: monotonic ID table and revalidation are implemented in dracua_linux_core.c;
 * live AT-SPI2 action dispatch in dracua_linux_posix.c is Not implemented yet and fails
 * closed.
 */
int32_t dracua_linux_ax_perform(int32_t pid, uint64_t window_id, const uint8_t *action_utf8,
                                size_t action_len, const uint8_t *value_utf8, size_t value_len,
                                uint64_t element_id, int32_t *out_ax_error);

/*
 * 8. Background-scoped input (Rung 2). Allowed only on an isolated non-:0 Xvfb display;
 * refuses host Wayland and host X11 with DRACUA_LINUX_ERR_BACKGROUND_UNAVAILABLE.
 * Status: route policy, modifier handling, PID/focus checks, and root coordinate
 * translation are implemented and mock-tested; live dispatch fails closed with
 * DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE (-46) until the live human-event monitor is implemented.
 */
int32_t dracua_linux_bg_event(const dracua_linux_event_t *event, const uint8_t *text_utf8,
                              size_t text_len);

/*
 * 9. Foreground HID input (Rung 4: Wayland RemoteDesktop v2 EIS or X11 XTest).
 * Callers must hold a spent one-shot foreground grant. Wayland fails closed with
 * DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED when no active portal session exists.
 * Status: Wayland EIS input is Not implemented yet; X11 XTest dispatch guards are
 * mock-tested and live dispatch fails closed with DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE (-46)
 * until the live human-event monitor is implemented. Mid-input X11 errors after events start
 * sending return DRACUA_LINUX_ERR_ACTION_FAILED so callers never double-type on retry.
 */
int32_t dracua_linux_foreground_event(const dracua_linux_event_t *event, const uint8_t *text_utf8,
                                      size_t text_len);

/*
 * 10. Non-activating window frame move/resize on X11 and Xvfb via XMoveResizeWindow
 * (mock-verified on macOS; Untested on real Linux). Wayland compositors do not
 * permit client-driven global placement and fail closed with DRACUA_LINUX_ERR_UNSUPPORTED.
 * Refuses with DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE (-46) while no live human-event monitor runs
 * (none ships in ABI 1), and with DRACUA_LINUX_ERR_WINDOW_NOT_FOUND unless a 32-bit _NET_WM_PID
 * matches frame->pid. DRACUA_LINUX_OK means the geometry was read back at the requested root
 * position and size, accounting for 32-bit _NET_FRAME_EXTENTS on decorated windows.
 * DRACUA_LINUX_ERR_ACTION_FAILED means the request was sent but never read back as asked.
 */
int32_t dracua_linux_set_window_frame(const dracua_linux_frame_t *frame);

/*
 * 11. Monotonic human input event counter (XInput2 raw events excluding XTest, or EIS).
 * Status: live XInput2 and EIS human-event monitoring is Not implemented yet; fails
 * closed with DRACUA_LINUX_ERR_DLOPEN_MISSING (when libXi is absent on X11/Xvfb) or
 * DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE (-46) so user-interference detection is never blinded.
 */
int32_t dracua_linux_human_events(uint64_t window_id, uint64_t *out_count);

/*
 * 12. Captures one window as an sRGB JPEG via Wayland ScreenCast + PipeWire MemFd
 * or X11 XComposite/XShm. Never prompts; missing Wayland grant returns
 * DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED.
 * Status: live PipeWire MemFd and X11 capture are Not implemented yet and fail closed.
 */
int32_t dracua_linux_capture_window_jpeg(uint64_t window_id, uint32_t max_edge, uint32_t quality,
                                         uint32_t timeout_ms, dracua_linux_capture_t *meta,
                                         uint8_t *jpeg_buf, size_t jpeg_cap);

/* 13. Non-prompting query of active Wayland portal session state. */
int32_t dracua_linux_portal_query(dracua_linux_portal_state_t *out);

/* 14. Cleanly closes an active Wayland portal session handle and releases its FDs. */
int32_t dracua_linux_portal_close(uint64_t session_handle);

/* Flags for dracua_linux_portal_open. */
#define DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP (1u << 0)
#define DRACUA_LINUX_PORTAL_WANT_SCREENCAST (1u << 1)

/*
 * 15. Opens an operator-initiated Wayland RemoteDesktop/ScreenCast portal session,
 * attaches EIS where supported, and persists opaque restore tokens under 0700/0600 storage.
 * Raw restore token bytes never cross this ABI boundary.
 * Must only be called from operator-explicit `dracua setup --grant-portal`, never from
 * doctor, read, or MCP tool calls.
 */
int32_t dracua_linux_portal_open(uint32_t want_flags, uint32_t persist_mode, uint32_t timeout_ms,
                                 uint64_t *out_session_handle,
                                 dracua_linux_portal_state_t *out_state);

/*
 * 16. Routes subsequent X11/Xvfb calls and the XInput2 monitor to a per-session DISPLAY
 * and optional XAUTHORITY path without mutating process-global DISPLAY. Passing
 * display_len == 0 (with xauthority_len == 0 and is_xvfb == 0) clears the override and
 * reverts to the process environment. Rejects host :0/:0.0 when is_xvfb != 0, control
 * characters, and relative or ".." XAUTHORITY paths with DRACUA_LINUX_ERR_INVALID_ARG.
 */
int32_t dracua_linux_set_display_context(const uint8_t *display_utf8, size_t display_len,
                                         const uint8_t *xauthority_utf8, size_t xauthority_len,
                                         int32_t is_xvfb);

#ifdef __cplusplus
}
#endif

#endif /* DRACUA_LINUX_ABI_H */
