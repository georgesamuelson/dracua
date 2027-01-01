/*
 * dracua macOS shim: flat, versioned, pure C11 ABI.
 *
 * Only fixed-width integers, plain structs, and caller-owned buffers may cross this
 * boundary. No Objective-C or Core Foundation type may appear in this file; the
 * G2-FFI-MACOS gate row enforces that.
 *
 * Shared conventions
 * - Every call that can fail returns a DRACUA_MACOS_* status.
 * - Points use the logical_screen space: points from the top-left corner of the main
 *   display. Displays to the left or above have negative coordinates.
 * - Text is UTF-8 without a terminating NUL. JSON output is one complete array.
 * - If a byte buffer is too small, the call returns DRACUA_MACOS_ERR_BUFFER_TOO_SMALL,
 *   reports the size it needed, and leaves the buffer alone. A null buffer with a zero
 *   capacity is a size query.
 * - No call here shows a permission prompt on purpose. Calls that need a permission check
 *   it first and return DRACUA_MACOS_ERR_PERMISSION_MISSING.
 */
#ifndef DRACUA_MACOS_ABI_H
#define DRACUA_MACOS_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Raise this number whenever a prototype, struct layout, or status code changes. */
#define DRACUA_MACOS_ABI_VERSION 8

/* Status codes. */
#define DRACUA_MACOS_OK 0
#define DRACUA_MACOS_ERR_INVALID_ARG (-1)
#define DRACUA_MACOS_ERR_BUFFER_TOO_SMALL (-2)
#define DRACUA_MACOS_ERR_PERMISSION_MISSING (-3)
#define DRACUA_MACOS_ERR_AX_NOT_AUTHORIZED_TARGET (-4)
#define DRACUA_MACOS_ERR_AX_UNRESPONSIVE (-5)
#define DRACUA_MACOS_ERR_WINDOW_NOT_FOUND (-6)
#define DRACUA_MACOS_ERR_BACKGROUND_UNAVAILABLE (-7)
#define DRACUA_MACOS_ERR_CAPTURE_UNAVAILABLE (-8)
#define DRACUA_MACOS_ERR_CAPTURE_TIMEOUT (-9)
#define DRACUA_MACOS_ERR_DISPLAY_ASLEEP (-10)
#define DRACUA_MACOS_ERR_DIRECT_CAPTURE_CONSENT (-11)
#define DRACUA_MACOS_ERR_ACTION_FAILED (-12)
#define DRACUA_MACOS_ERR_ELEMENT_STALE (-13)
#define DRACUA_MACOS_ERR_UNSUPPORTED (-14)
#define DRACUA_MACOS_ERR_NOT_IN_FRONT (-15)
#define DRACUA_MACOS_ERR_USER_INTERFERENCE (-16)
#define DRACUA_MACOS_ERR_INTERNAL (-99)

/* dracua_macos_ax_stats_t.truncation_reason */
#define DRACUA_MACOS_TRUNCATED_NONE 0
#define DRACUA_MACOS_TRUNCATED_NODES 1
#define DRACUA_MACOS_TRUNCATED_DEPTH 2
#define DRACUA_MACOS_TRUNCATED_TIME 3
#define DRACUA_MACOS_TRUNCATED_UNRESPONSIVE 4

/* dracua_macos_list_windows_json flags, passed in include_offscreen. */
#define DRACUA_MACOS_WINDOWS_OFFSCREEN 1
#define DRACUA_MACOS_WINDOWS_ALL_LAYERS 2

/* Kinds for dracua_macos_bg_event and dracua_macos_fg_event. */
#define DRACUA_MACOS_EVENT_MOUSE_CLICK 1
#define DRACUA_MACOS_EVENT_TEXT_UNICODE 2
#define DRACUA_MACOS_EVENT_KEY_CODE 3
#define DRACUA_MACOS_EVENT_KEY_NAME 4
#define DRACUA_MACOS_EVENT_MOUSE_HOVER 5
#define DRACUA_MACOS_EVENT_MOUSE_SCROLL 6
#define DRACUA_MACOS_EVENT_MOUSE_DRAG 7

/* The user data on every event dracua sends: "dracua" in ASCII. An event tap can tell by it. */
#define DRACUA_EVENT_USER_DATA 0x647261637561

/* Modifiers for both calls. Add them to combine them. */
#define DRACUA_MACOS_MODIFIER_COMMAND 1
#define DRACUA_MACOS_MODIFIER_SHIFT 2
#define DRACUA_MACOS_MODIFIER_OPTION 4
#define DRACUA_MACOS_MODIFIER_CONTROL 8

