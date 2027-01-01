/*
 * dracua Windows shim: flat, versioned, pure C11 ABI.
 *
 * Only fixed-width integers, plain structs, and caller-owned buffers may cross this
 * boundary. Zero OS-specific headers or platform types may appear in this file; the
 * G2-FFI-WINDOWS gate row enforces that.
 *
 * Shared conventions
 * - Every call that can fail returns a DRACUA_WINDOWS_* status.
 * - Global display and window coordinates use physical virtual-desktop pixels anchored at
 *   the primary display top-left (0, 0), which are guaranteed pairwise disjoint across all
 *   multi-monitor arrangements (#49). Per-display 96-DPI coordinates are display-local.
 * - Text is UTF-8 without a terminating NUL. JSON output is one complete array.
 * - If a byte buffer is too small, the call returns DRACUA_WINDOWS_ERR_BUFFER_TOO_SMALL,
 *   reports the size it needed, and leaves the buffer untouched. A null buffer with a zero
 *   capacity is a size query.
 * - No call here raises a permission or consent dialog on purpose.
 *
 * Untested on real Windows: every live behavior described in this file is a design intent. Only the
 * portable C11 core and the C++17 worker pool have been compiled and tested, on macOS. The native
 * backend that implements these calls on Windows has not been compiled or run there yet.
 */
#ifndef DRACUA_WINDOWS_ABI_H
#define DRACUA_WINDOWS_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Raise this number whenever a prototype, struct layout, or status code changes. */
#define DRACUA_WINDOWS_ABI_VERSION 2

/* Frozen core status codes (0..-16), aligned with dracua_macos_abi.h. */
#define DRACUA_WINDOWS_OK 0
#define DRACUA_WINDOWS_ERR_INVALID_ARG (-1)
#define DRACUA_WINDOWS_ERR_BUFFER_TOO_SMALL (-2)
#define DRACUA_WINDOWS_ERR_PERMISSION_MISSING (-3)
#define DRACUA_WINDOWS_ERR_AX_NOT_AUTHORIZED_TARGET (-4)
#define DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE (-5)
#define DRACUA_WINDOWS_ERR_WINDOW_NOT_FOUND (-6)
#define DRACUA_WINDOWS_ERR_BACKGROUND_UNAVAILABLE (-7)
#define DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE (-8)
#define DRACUA_WINDOWS_ERR_CAPTURE_TIMEOUT (-9)
#define DRACUA_WINDOWS_ERR_DISPLAY_ASLEEP (-10)
#define DRACUA_WINDOWS_ERR_DIRECT_CAPTURE_CONSENT (-11)
#define DRACUA_WINDOWS_ERR_ACTION_FAILED (-12)
#define DRACUA_WINDOWS_ERR_ELEMENT_STALE (-13)
#define DRACUA_WINDOWS_ERR_UNSUPPORTED (-14)
#define DRACUA_WINDOWS_ERR_NOT_IN_FRONT (-15)
#define DRACUA_WINDOWS_ERR_USER_INTERFERENCE (-16)

/* Shared extended status band (-17..-19). */
#define DRACUA_WINDOWS_ERR_SCREEN_LOCKED (-17)
#define DRACUA_WINDOWS_ERR_SUBSTRATE_UNAVAILABLE (-18)
#define DRACUA_WINDOWS_ERR_SUBSTRATE_LIMIT_EXCEEDED (-19)
#define DRACUA_WINDOWS_ERR_SESSION_INACTIVE (-19)

/* Windows-only status band (-30..-39). */
#define DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED (-30)
#define DRACUA_WINDOWS_ERR_INTEGRITY_LEVEL_MISMATCH (-30)
#define DRACUA_WINDOWS_ERR_WIN_SECURE_DESKTOP (-31)
#define DRACUA_WINDOWS_ERR_WIN_UIA_TIMEOUT (-32)
#define DRACUA_WINDOWS_ERR_WIN_WGC_UNAVAILABLE (-33)
#define DRACUA_WINDOWS_ERR_WIN_SURFACE_UNSUPPORTED (-34)
#define DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE (-35)
#define DRACUA_WINDOWS_ERR_WIN_IPC_TIMEOUT (-36)
#define DRACUA_WINDOWS_ERR_WIN_IPC_CLOSED (-37)
#define DRACUA_WINDOWS_ERR_WIN_IPC_BUSY (-38)
#define DRACUA_WINDOWS_ERR_WIN_IPC_EXISTS (-39)

