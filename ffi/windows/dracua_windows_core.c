/*
 * dracua Windows shim portable C11 core.
 *
 * Compiles cleanly under C11 on both macOS and Windows with zero OS headers. Holds all
 * pure, deterministic Windows rules (#49 Per-Monitor V2 multi-monitor coordinate math,
 * UIPI integrity-level gating, secure/locked desktop state checks, PostMessageW surface
 * allowlist, UIA sensitive-field redaction, 53-bit RuntimeId hashing, and buffer-protocol
 * helpers) plus fail-closed non-Windows host entrypoints for all 12 ABI symbols.
 */
#include "dracua_windows_internal.h"

#include <math.h>
#include <string.h>

static int is_valid_display(const dracua_windows_display_t *d) {
    if (!d) return 0;
    if (!isfinite(d->x) || !isfinite(d->y) || !isfinite(d->width) || !isfinite(d->height)) {
        return 0;
    }
    if (!isfinite(d->scale_factor)) return 0;
    if (d->width <= 0.0 || d->height <= 0.0 || d->scale_factor <= 0.0) return 0;
    return 1;
}

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static int ascii_ieq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (ascii_lower(*a) != ascii_lower(*b)) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int ascii_icontains(const char *haystack, const char *needle) {
    if (!haystack || !needle || *needle == '\0') return 0;
    size_t nlen = strlen(needle);
    size_t hlen = strlen(haystack);
    if (nlen > hlen) return 0;
    for (size_t i = 0; i <= hlen - nlen; i++) {
        size_t j = 0;
        while (j < nlen && ascii_lower(haystack[i + j]) == ascii_lower(needle[j])) {
            j++;
        }
        if (j == nlen) return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- #49 DPI coordinate math */

int32_t dracua_win_phys_to_local_dip(const dracua_windows_display_t *display, double phys_x,
                                     double phys_y, double *out_dip_x, double *out_dip_y) {
    if (!is_valid_display(display) || !out_dip_x || !out_dip_y) {
        return DRACUA_WINDOWS_ERR_INVALID_ARG;
    }
    if (!isfinite(phys_x) || !isfinite(phys_y)) {
        return DRACUA_WINDOWS_ERR_INVALID_ARG;
    }
    *out_dip_x = (phys_x - display->x) / display->scale_factor;
    *out_dip_y = (phys_y - display->y) / display->scale_factor;
    return DRACUA_WINDOWS_OK;
}

int32_t dracua_win_local_dip_to_phys(const dracua_windows_display_t *display, double dip_x,
                                     double dip_y, double *out_phys_x, double *out_phys_y) {
    if (!is_valid_display(display) || !out_phys_x || !out_phys_y) {
        return DRACUA_WINDOWS_ERR_INVALID_ARG;
    }
    if (!isfinite(dip_x) || !isfinite(dip_y)) {
        return DRACUA_WINDOWS_ERR_INVALID_ARG;
    }
    *out_phys_x = display->x + dip_x * display->scale_factor;
    *out_phys_y = display->y + dip_y * display->scale_factor;
    return DRACUA_WINDOWS_OK;
}

int32_t dracua_win_find_display_for_phys_point(const dracua_windows_display_t *displays,
                                               size_t count, double phys_x, double phys_y,
                                               size_t *out_index) {
    if (!displays || count == 0 || !out_index) {
        return DRACUA_WINDOWS_ERR_INVALID_ARG;
    }
    if (!isfinite(phys_x) || !isfinite(phys_y)) {
        return DRACUA_WINDOWS_ERR_INVALID_ARG;
    }
    /* Half-open [x, x + width) x [y, y + height) matches MONITORINFOEX.rcMonitor strictly. */
    for (size_t i = 0; i < count; i++) {
        const dracua_windows_display_t *d = &displays[i];
        if (!is_valid_display(d)) continue;
        if (phys_x >= d->x && phys_x < d->x + d->width && phys_y >= d->y &&
            phys_y < d->y + d->height) {
            *out_index = i;
            return DRACUA_WINDOWS_OK;
        }
    }
    return DRACUA_WINDOWS_ERR_WINDOW_NOT_FOUND;
}

int32_t dracua_win_phys_to_virtual_desk_abs(double phys_x, double phys_y, double vdesk_x,
                                            double vdesk_y, double vdesk_w, double vdesk_h,
                                            int32_t *out_abs_x, int32_t *out_abs_y) {
    if (!out_abs_x || !out_abs_y) return DRACUA_WINDOWS_ERR_INVALID_ARG;
    if (!isfinite(phys_x) || !isfinite(phys_y) || !isfinite(vdesk_x) || !isfinite(vdesk_y) ||
        !isfinite(vdesk_w) || !isfinite(vdesk_h)) {
        return DRACUA_WINDOWS_ERR_INVALID_ARG;
    }
    if (vdesk_w <= 0.0 || vdesk_h <= 0.0) {
        return DRACUA_WINDOWS_ERR_INVALID_ARG;
    }

    double norm_x = 0.0;
    double norm_y = 0.0;
    if (vdesk_w > 1.0) {
        norm_x = (phys_x - vdesk_x) / (vdesk_w - 1.0);
    }
    if (vdesk_h > 1.0) {
        norm_y = (phys_y - vdesk_y) / (vdesk_h - 1.0);
    }
    if (norm_x < 0.0) norm_x = 0.0;
    if (norm_x > 1.0) norm_x = 1.0;
    if (norm_y < 0.0) norm_y = 0.0;
    if (norm_y > 1.0) norm_y = 1.0;

    int32_t ax = (int32_t)floor(norm_x * 65535.0 + 0.5);
    int32_t ay = (int32_t)floor(norm_y * 65535.0 + 0.5);
    if (ax < 0) ax = 0;
    if (ax > 65535) ax = 65535;
    if (ay < 0) ay = 0;
    if (ay > 65535) ay = 65535;

    *out_abs_x = ax;
    *out_abs_y = ay;
    return DRACUA_WINDOWS_OK;
}

int32_t dracua_win_displays_are_disjoint(const dracua_windows_display_t *displays, size_t count) {
    if (!displays && count > 0) return 0;
    for (size_t i = 0; i < count; i++) {
        if (!is_valid_display(&displays[i])) return 0;
        for (size_t j = i + 1; j < count; j++) {
            if (!is_valid_display(&displays[j])) return 0;
            const dracua_windows_display_t *a = &displays[i];
            const dracua_windows_display_t *b = &displays[j];
            int separated = (a->x + a->width <= b->x) || (b->x + b->width <= a->x) ||
                            (a->y + a->height <= b->y) || (b->y + b->height <= a->y);
            if (!separated) return 0;
        }
    }
    return 1;
}

/* ---------------------------------------------------------------- UIPI & desktop gates */

int32_t dracua_win_check_uipi(uint32_t caller_rid, uint32_t target_rid, int32_t caller_uiaccess) {
    /* Elevated (High) and System targets are always refused; dracua never elevates. */
    if (target_rid >= DRACUA_WIN_RID_HIGH) {
        return DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED;
    }
    if (target_rid > caller_rid) {
        /* UIAccess at Medium integrity may bridge only up to Medium+ non-elevated UI. */
        if (caller_uiaccess != 0 && caller_rid >= DRACUA_WIN_RID_MEDIUM &&
            target_rid <= DRACUA_WIN_RID_MEDIUM_PLUS) {
            return DRACUA_WINDOWS_OK;
        }
        return DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED;
    }
    return DRACUA_WINDOWS_OK;
}

int32_t dracua_win_check_session_match(uint32_t caller_session_id, uint32_t target_session_id) {
    if (caller_session_id != target_session_id) {
        return DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED;
    }
    return DRACUA_WINDOWS_OK;
}

int32_t dracua_win_check_desktop_state(int32_t input_desktop_open_ok, const char *desktop_name,
                                       int32_t wts_connect_state, int32_t session_locked,
                                       int32_t display_asleep) {
    if (!input_desktop_open_ok) {
        return DRACUA_WINDOWS_ERR_WIN_SECURE_DESKTOP;
    }
    if (!desktop_name || !ascii_ieq(desktop_name, "Default")) {
        return DRACUA_WINDOWS_ERR_WIN_SECURE_DESKTOP;
    }
    if (wts_connect_state != DRACUA_WIN_WTS_ACTIVE || session_locked != 0) {
        return DRACUA_WINDOWS_ERR_SCREEN_LOCKED;
    }
    if (display_asleep != 0) {
        return DRACUA_WINDOWS_ERR_DISPLAY_ASLEEP;
    }
    return DRACUA_WINDOWS_OK;
}

int32_t dracua_win_check_human_hooks(int32_t kb_hook_installed, int32_t ms_hook_installed,
                                     int32_t hook_loop_running) {
    if (kb_hook_installed == 0 || ms_hook_installed == 0 || hook_loop_running == 0) {
        return DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE;
    }
    return DRACUA_WINDOWS_OK;
}

/* ---------------------------------------------------------------- surface & redaction */

int32_t dracua_win_bg_surface_allowed(uint32_t surface_kind, int32_t has_client_point,
                                      double client_x, double client_y) {
    /* Only verified classic Win32 controls accept PostMessageW background input. */
    if (surface_kind != DRACUA_WINDOWS_SURFACE_UIA_WIN32) {
        return DRACUA_WINDOWS_ERR_WIN_SURFACE_UNSUPPORTED;
    }
    if (has_client_point != 0) {
        if (!isfinite(client_x) || !isfinite(client_y)) {
            return DRACUA_WINDOWS_ERR_INVALID_ARG;
        }
        if (client_x < -32768.0 || client_x > 32767.0 || client_y < -32768.0 ||
            client_y > 32767.0) {
            return DRACUA_WINDOWS_ERR_INVALID_ARG;
        }
    }
    return DRACUA_WINDOWS_OK;
}

int32_t dracua_win_validate_modifiers(uint32_t modifiers, int32_t is_background) {
    if ((modifiers & ~DRACUA_WIN_MODIFIER_KNOWN_MASK) != 0u) {
        return DRACUA_WINDOWS_ERR_UNSUPPORTED;
    }
    if (is_background != 0 && modifiers != 0u) {
        return DRACUA_WINDOWS_ERR_UNSUPPORTED;
    }
    return DRACUA_WINDOWS_OK;
}

int32_t dracua_win_modifier_vks(uint32_t modifiers, uint16_t out_vks[4], size_t *out_count) {
    if (!out_vks || !out_count) {
        return DRACUA_WINDOWS_ERR_INVALID_ARG;
    }
    *out_count = 0;
    int32_t rc = dracua_win_validate_modifiers(modifiers, 0);
    if (rc != DRACUA_WINDOWS_OK) {
        return rc;
    }
    size_t n = 0;
    if ((modifiers & DRACUA_WINDOWS_MODIFIER_CONTROL) != 0u) {
        out_vks[n++] = DRACUA_WIN_VK_CONTROL;
    }
    if ((modifiers & DRACUA_WINDOWS_MODIFIER_SHIFT) != 0u) {
        out_vks[n++] = DRACUA_WIN_VK_SHIFT;
    }
    if ((modifiers & DRACUA_WINDOWS_MODIFIER_OPTION) != 0u) {
        out_vks[n++] = DRACUA_WIN_VK_MENU;
    }
    if ((modifiers & DRACUA_WINDOWS_MODIFIER_COMMAND) != 0u) {
        out_vks[n++] = DRACUA_WIN_VK_LWIN;
    }
    *out_count = n;
    return DRACUA_WINDOWS_OK;
}

static int utf8_eq_literal(const uint8_t *buf, size_t len, const char *lit) {
    size_t lit_len = strlen(lit);
    if (len != lit_len) return 0;
    return memcmp(buf, lit, lit_len) == 0;
}

int32_t dracua_win_classify_ax_action(const uint8_t *action_utf8, size_t action_len) {
    if (!action_utf8 || action_len == 0) return DRACUA_WIN_ACTION_UNKNOWN;
    if (utf8_eq_literal(action_utf8, action_len, "press")) return DRACUA_WIN_ACTION_PRESS;
    if (utf8_eq_literal(action_utf8, action_len, "invoke")) return DRACUA_WIN_ACTION_INVOKE;
    if (utf8_eq_literal(action_utf8, action_len, "toggle")) return DRACUA_WIN_ACTION_TOGGLE;
    if (utf8_eq_literal(action_utf8, action_len, "select")) return DRACUA_WIN_ACTION_SELECT;
    if (utf8_eq_literal(action_utf8, action_len, "set_value")) return DRACUA_WIN_ACTION_SET_VALUE;
    if (utf8_eq_literal(action_utf8, action_len, "focus")) return DRACUA_WIN_ACTION_FOCUS;
    return DRACUA_WIN_ACTION_UNKNOWN;
}

int32_t dracua_win_check_ax_action(int32_t action_kind) {
    if (action_kind == DRACUA_WIN_ACTION_FOCUS) return DRACUA_WINDOWS_ERR_BACKGROUND_UNAVAILABLE;
    if (action_kind == DRACUA_WIN_ACTION_PRESS || action_kind == DRACUA_WIN_ACTION_INVOKE ||
        action_kind == DRACUA_WIN_ACTION_TOGGLE || action_kind == DRACUA_WIN_ACTION_SELECT ||
        action_kind == DRACUA_WIN_ACTION_SET_VALUE) {
        return DRACUA_WINDOWS_OK;
    }
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

size_t dracua_win_actions_json(uint32_t pattern_mask, char *out, size_t cap) {
    static const struct {
        uint32_t any_of;
        const char *name;
    } ACTIONS[] = {
        {DRACUA_WIN_PATTERN_INVOKE | DRACUA_WIN_PATTERN_TOGGLE, "press"},
        {DRACUA_WIN_PATTERN_INVOKE, "invoke"},
        {DRACUA_WIN_PATTERN_TOGGLE, "toggle"},
        {DRACUA_WIN_PATTERN_SELECT, "select"},
        {DRACUA_WIN_PATTERN_SET_VALUE, "set_value"},
    };
    if (!out || cap < 3) return 0;
    size_t n = 0;
    out[n++] = '[';
    for (size_t i = 0; i < sizeof(ACTIONS) / sizeof(ACTIONS[0]); i++) {
        if ((pattern_mask & ACTIONS[i].any_of) == 0u) continue;
        size_t len = strlen(ACTIONS[i].name);
        /* Comma, two quotes, the name, and then the closing bracket and NUL. */
        if (n + len + 5 > cap) return 0;
        if (n > 1) out[n++] = ',';
        out[n++] = '"';
        memcpy(out + n, ACTIONS[i].name, len);
        n += len;
        out[n++] = '"';
    }
    out[n++] = ']';
    out[n] = '\0';
    return n;
}

int32_t dracua_win_should_redact_uia_element(int32_t is_password, int32_t control_type_id,
                                             const char *name_utf8,
                                             const char *automation_id_utf8) {
    if (is_password != 0) return 1;
    if (control_type_id != DRACUA_WIN_UIA_EDIT_CONTROL_TYPE) return 0;

    static const char *const SENSITIVE_TERMS[] = {
        "password", "passwd", "passcode", "passphrase", "secret", "pin",
        "token",    "otp",    "cvv",      "ssn",        "apikey", "api_key",
        "api-key",
    };
    const size_t n = sizeof(SENSITIVE_TERMS) / sizeof(SENSITIVE_TERMS[0]);
    for (size_t i = 0; i < n; i++) {
        if (ascii_icontains(name_utf8, SENSITIVE_TERMS[i]) ||
            ascii_icontains(automation_id_utf8, SENSITIVE_TERMS[i])) {
            return 1;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- RuntimeId hash & buffers */

uint64_t dracua_win_hash_runtime_id(uint64_t epoch, const int32_t *runtime_id,
                                    size_t runtime_id_len, uint32_t twin_ordinal) {
    /* FNV-1a 64-bit mixed with epoch and twin_ordinal, masked to 53-bit JSON-safe range. */
    uint64_t h = 14695981039346656037ULL;
    for (size_t b = 0; b < 8; b++) {
        h ^= (epoch >> (b * 8)) & 0xFFu;
        h *= 1099511628211ULL;
    }
    if (runtime_id) {
        for (size_t i = 0; i < runtime_id_len; i++) {
            uint32_t v = (uint32_t)runtime_id[i];
            for (size_t b = 0; b < 4; b++) {
                h ^= (v >> (b * 8)) & 0xFFu;
                h *= 1099511628211ULL;
            }
        }
    }
    for (size_t b = 0; b < 4; b++) {
        h ^= (twin_ordinal >> (b * 8)) & 0xFFu;
        h *= 1099511628211ULL;
    }
    uint64_t id = h & DRACUA_WIN_ELEMENT_ID_MASK;
    return id == 0 ? 1ULL : id;
}

int32_t dracua_win_copy_utf8_buf(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap,
                                 uint64_t *out_len) {
    if (!out_len) return DRACUA_WINDOWS_ERR_INVALID_ARG;
    if (src_len > 0 && !src) return DRACUA_WINDOWS_ERR_INVALID_ARG;
    if (dst_cap > 0 && !dst) return DRACUA_WINDOWS_ERR_INVALID_ARG;
    *out_len = (uint64_t)src_len;
    if (src_len > dst_cap) {
        return DRACUA_WINDOWS_ERR_BUFFER_TOO_SMALL;
    }
    if (src_len > 0) {
        memcpy(dst, src, src_len);
    }
    return DRACUA_WINDOWS_OK;
}

/* ---------------------------------------------------------------- Non-Windows host stubs */
#ifndef _WIN32

int32_t dracua_windows_abi_version(void) { return DRACUA_WINDOWS_ABI_VERSION; }

int32_t dracua_windows_doctor_probe(dracua_windows_doctor_t *out, uint8_t *app_buf, size_t app_cap,
                                    uint64_t *app_len) {
    (void)app_buf;
    (void)app_cap;
    if (out) memset(out, 0, sizeof(*out));
    if (app_len) *app_len = 0;
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

int32_t dracua_windows_list_displays(dracua_windows_display_t *out, size_t cap,
                                     uint64_t *out_count) {
    (void)out;
    (void)cap;
    if (out_count) *out_count = 0;
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

int32_t dracua_windows_list_windows_json(uint32_t include_offscreen, uint8_t *json_buf,
                                         size_t json_cap, uint64_t *bytes_written) {
    (void)include_offscreen;
    (void)json_buf;
    (void)json_cap;
    if (bytes_written) *bytes_written = 0;
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

int32_t dracua_windows_frontmost_pid(int32_t *out_pid) {
    if (out_pid) *out_pid = 0;
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

int32_t dracua_windows_ax_snapshot_json(const dracua_windows_ax_req_t *req,
                                        dracua_windows_ax_stats_t *stats, uint8_t *json_buf,
                                        size_t json_cap) {
    (void)req;
    (void)json_buf;
    (void)json_cap;
    if (stats) memset(stats, 0, sizeof(*stats));
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

int32_t dracua_windows_ax_perform(int32_t pid, uint64_t window_id, const uint8_t *action_utf8,
                                  size_t action_len, const uint8_t *value_utf8, size_t value_len,
                                  uint64_t element_id, int32_t *out_ax_error) {
    (void)pid;
    (void)window_id;
    (void)action_utf8;
    (void)action_len;
    (void)value_utf8;
    (void)value_len;
    (void)element_id;
    if (out_ax_error) *out_ax_error = 0;
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

int32_t dracua_windows_bg_event(int32_t pid, uint64_t window_id, uint32_t surface_kind,
                                const dracua_windows_event_t *event, const uint8_t *text_utf8,
                                size_t text_len) {
    (void)pid;
    (void)window_id;
    (void)surface_kind;
    (void)event;
    (void)text_utf8;
    (void)text_len;
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

int32_t dracua_windows_foreground_input(int32_t pid, uint64_t window_id,
                                        const dracua_windows_event_t *event,
                                        const uint8_t *text_utf8, size_t text_len) {
    (void)pid;
    (void)window_id;
    (void)event;
    (void)text_utf8;
    (void)text_len;
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

int32_t dracua_windows_set_window_frame(int32_t pid, uint64_t window_id,
                                        const dracua_windows_frame_t *frame) {
    (void)pid;
    (void)window_id;
    (void)frame;
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

int32_t dracua_windows_human_events(uint64_t window_id, uint64_t *out_count) {
    (void)window_id;
    if (out_count) *out_count = 0;
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

int32_t dracua_windows_capture_window_jpeg(uint64_t window_id, uint32_t max_edge, uint32_t quality,
                                           uint32_t timeout_ms, dracua_windows_capture_t *meta,
                                           uint8_t *jpeg_buf, size_t jpeg_cap) {
    (void)window_id;
    (void)max_edge;
    (void)quality;
    (void)timeout_ms;
    (void)jpeg_buf;
    (void)jpeg_cap;
    if (meta) memset(meta, 0, sizeof(*meta));
    return DRACUA_WINDOWS_ERR_UNSUPPORTED;
}

#endif /* !_WIN32 */