typedef struct dracua_macos_doctor {
    int32_t accessibility_scope;    /* 0 none, 1 per_app, 2 all_apps */
    int32_t screen_recording;       /* 0 not_determined, 1 granted, 2 denied; see doctor_probe */
    int32_t direct_capture;         /* always 0 (not_determined) in this read-only probe */
    int32_t codesign_kind;          /* 0 unknown, 1 unsigned, 2 cdhash, 3 certificate_leaf, 4 developer_id */
    int32_t skylight_event_post;    /* 1 if the private per-process event call resolves */
    int32_t cg_event_post_fallback; /* 1 if the public per-process event call resolves */
    int32_t virtual_display_avail;  /* 1 if the virtual display class exists */
    int32_t post_event_access;      /* 1 if event posting permission is granted */
} dracua_macos_doctor_t;

typedef struct dracua_macos_display {
    uint32_t display_id;
    uint32_t is_main;
    double x, y, width, height; /* logical_screen points */
    uint32_t pixel_width, pixel_height;
    double scale_factor; /* pixel width over logical width */
} dracua_macos_display_t;

typedef struct dracua_macos_ax_req {
    int32_t pid;
    uint32_t node_budget;    /* 1 or more */
    uint32_t depth_budget;   /* levels below the root; 0 reads the root only */
    uint32_t time_budget_ms; /* 1 or more */
    uint64_t window_id;      /* 0 walks the whole app, including its menu bar */
} dracua_macos_ax_req_t;

typedef struct dracua_macos_ax_stats {
    uint32_t nodes_visited;
    uint32_t nodes_pending; /* known elements that were not read */
    uint32_t truncated;     /* 1 for a partial tree */
    uint32_t truncation_reason;
    uint32_t elapsed_ms;
    uint32_t bytes_written; /* written, or needed when the buffer is too small */
} dracua_macos_ax_stats_t;

typedef struct dracua_macos_capture_meta {
    uint32_t width, height;                   /* delivered image pixels */
    uint32_t original_width, original_height; /* full-resolution window pixels */
    double pixel_to_logical_x;                /* logical width over delivered width */
    double pixel_to_logical_y;                /* logical height over delivered height */
    uint32_t bytes_written; /* written, or needed when the buffer is too small */
    uint32_t reserved;      /* 0 */
} dracua_macos_capture_meta_t;

/* Returns DRACUA_MACOS_ABI_VERSION. Reads no OS state and raises no prompt. */
int32_t dracua_macos_abi_version(void);

/*
 * Read-only status. It never prompts and never asks Screen Capture for content.
 * macOS does not say whether a missing Screen Recording permission was denied or never
 * requested, so a missing one is reported as not_determined, never as denied.
 * bundle_buf receives the bundle identifier, or the signing identifier if there is no
 * bundle. *bundle_len is its full length. `out` is valid even if bundle_buf is too small.
 */
int32_t dracua_macos_doctor_probe(dracua_macos_doctor_t *out, uint8_t *bundle_buf,
                                  size_t bundle_cap, uint64_t *bundle_len);

/*
 * Lists online displays. *out_count is the full count. If it exceeds cap, the first cap
 * entries are written and the call returns DRACUA_MACOS_ERR_BUFFER_TOO_SMALL.
 */
int32_t dracua_macos_list_displays(dracua_macos_display_t *out, size_t cap, uint64_t *out_count);

/*
 * Lists windows, front to back for those on screen. include_offscreen is a set of
 * DRACUA_MACOS_WINDOWS_* flags; 0 means on-screen windows on the normal layer.
 * Keys: window_id, pid, layer, display_id (0 if on no display), is_on_screen, x, y, width,
 * height, bundle_id, title. Titles are empty without the Screen Recording permission.
 */
int32_t dracua_macos_list_windows_json(uint32_t include_offscreen, uint8_t *json_buf,
                                       size_t json_cap, uint64_t *bytes_written);

/*
 * Looks up one on-screen normal-layer window by window_id in O(1) via
 * kCGWindowListOptionIncludingWindow. Writes a one-element JSON array with the same keys
 * as dracua_macos_list_windows_json, or returns DRACUA_MACOS_ERR_WINDOW_NOT_FOUND if the
 * window is absent, off-screen, or not on layer 0.
 */
int32_t dracua_macos_find_window_json(uint64_t window_id, uint8_t *json_buf, size_t json_cap,
                                      uint64_t *bytes_written);

/*
 * Process ID of the frontmost app. macOS refreshes this value from the main run loop. A
 * call on the main thread services that loop once; a call from another thread can see an
 * old value if nothing runs the main loop.
 */