/* Shared internal error code. */
#define DRACUA_WINDOWS_ERR_INTERNAL (-99)

/* dracua_windows_ax_stats_t.truncation_reason */
#define DRACUA_WINDOWS_TRUNCATED_NONE 0
#define DRACUA_WINDOWS_TRUNCATED_NODES 1
#define DRACUA_WINDOWS_TRUNCATED_DEPTH 2
#define DRACUA_WINDOWS_TRUNCATED_TIME 3
#define DRACUA_WINDOWS_TRUNCATED_UNRESPONSIVE 4

/* dracua_windows_list_windows_json flags, passed in include_offscreen. */
#define DRACUA_WINDOWS_WINDOWS_OFFSCREEN 1
#define DRACUA_WINDOWS_WINDOWS_ALL_LAYERS 2

/* Event kinds for dracua_windows_bg_event and dracua_windows_foreground_input. */
#define DRACUA_WINDOWS_EVENT_MOUSE_CLICK 1
#define DRACUA_WINDOWS_EVENT_TEXT_UNICODE 2
#define DRACUA_WINDOWS_EVENT_KEY_CODE 3
#define DRACUA_WINDOWS_EVENT_KEY_NAME 4

/* Modifiers for input events. Add them to combine them. */
#define DRACUA_WINDOWS_MODIFIER_COMMAND 1
#define DRACUA_WINDOWS_MODIFIER_SHIFT 2
#define DRACUA_WINDOWS_MODIFIER_OPTION 4
#define DRACUA_WINDOWS_MODIFIER_CONTROL 8

/* Surface classes for dracua_windows_bg_event allowlist enforcement. */
#define DRACUA_WINDOWS_SURFACE_UNKNOWN 0
#define DRACUA_WINDOWS_SURFACE_UIA_WIN32 1
#define DRACUA_WINDOWS_SURFACE_UIA_XAML 2
#define DRACUA_WINDOWS_SURFACE_UIA_WPF 3
#define DRACUA_WINDOWS_SURFACE_CHROMIUM 4
#define DRACUA_WINDOWS_SURFACE_POINTER_READING 5

/* Local named-pipe channels for dracua_windows_pipe_default_name. */
#define DRACUA_WINDOWS_PIPE_CHANNEL_AGENT 0
#define DRACUA_WINDOWS_PIPE_CHANNEL_HUMAN 1

/* 32-byte read-only doctor capability probe. */
typedef struct dracua_windows_doctor {
    int32_t accessibility_scope;      /* 3 = not_applicable on Windows */
    int32_t screen_recording;         /* 3 = not_applicable on Windows */
    int32_t direct_capture;           /* 3 = not_applicable on Windows */
    int32_t codesign_kind;            /* 0 = unknown */
    int32_t uia_available;            /* 1 if UIA3 COM worker initialized */
    int32_t wgc_available;            /* 1 if graphics capture is supported */
    int32_t wgc_borderless_available; /* 1 if borderless capture capability exists */
    int32_t reserved;                 /* 0 */
} dracua_windows_doctor_t;

/* 64-byte display descriptor in physical virtual-desktop pixel space (#49). */
typedef struct dracua_windows_display {
    uint32_t display_id;
    uint32_t is_main;
    double x, y, width, height; /* physical virtual-desktop pixels (pairwise disjoint) */
    uint32_t pixel_width, pixel_height;
    double scale_factor; /* dpi_d / 96.0 */
    uint32_t is_virtual; /* 1 if indirect or virtual display, else 0 */
    uint32_t reserved;   /* 0 */
} dracua_windows_display_t;

/* 24-byte bounded UIA3 snapshot walk request. */
typedef struct dracua_windows_ax_req {
    int32_t pid;
    uint32_t node_budget;    /* 1 or more */
    uint32_t depth_budget;   /* levels below the root; 0 reads the root only */
    uint32_t time_budget_ms; /* 1 or more */
    uint64_t window_id;      /* native window identifier cast to uint64_t */
} dracua_windows_ax_req_t;