int32_t dracua_macos_frontmost_pid(int32_t *out_pid);

/*
 * Walks one app or window breadth-first. Keys: index, parent, element_id, depth, role, and,
 * when known, subrole, title, description, identifier, enabled, focused, selected, x, y,
 * width, height, value, value_truncated, value_redacted, actions. Text is capped at 512
 * bytes. Password fields report "[redacted]", and their value is never read.
 *
 * index and parent describe this one read. element_id names the element across reads of the
 * same pid and window_id. It is 1 to 2^53 - 1, and it is a fingerprint of the parent's
 * element_id, the role, the subrole, the identifier (or the title if there is none), and a
 * number that tells twins apart: elements for which all of those are equal. An element keeps
 * its element_id while it stays the same element with the same fingerprint, wherever its
 * index moves, and a new element gets an id that was never used. The one exception is a read
 * that is the same as the last one in everything it reports: ids then stay in place even if
 * the app built new elements, because new ids would look like a change.
 */
int32_t dracua_macos_ax_snapshot_json(const dracua_macos_ax_req_t *req,
                                      dracua_macos_ax_stats_t *stats, uint8_t *json_buf,
                                      size_t json_cap);

/*
 * Runs one accessibility action on the element with this element_id in the newest snapshot
 * that this process took of the same pid and window_id. Right before acting it reads the
 * element's role, subrole, identifier, and title again. If the id is not in that snapshot,
 * or the element is gone, does not answer, or no longer matches, nothing is sent and the
 * call returns DRACUA_MACOS_ERR_ELEMENT_STALE.
 * `action` is an accessibility action name from the snapshot, or "set_value", which writes
 * `value`. *out_ax_error is the raw accessibility error. Some apps report an error after
 * the action worked, so read the element again before a retry.
 * This call applies no policy: raising a window is an action too, and the daemon must
 * refuse it for background_only sessions.
 */
int32_t dracua_macos_ax_perform(int32_t pid, uint64_t window_id, const uint8_t *action_utf8,
                                size_t action_len, const uint8_t *value_utf8, size_t value_len,
                                uint64_t element_id, int32_t *out_ax_error);

/*
 * Sends input to one process without bringing it forward. DRACUA_MACOS_OK means sent, not
 * received. window_id must be a window of pid, or the call returns
 * DRACUA_MACOS_ERR_WINDOW_NOT_FOUND. modifiers is a set of DRACUA_MACOS_MODIFIER_* flags.
 * They are marked on each event, no modifier key is pressed, and a key the user is holding
 * is never added. An unknown flag is DRACUA_MACOS_ERR_INVALID_ARG.
 * mouse_click: local_x and local_y are points from the window's top-left corner (0 <= x <= width,
 *   0 <= y <= height). button is 0 left, 1 right, or 2 middle. click_count is 1 to 3; 0 means 1.
 *   extra_x and extra_y are 0. The window must be on screen, on the normal layer, and contain the
 *   point, or the call returns DRACUA_MACOS_ERR_WINDOW_NOT_FOUND.
 * mouse_hover: moves the pointer to local_x, local_y within the window. extra_x and extra_y are 0.
 * mouse_scroll: scrolls at local_x, local_y using pixel deltas extra_x (horizontal, positive
 *   scrolls right) and extra_y (vertical, positive scrolls down), matching browser DevTools
 *   mouseWheel; the macOS shim negates both axes when posting the native scroll-wheel event.
 * mouse_drag: drags from (local_x, local_y) to (extra_x, extra_y) in window-local points using
 *   button (0 left, 1 right, or 2 middle). Both endpoints must lie within the window.
 * text_unicode: types text_utf8. modifiers must be 0. The other input arguments are ignored.
 * key_code: button is the virtual key code, and click_count is the number of presses; 0
 *   means 1. Text must be empty.
 * key_name: text_utf8 is one lowercase ASCII letter, digit, or unshifted punctuation symbol
 *   (, . / ; ' [ ] \ - = `), and click_count is as for key_code. The key is looked up on the
 *   keyboard layout in use, as it is while Command is held if modifiers has Command. A character
 *   that has no key of its own there, or a layout that cannot be read for sure, is
 *   DRACUA_MACOS_ERR_UNSUPPORTED.
 * Keys go to the process, which hands them to its own key window. window_id does not aim
 * them.
 */
int32_t dracua_macos_bg_event(int32_t pid, uint64_t window_id, uint32_t kind, double local_x,
                              double local_y, double extra_x, double extra_y, uint32_t button,
                              uint32_t click_count, uint32_t modifiers, const uint8_t *text_utf8,
                              size_t text_len);

/*
 * Brings one window to the front and sends real input there, as if from the keyboard or mouse. A
 * pointer event moves the pointer. The arguments are those of dracua_macos_bg_event. This call
 * checks no grant: only a caller that holds a one-shot foreground grant may use it.
 * Any error means that no input was sent, but the window may have come forward.
 * DRACUA_MACOS_ERR_NOT_IN_FRONT means that it did not get there within 2 seconds, or that something
 * covers the point. DRACUA_MACOS_ERR_USER_INTERFERENCE means that a person pressed something first.
 * Nothing is tried twice, and the app that was in front before is never brought back.
 */
int32_t dracua_macos_fg_event(int32_t pid, uint64_t window_id, uint32_t kind, double local_x,
                              double local_y, double extra_x, double extra_y, uint32_t button,
                              uint32_t click_count, uint32_t modifiers, const uint8_t *text_utf8,
                              size_t text_len);

/*
 * Moves and resizes one window without bringing it forward. x and y are where its top-left corner
 * goes. All four numbers must be finite, and the size must be above zero. Only what differs is
 * changed. DRACUA_MACOS_ERR_UNSUPPORTED means that the window does not allow it. After
 * DRACUA_MACOS_ERR_ACTION_FAILED the window may have changed in part. After any other error it did
 * not change. DRACUA_MACOS_OK means that the app took the request. Apps may adjust a frame, so
 * read the window list again.
 */
int32_t dracua_macos_set_window_frame(int32_t pid, uint64_t window_id, double x, double y,
                                      double width, double height);

/*
 * Brings one window to the front and activates its owning application without sending keyboard or
 * pointer input. This call checks no grant: only a caller that holds a spent one-shot foreground
 * grant or authenticated human control authority may use it. Returns DRACUA_MACOS_OK only after
 * confirming the owning application is frontmost and window_id is the front normal-layer window.
 * Returns DRACUA_MACOS_ERR_NOT_IN_FRONT on deadline timeout, DRACUA_MACOS_ERR_USER_INTERFERENCE
 * if a person touches input while waiting, and never switches the previous application back.
 */
int32_t dracua_macos_focus_window(int32_t pid, uint64_t window_id);

/*
 * Counts key and mouse-button presses from this Mac's input devices. *out_count never goes
 * down, so compare two calls; one value alone means nothing. It reads counters that macOS
 * already keeps. It watches no events, sees no key or position, and asks for no permission.
 * macOS counts for the whole Mac. A press is credited to window_id only if the window's app
 * was in front at this call or at the previous call for the window, so work in another app
 * does not count. A visit that starts and ends between two calls is missed, and all windows
 * of the front app are credited alike. window_id 0 counts every press.
 * macOS may count what dracua itself sends. For up to half a second from the first send that
 * is not settled, a rise that dracua's own presses explain is held back. If they do not all show up, macOS does not count
 * them, and the presses held back are added after all.
 */
int32_t dracua_macos_human_events(uint64_t window_id, uint64_t *out_count);

/*
 * Captures one window as an sRGB JPEG without its shadow or child windows. max_edge 0 means
 * 1280, and the image is never enlarged. quality is 1 to 100; 0 means 80. timeout_ms is 1
 * to 60000 and covers the whole capture.
 */
int32_t dracua_macos_capture_window_jpeg(uint64_t window_id, uint32_t max_edge, uint32_t quality,
                                         uint32_t timeout_ms, dracua_macos_capture_meta_t *meta,
                                         uint8_t *jpeg_buf, size_t jpeg_cap);

/*
 * Captures one window without bringing it forward and runs on-device optical character
 * recognition on the captured image. Writes a JSON array of text boxes in logical_screen
 * points (top-left origin); each object has keys text, x, y, width, height, and confidence.
 * Checks Screen Recording permission first without raising a prompt and returns
 * DRACUA_MACOS_ERR_PERMISSION_MISSING if absent. max_edge 0 means 1280. max_boxes 0 means
 * 200 (clamped to 2000). timeout_ms is 1 to 60000 and covers capture plus recognition.
 * Obeys standard DRACUA_MACOS_ERR_BUFFER_TOO_SMALL size-query semantics on json_buf/json_cap.
 */
int32_t dracua_macos_ocr_window(uint64_t window_id, uint32_t max_edge, uint32_t max_boxes,
                                uint32_t timeout_ms, uint8_t *json_buf, size_t json_cap,
                                uint64_t *bytes_written);

#ifdef __cplusplus
}
#endif

#endif /* DRACUA_MACOS_ABI_H */