/* 24-byte bounded UIA3 snapshot walk stats. */
typedef struct dracua_windows_ax_stats {
    uint32_t nodes_visited;
    uint32_t nodes_pending; /* known elements that were not read */
    uint32_t truncated;     /* 1 for a partial tree */
    uint32_t truncation_reason;
    uint32_t elapsed_ms;
    uint32_t bytes_written; /* written, or needed when the buffer is too small */
} dracua_windows_ax_stats_t;

/* 32-byte input event payload for background and foreground dispatch. */
typedef struct dracua_windows_event {
    uint32_t kind;        /* DRACUA_WINDOWS_EVENT_* */
    uint32_t button;      /* mouse button (0 left, 1 right, 2 middle) or virtual key code */
    uint32_t click_count; /* 1 to 3 for clicks, 1 to 100 for keys; 0 means 1 */
    uint32_t modifiers;   /* DRACUA_WINDOWS_MODIFIER_* bitmask */
    double local_x;       /* client-local x (background) or physical desktop x (foreground) */
    double local_y;       /* client-local y (background) or physical desktop y (foreground) */
} dracua_windows_event_t;

/* 32-byte window frame in physical virtual-desktop pixels. */
typedef struct dracua_windows_frame {
    double x;
    double y;
    double width;
    double height;
} dracua_windows_frame_t;

/* 40-byte single-window JPEG capture metadata. */
typedef struct dracua_windows_capture {
    uint32_t width, height;                   /* delivered image pixels */
    uint32_t original_width, original_height; /* full-resolution window pixels */
    double pixel_to_logical_x;                /* logical width over delivered width */
    double pixel_to_logical_y;                /* logical height over delivered height */
    uint32_t bytes_written; /* written, or needed when the buffer is too small */
    uint32_t reserved;      /* 0 */
} dracua_windows_capture_t;

typedef dracua_windows_capture_t dracua_windows_capture_meta_t;

/* Returns DRACUA_WINDOWS_ABI_VERSION. Reads no OS state and raises no prompt. */
int32_t dracua_windows_abi_version(void);

/*
 * Read-only capability probe. Never prompts and never requests borderless capture consent.
 * Older Windows builds where GraphicsCaptureSession::IsSupported throws report wgc_available = 0
 * instead of failing the probe. app_buf receives the normalized executable path or application
 * user model identifier. *app_len receives the full UTF-8 byte length.
 */
int32_t dracua_windows_doctor_probe(dracua_windows_doctor_t *out, uint8_t *app_buf, size_t app_cap,
                                    uint64_t *app_len);

/*
 * Lists online physical and virtual displays in pairwise disjoint physical virtual-desktop
 * pixels. *out_count receives the full count. If it exceeds cap, the first cap entries are
 * written and the call returns DRACUA_WINDOWS_ERR_BUFFER_TOO_SMALL.
 */
int32_t dracua_windows_list_displays(dracua_windows_display_t *out, size_t cap,
                                     uint64_t *out_count);

/*
 * Lists windows front-to-back as a JSON array. include_offscreen is a bitmask of
 * DRACUA_WINDOWS_WINDOWS_* flags. Keys match ShimWindow: window_id, pid, layer, display_id,
 * is_on_screen, x, y, width, height, bundle_id, title, and class_name.
 */
int32_t dracua_windows_list_windows_json(uint32_t include_offscreen, uint8_t *json_buf,
                                         size_t json_cap, uint64_t *bytes_written);

/* Process ID of the current foreground window's owning process. */
int32_t dracua_windows_frontmost_pid(int32_t *out_pid);

/*
 * Runs one cached UIA3 subtree snapshot on a dedicated per-window MTA worker with a bounded
 * watchdog (time_budget_ms plus 2,000 ms headroom) and in-C password redaction. Emits a JSON
 * array of ShimElement objects.
 */
int32_t dracua_windows_ax_snapshot_json(const dracua_windows_ax_req_t *req,
                                        dracua_windows_ax_stats_t *stats, uint8_t *json_buf,
                                        size_t json_cap);

/*
 * Revalidates element_id in the latest snapshot for (pid, window_id) and executes one UIA3
 * semantic pattern action ("press", "invoke", "toggle", or "select") or "set_value" without
 * auto-focusing the control. "focus" is always refused with
 * DRACUA_WINDOWS_ERR_BACKGROUND_UNAVAILABLE, because it could bring the window forward.
 */
int32_t dracua_windows_ax_perform(int32_t pid, uint64_t window_id, const uint8_t *action_utf8,
                                  size_t action_len, const uint8_t *value_utf8, size_t value_len,
                                  uint64_t element_id, int32_t *out_ax_error);

/*
 * Posts a background window message strictly to a verified classic Win32 surface
 * (DRACUA_WINDOWS_SURFACE_UIA_WIN32) with client coordinates inside [-32768, 32767].
 * Refuses XAML, WPF, Chromium, pointer-reading, elevated, or locked-desktop targets.
 * DRACUA_WINDOWS_ERR_ACTION_FAILED means some messages may have been posted, so never retry on it.
 * DRACUA_WINDOWS_ERR_BACKGROUND_UNAVAILABLE means none were.
 */
int32_t dracua_windows_bg_event(int32_t pid, uint64_t window_id, uint32_t surface_kind,
                                const dracua_windows_event_t *event, const uint8_t *text_utf8,
                                size_t text_len);

/*
 * Brings one window to the foreground and dispatches atomic hardware input via virtual-desktop
 * coordinates. Only callers holding a spent one-shot foreground grant may invoke this.
 * DRACUA_WINDOWS_ERR_ACTION_FAILED and DRACUA_WINDOWS_ERR_USER_INTERFERENCE mean input may already
 * have been sent, so never retry on them.
 */
int32_t dracua_windows_foreground_input(int32_t pid, uint64_t window_id,
                                        const dracua_windows_event_t *event,
                                        const uint8_t *text_utf8, size_t text_len);

/*
 * Moves and resizes one window in physical virtual-desktop pixels without activating it or
 * changing Z-order, verifying visible bounds via extended frame attributes.
 */
int32_t dracua_windows_set_window_frame(int32_t pid, uint64_t window_id,
                                        const dracua_windows_frame_t *frame);

/*
 * Monotonic count of non-injected human keyboard and mouse-button presses credited to
 * window_id (or the whole desktop when window_id == 0). Fails closed with
 * DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE (-35) if either low-level hook fails to install
 * or the hook message loop is not running.
 */
int32_t dracua_windows_human_events(uint64_t window_id, uint64_t *out_count);

/*
 * Captures one visible, uncloaked window as an sRGB JPEG with capture border enabled by
 * default (never prompting for borderless consent) and cursor capture disabled.
 */
int32_t dracua_windows_capture_window_jpeg(uint64_t window_id, uint32_t max_edge, uint32_t quality,
                                           uint32_t timeout_ms, dracua_windows_capture_t *meta,
                                           uint8_t *jpeg_buf, size_t jpeg_cap);

/* Local-only owner-DACL (D:P(A;;GA;;;OW), PIPE_REJECT_REMOTE_CLIENTS) Named Pipe IPC (#328). */
int32_t dracua_windows_pipe_default_name(uint32_t channel, uint8_t *name_buf, size_t name_cap,
                                         uint64_t *out_len);
int32_t dracua_windows_pipe_listen(const uint8_t *pipe_name_utf8, size_t pipe_name_len,
                                   uint32_t max_instances, uint64_t *out_listener_handle);
int32_t dracua_windows_pipe_accept(uint64_t listener_handle, uint32_t timeout_ms,
                                   uint64_t *out_conn_handle);
int32_t dracua_windows_pipe_connect(const uint8_t *pipe_name_utf8, size_t pipe_name_len,
                                    uint32_t timeout_ms, uint64_t *out_conn_handle);
int32_t dracua_windows_pipe_read(uint64_t conn_handle, uint32_t timeout_ms, uint8_t *buf,
                                 size_t cap, uint64_t *out_bytes_read);
int32_t dracua_windows_pipe_write(uint64_t conn_handle, uint32_t timeout_ms, const uint8_t *buf,
                                  size_t len, uint64_t *out_bytes_written);
int32_t dracua_windows_pipe_close(uint64_t handle);

#ifdef __cplusplus
}
#endif

#endif /* DRACUA_WINDOWS_ABI_H */
