/*
 * dracua Linux portable C11 core.
 *
 * Compiles and links identically on macOS and Linux with zero X11, Wayland, PipeWire,
 * or D-Bus headers. Contains all pure, deterministic Linux driver logic:
 * - Session environment classification (Wayland, X11, Xvfb, HeadlessWayland, Unknown)
 * - AT-SPI2 password and sensitive-descendant redaction plus GTK3 chunk/depth budgets
 * - Wayland portal grant state machine and opaque restore token metadata validation
 * - Background vs. foreground input route selection honoring background_only
 * - Monotonic 53-bit AT-SPI2 element_id allocation and staleness revalidation
 * - Caller-owned buffer sizing protocol and argument validation
 * - Fail-closed non-Linux ABI entrypoints returning DRACUA_LINUX_ERR_UNSUPPORTED (-14)
 */
#include "dracua_linux_internal.h"

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- ASCII helpers */

static int32_t dracua_non_empty(const char *s) {
    return (s != NULL && s[0] != '\0') ? 1 : 0;
}

static char dracua_ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int32_t dracua_ascii_eq_ci(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return 0;
    }
    while (*a != '\0' && *b != '\0') {
        if (dracua_ascii_lower(*a) != dracua_ascii_lower(*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

static int32_t dracua_ascii_starts_with_ci(const char *haystack, const char *prefix) {
    if (haystack == NULL || prefix == NULL) {
        return 0;
    }
    while (*prefix != '\0') {
        if (*haystack == '\0') {
            return 0;
        }
        if (dracua_ascii_lower(*haystack) != dracua_ascii_lower(*prefix)) {
            return 0;
        }
        haystack++;
        prefix++;
    }
    return 1;
}

static int32_t dracua_ascii_contains_ci(const char *haystack, const char *needle) {
    if (haystack == NULL || needle == NULL || needle[0] == '\0') {
        return 0;
    }
    for (const char *h = haystack; *h != '\0'; h++) {
        const char *p = h;
        const char *q = needle;
        while (*p != '\0' && *q != '\0' &&
               dracua_ascii_lower(*p) == dracua_ascii_lower(*q)) {
            p++;
            q++;
        }
        if (*q == '\0') {
            return 1;
        }
    }
    return 0;
}

static uint64_t dracua_fnv1a64(uint64_t basis, const uint8_t *bytes, size_t len) {
    uint64_t h = basis;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)bytes[i];
        h *= 1099511628211ULL;
    }
    return h;
}

/* ---------------------------------------------------------------- session classifier */

static int32_t dracua_x11_is_isolated_display(const char *display) {
    if (!dracua_non_empty(display)) {
        return 0;
    }
    const char *colon = strrchr(display, ':');
    if (colon == NULL || colon[1] == '\0') {
        return 0;
    }
    const char *p = colon + 1;
    if (*p < '0' || *p > '9') {
        return 0;
    }
    uint32_t num = 0u;
    while (*p >= '0' && *p <= '9') {
        uint32_t digit = (uint32_t)(*p - '0');
        if (num > 65535u) {
            return 0;
        }
        num = num * 10u + digit;
        p++;
    }
    if (*p == '.') {
        p++;
        if (*p < '0' || *p > '9') {
            return 0;
        }
        while (*p >= '0' && *p <= '9') {
            p++;
        }
    }
    if (*p != '\0') {
        return 0;
    }
    /* Display :0 / :0.0 is the primary host display and is never an isolated Xvfb display. */
    return (num > 0u) ? 1 : 0;
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_classify_session(const char *wayland_display,
                                                            const char *x11_display,
                                                            const char *xdg_session_type,
                                                            int32_t is_xvfb) {
    int32_t has_wayland = dracua_non_empty(wayland_display);
    int32_t has_x11 = dracua_non_empty(x11_display);

    if (is_xvfb != 0 && has_x11 && dracua_x11_is_isolated_display(x11_display)) {
        return DRACUA_LINUX_SESSION_XVFB;
    }

    if (has_wayland) {
        if (dracua_ascii_eq_ci(xdg_session_type, "headless-wayland") ||
            dracua_ascii_eq_ci(xdg_session_type, "headless_wayland") ||
            dracua_ascii_starts_with_ci(wayland_display, "dracua-headless-") ||
            dracua_ascii_starts_with_ci(wayland_display, "headless-")) {
            return DRACUA_LINUX_SESSION_HEADLESS_WAYLAND;
        }
        if (dracua_ascii_eq_ci(xdg_session_type, "x11") && has_x11) {
            return DRACUA_LINUX_SESSION_X11;
        }
        return DRACUA_LINUX_SESSION_WAYLAND;
    }

    if (has_x11) {
        return DRACUA_LINUX_SESSION_X11;
    }

    return DRACUA_LINUX_SESSION_UNKNOWN;
}

DRACUA_LINUX_INTERNAL dracua_linux_session_caps_t dracua_linux_session_capabilities(
    int32_t session_kind) {
    dracua_linux_session_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.session_kind = session_kind;

    switch (session_kind) {
        case DRACUA_LINUX_SESSION_WAYLAND:
            caps.portal_grant_required = 1;
            caps.atspi_supported = 1;
            caps.x11_windowing_supported = 0;
            caps.isolated_headless = 0;
            caps.global_coords_available = 0;
            break;
        case DRACUA_LINUX_SESSION_X11:
            caps.portal_grant_required = 0;
            caps.atspi_supported = 1;
            caps.x11_windowing_supported = 1;
            caps.isolated_headless = 0;
            caps.global_coords_available = 1;
            break;
        case DRACUA_LINUX_SESSION_XVFB:
            caps.portal_grant_required = 0;
            caps.atspi_supported = 1;
            caps.x11_windowing_supported = 1;
            caps.isolated_headless = 1;
            caps.global_coords_available = 1;
            break;
        case DRACUA_LINUX_SESSION_HEADLESS_WAYLAND:
            caps.portal_grant_required = 0;
            caps.atspi_supported = 1;
            caps.x11_windowing_supported = 0;
            caps.isolated_headless = 1;
            caps.global_coords_available = 0;
            break;
        default:
            caps.session_kind = DRACUA_LINUX_SESSION_UNKNOWN;
            break;
    }
    return caps;
}

/* ---------------------------------------------------------------- AT-SPI2 redaction & budgets */

DRACUA_LINUX_INTERNAL int32_t dracua_linux_should_redact_node(uint32_t role_id,
                                                              uint32_t state_bits,
                                                              const char *name,
                                                              int32_t within_sensitive) {
    if (within_sensitive != 0) {
        return 1;
    }
    if (role_id == DRACUA_LINUX_ATSPI_ROLE_PASSWORD_TEXT) {
        return 1;
    }
    if ((state_bits & (DRACUA_LINUX_NODE_FLAG_SECRET | DRACUA_LINUX_NODE_FLAG_PROTECTED)) != 0u) {
        return 1;
    }
    if (dracua_non_empty(name)) {
        static const char *const SENSITIVE_LABELS[] = {
            "password",
            "passwd",
            "passphrase",
            "passcode",
            "secret",
            "private key",
            "private_key",
            "api key",
            "api_key",
            "api-key",
            "access_key",
            "access token",
            "restore token",
            "one-time code",
            "2fa",
        };
        size_t n = sizeof(SENSITIVE_LABELS) / sizeof(SENSITIVE_LABELS[0]);
        for (size_t i = 0; i < n; i++) {
            if (dracua_ascii_contains_ci(name, SENSITIVE_LABELS[i])) {
                return 1;
            }
        }
    }
    return 0;
}

DRACUA_LINUX_INTERNAL uint32_t dracua_linux_gtk3_chunk_count(uint32_t remaining_children,
                                                             uint32_t requested_chunk) {
    if (remaining_children == 0u) {
        return 0u;
    }
    uint32_t chunk = requested_chunk;
    if (chunk < DRACUA_LINUX_GTK3_CHUNK_MIN) {
        chunk = DRACUA_LINUX_GTK3_CHUNK_MIN;
    } else if (chunk > DRACUA_LINUX_GTK3_CHUNK_MAX) {
        chunk = DRACUA_LINUX_GTK3_CHUNK_MAX;
    }
    return (remaining_children < chunk) ? remaining_children : chunk;
}

DRACUA_LINUX_INTERNAL void dracua_linux_budget_init(dracua_linux_budget_t *b,
                                                    const dracua_linux_ax_req_t *req,
                                                    uint32_t chunk_size) {
    if (b == NULL) {
        return;
    }
    memset(b, 0, sizeof(*b));
    if (req != NULL) {
        b->node_budget = (req->node_budget == 0u) ? 1u : req->node_budget;
        b->depth_budget = req->depth_budget;
        b->time_budget_ms = (req->time_budget_ms == 0u) ? 1u : req->time_budget_ms;
    } else {
        b->node_budget = DRACUA_LINUX_DEFAULT_NODE_BUDGET;
        b->depth_budget = DRACUA_LINUX_DEFAULT_DEPTH_BUDGET;
        b->time_budget_ms = DRACUA_LINUX_DEFAULT_TIME_BUDGET_MS;
    }
    if (chunk_size < DRACUA_LINUX_GTK3_CHUNK_MIN) {
        b->chunk_size = DRACUA_LINUX_GTK3_CHUNK_MIN;
    } else if (chunk_size > DRACUA_LINUX_GTK3_CHUNK_MAX) {
        b->chunk_size = DRACUA_LINUX_GTK3_CHUNK_MAX;
    } else {
        b->chunk_size = chunk_size;
    }
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_budget_try_visit(dracua_linux_budget_t *b,
                                                            uint32_t depth,
                                                            uint32_t elapsed_ms) {
    if (b == NULL) {
        return 0;
    }
    if (elapsed_ms >= b->time_budget_ms) {
        b->truncated = 1u;
        b->truncation_reason = DRACUA_LINUX_TRUNCATED_TIME;
        b->nodes_pending++;
        return 0;
    }
    if (depth > b->depth_budget) {
        b->truncated = 1u;
        if (b->truncation_reason == DRACUA_LINUX_TRUNCATED_NONE) {
            b->truncation_reason = DRACUA_LINUX_TRUNCATED_DEPTH;
        }
        b->nodes_pending++;
        return 0;
    }
    if (b->nodes_visited >= b->node_budget) {
        b->truncated = 1u;
        b->truncation_reason = DRACUA_LINUX_TRUNCATED_NODES;
        b->nodes_pending++;
        return 0;
    }
    b->nodes_visited++;
    return 1;
}

/* ---------------------------------------------------------------- portal state machine */

DRACUA_LINUX_INTERNAL int32_t dracua_linux_portal_check_grant(
    const dracua_linux_portal_state_t *state, int32_t needs_input, int32_t needs_capture) {
    if (state == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }

    switch (state->session_kind) {
        case DRACUA_LINUX_SESSION_WAYLAND:
            if (state->portal_grant_state != DRACUA_LINUX_PORTAL_GRANTED) {
                return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
            }
            if (needs_input != 0) {
                if (state->remote_desktop_active == 0 || state->eis_connected == 0) {
                    return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
                }
            }
            if (needs_capture != 0) {
                if (state->screencast_active == 0) {
                    return DRACUA_LINUX_ERR_PIPEWIRE_UNAVAILABLE;
                }
            }
            return DRACUA_LINUX_OK;

        case DRACUA_LINUX_SESSION_X11:
        case DRACUA_LINUX_SESSION_XVFB:
        case DRACUA_LINUX_SESSION_HEADLESS_WAYLAND:
            return DRACUA_LINUX_OK;

        default:
            return DRACUA_LINUX_ERR_COMPOSITOR_UNSUPPORTED;
    }
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_validate_restore_token_meta(
    const uint8_t *raw_token, size_t raw_len, uint32_t persist_mode,
    dracua_linux_restore_meta_t *out_meta) {
    if (out_meta == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    memset(out_meta, 0, sizeof(*out_meta));

    if (persist_mode > 2u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (raw_token == NULL || raw_len == 0u) {
        if (persist_mode == 0u) {
            out_meta->valid = 1;
            out_meta->has_token = 0;
            out_meta->persist_mode = 0u;
            return DRACUA_LINUX_OK;
        }
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (raw_len > 4096u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    /* Reject control characters or whitespace that could corrupt metadata/storage. */
    for (size_t i = 0; i < raw_len; i++) {
        uint8_t c = raw_token[i];
        if (c < 0x21u || c == 0x7Fu) {
            return DRACUA_LINUX_ERR_INVALID_ARG;
        }
    }

    out_meta->valid = 1;
    out_meta->has_token = 1;
    out_meta->persist_mode = persist_mode;
    out_meta->byte_len = (uint32_t)raw_len;
    memcpy(out_meta->redacted_label, "[redacted-portal-token]", 24u);
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_INTERNAL void dracua_linux_portal_lifecycle_init(dracua_linux_portal_lifecycle_t *lc,
                                                              int32_t session_kind) {
    if (lc == NULL) {
        return;
    }
    memset(lc, 0, sizeof(*lc));
    lc->next_handle = 1u;
    lc->state.session_kind = session_kind;
    lc->state.portal_grant_state = (session_kind == DRACUA_LINUX_SESSION_WAYLAND)
                                       ? DRACUA_LINUX_PORTAL_REQUIRED
                                       : DRACUA_LINUX_PORTAL_NOT_APPLICABLE;
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_portal_lifecycle_activate(
    dracua_linux_portal_lifecycle_t *lc, int32_t remote_desktop, int32_t screencast,
    int32_t eis_connected, const dracua_linux_restore_meta_t *restore_meta,
    uint64_t *out_handle) {
    if (lc == NULL || out_handle == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_handle = 0u;
    if (lc->state.session_kind != DRACUA_LINUX_SESSION_WAYLAND) {
        return DRACUA_LINUX_ERR_UNSUPPORTED;
    }
    if (remote_desktop == 0 && screencast == 0) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    uint64_t handle = lc->next_handle++;
    if (handle == 0u) {
        handle = lc->next_handle++;
    }
    lc->active_handle = handle;
    lc->state.portal_grant_state = DRACUA_LINUX_PORTAL_GRANTED;
    lc->state.remote_desktop_active = (remote_desktop != 0) ? 1 : 0;
    lc->state.screencast_active = (screencast != 0) ? 1 : 0;
    lc->state.eis_connected = (remote_desktop != 0 && eis_connected != 0) ? 1 : 0;
    if (restore_meta != NULL && restore_meta->valid != 0 && restore_meta->has_token != 0) {
        lc->restore_meta = *restore_meta;
        lc->state.has_restore_token = 1;
        lc->state.persist_mode = restore_meta->persist_mode;
    } else {
        memset(&lc->restore_meta, 0, sizeof(lc->restore_meta));
        lc->state.has_restore_token = 0;
        lc->state.persist_mode = 0u;
    }
    *out_handle = handle;
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_portal_lifecycle_close(
    dracua_linux_portal_lifecycle_t *lc, uint64_t handle) {
    if (lc == NULL || handle == 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (lc->active_handle == 0u || lc->active_handle != handle) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    lc->active_handle = 0u;
    lc->state.remote_desktop_active = 0;
    lc->state.screencast_active = 0;
    lc->state.eis_connected = 0;
    lc->state.portal_grant_state = (lc->state.session_kind == DRACUA_LINUX_SESSION_WAYLAND)
                                       ? DRACUA_LINUX_PORTAL_REQUIRED
                                       : DRACUA_LINUX_PORTAL_NOT_APPLICABLE;
    return DRACUA_LINUX_OK;
}

/* ---------------------------------------------------------------- input route selector */

DRACUA_LINUX_INTERNAL int32_t dracua_linux_select_input_route(
    int32_t session_kind, int32_t background_only, int32_t has_atspi_action,
    int32_t has_foreground_grant, const dracua_linux_portal_state_t *portal,
    int32_t *out_route) {
    if (out_route == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_route = DRACUA_LINUX_ROUTE_NONE;

    if (session_kind == DRACUA_LINUX_SESSION_UNKNOWN) {
        return DRACUA_LINUX_ERR_COMPOSITOR_UNSUPPORTED;
    }

    /* Rung 1: AT-SPI2 semantic DoAction / EditableText always takes priority. */
    if (has_atspi_action != 0) {
        *out_route = DRACUA_LINUX_ROUTE_ATSPI;
        return DRACUA_LINUX_OK;
    }

    /* Rung 2: Isolated Xvfb display scoping is safe under background_only. */
    if (session_kind == DRACUA_LINUX_SESSION_XVFB && background_only != 0) {
        *out_route = DRACUA_LINUX_ROUTE_XVFB_SCOPED;
        return DRACUA_LINUX_OK;
    }

    /* Hard wall: host Wayland, host X11 XTest, and headless Wayland refuse Rung 4 under background_only. */
    if (background_only != 0) {
        return DRACUA_LINUX_ERR_BACKGROUND_UNAVAILABLE;
    }

    /* Rung 4: Foreground HID requires an explicit one-shot foreground grant. */
    if (has_foreground_grant == 0) {
        return DRACUA_LINUX_ERR_PERMISSION_MISSING;
    }

    if (session_kind == DRACUA_LINUX_SESSION_WAYLAND) {
        if (portal == NULL) {
            return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
        }
        int32_t grant_rc = dracua_linux_portal_check_grant(portal, 1, 0);
        if (grant_rc != DRACUA_LINUX_OK) {
            return grant_rc;
        }
        *out_route = DRACUA_LINUX_ROUTE_PORTAL_EIS;
        return DRACUA_LINUX_OK;
    }

    if (session_kind == DRACUA_LINUX_SESSION_X11 || session_kind == DRACUA_LINUX_SESSION_XVFB) {
        *out_route = DRACUA_LINUX_ROUTE_X11_XTEST;
        return DRACUA_LINUX_OK;
    }

    if (session_kind == DRACUA_LINUX_SESSION_HEADLESS_WAYLAND) {
        if (portal != NULL && portal->eis_connected != 0) {
            *out_route = DRACUA_LINUX_ROUTE_PORTAL_EIS;
            return DRACUA_LINUX_OK;
        }
        return DRACUA_LINUX_ERR_COMPOSITOR_UNSUPPORTED;
    }

    return DRACUA_LINUX_ERR_COMPOSITOR_UNSUPPORTED;
}

/* ---------------------------------------------------------------- argument & buffer helpers */

DRACUA_LINUX_INTERNAL int32_t dracua_linux_parse_drag_target(const uint8_t *text_utf8,
                                                             size_t text_len, double *out_x,
                                                             double *out_y) {
    if (text_utf8 == NULL || out_x == NULL || out_y == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_x = 0.0;
    *out_y = 0.0;
    if (text_len < 3u || text_len > 63u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    char buf[64];
    size_t commas = 0u;
    for (size_t i = 0; i < text_len; i++) {
        uint8_t c = text_utf8[i];
        if (c == '\0' || c < 0x20u || c >= 0x7Fu) {
            return DRACUA_LINUX_ERR_INVALID_ARG;
        }
        if (c == ',') {
            commas++;
        }
        buf[i] = (char)c;
    }
    buf[text_len] = '\0';
    if (commas != 1u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    char *comma = strchr(buf, ',');
    if (comma == NULL || comma == buf || comma[1] == '\0') {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *comma = '\0';
    char *end1 = NULL;
    char *end2 = NULL;
    double x = strtod(buf, &end1);
    double y = strtod(comma + 1, &end2);
    if (end1 != comma || end2 != buf + text_len || !isfinite(x) || !isfinite(y)) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_x = x;
    *out_y = y;
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_parse_scroll_secondary(const uint8_t *text_utf8,
                                                                  size_t text_len,
                                                                  uint32_t primary_button,
                                                                  uint32_t *out_button,
                                                                  uint32_t *out_notches) {
    if (text_utf8 == NULL || out_button == NULL || out_notches == NULL || primary_button > 3u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_button = 0u;
    *out_notches = 0u;
    /* Format: "<dir>,<notches>" where dir in 0..3 (orthogonal axis) and notches in 1..100. */
    if (text_len < 3u || text_len > 5u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (text_utf8[0] < '0' || text_utf8[0] > '3' || text_utf8[1] != ',') {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    uint32_t sec_btn = (uint32_t)(text_utf8[0] - '0');
    if ((sec_btn >> 1) == (primary_button >> 1)) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    uint32_t notches = 0u;
    for (size_t i = 2u; i < text_len; i++) {
        if (text_utf8[i] < '0' || text_utf8[i] > '9') {
            return DRACUA_LINUX_ERR_INVALID_ARG;
        }
        notches = notches * 10u + (uint32_t)(text_utf8[i] - '0');
        if (notches > 100u) {
            return DRACUA_LINUX_ERR_INVALID_ARG;
        }
    }
    if (notches == 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_button = sec_btn;
    *out_notches = notches;
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_validate_event(const dracua_linux_event_t *event,
                                                          const uint8_t *text_utf8,
                                                          size_t text_len) {
    if (event == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (event->pid <= 0 || event->window_id == 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if ((event->modifiers & ~DRACUA_LINUX_MODIFIER_MASK) != 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (event->flags != 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (text_len > 0u && text_utf8 == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }

    switch (event->kind) {
        case DRACUA_LINUX_EVENT_MOUSE_CLICK:
            if (!isfinite(event->local_x) || !isfinite(event->local_y)) {
                return DRACUA_LINUX_ERR_INVALID_ARG;
            }
            if (event->button > 2u || event->click_count > 3u || text_len > 0u) {
                return DRACUA_LINUX_ERR_INVALID_ARG;
            }
            return DRACUA_LINUX_OK;

        case DRACUA_LINUX_EVENT_TEXT_UNICODE:
            if (text_len == 0u || event->modifiers != 0u) {
                return DRACUA_LINUX_ERR_INVALID_ARG;
            }
            return DRACUA_LINUX_OK;

        case DRACUA_LINUX_EVENT_KEY_CODE:
            if (text_len > 0u || event->click_count > 100u) {
                return DRACUA_LINUX_ERR_INVALID_ARG;
            }
            return DRACUA_LINUX_OK;

        case DRACUA_LINUX_EVENT_KEY_NAME:
            if (text_len != 1u || event->click_count > 100u) {
                return DRACUA_LINUX_ERR_INVALID_ARG;
            }
            return DRACUA_LINUX_OK;

        case DRACUA_LINUX_EVENT_MOUSE_MOVE:
            if (!isfinite(event->local_x) || !isfinite(event->local_y) || text_len > 0u) {
                return DRACUA_LINUX_ERR_INVALID_ARG;
            }
            return DRACUA_LINUX_OK;

        case DRACUA_LINUX_EVENT_MOUSE_SCROLL: {
            if (!isfinite(event->local_x) || !isfinite(event->local_y)) {
                return DRACUA_LINUX_ERR_INVALID_ARG;
            }
            if (event->button > 3u || event->click_count == 0u || event->click_count > 100u) {
                return DRACUA_LINUX_ERR_INVALID_ARG;
            }
            if (text_len > 0u) {
                uint32_t sec_btn = 0u;
                uint32_t sec_notches = 0u;
                return dracua_linux_parse_scroll_secondary(text_utf8, text_len, event->button,
                                                           &sec_btn, &sec_notches);
            }
            return DRACUA_LINUX_OK;
        }

        case DRACUA_LINUX_EVENT_MOUSE_DRAG: {
            if (!isfinite(event->local_x) || !isfinite(event->local_y)) {
                return DRACUA_LINUX_ERR_INVALID_ARG;
            }
            if (event->button > 2u) {
                return DRACUA_LINUX_ERR_INVALID_ARG;
            }
            double ex = 0.0;
            double ey = 0.0;
            return dracua_linux_parse_drag_target(text_utf8, text_len, &ex, &ey);
        }

        default:
            return DRACUA_LINUX_ERR_INVALID_ARG;
    }
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_validate_frame(const dracua_linux_frame_t *frame) {
    if (frame == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (frame->pid <= 0 || frame->window_id == 0u || frame->flags != 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (!isfinite(frame->x) || !isfinite(frame->y) || !isfinite(frame->width) ||
        !isfinite(frame->height)) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (frame->x < (double)INT_MIN || frame->x > (double)INT_MAX ||
        frame->y < (double)INT_MIN || frame->y > (double)INT_MAX) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (frame->width < 1.0 || frame->width > (double)INT_MAX ||
        frame->height < 1.0 || frame->height > (double)INT_MAX) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_check_human_monitor(int32_t monitor_active) {
    return (monitor_active != 0) ? DRACUA_LINUX_OK : DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE;
}

static int32_t dracua_x11_is_valid_display_syntax(const char *display) {
    if (!dracua_non_empty(display)) {
        return 0;
    }
    const char *colon = strrchr(display, ':');
    if (colon == NULL || colon[1] == '\0') {
        return 0;
    }
    const char *p = colon + 1;
    if (*p < '0' || *p > '9') {
        return 0;
    }
    uint32_t num = 0u;
    while (*p >= '0' && *p <= '9') {
        if (num > 65535u) {
            return 0;
        }
        num = num * 10u + (uint32_t)(*p - '0');
        p++;
    }
    if (*p == '.') {
        p++;
        if (*p < '0' || *p > '9') {
            return 0;
        }
        while (*p >= '0' && *p <= '9') {
            p++;
        }
    }
    return (*p == '\0' && num <= 65535u) ? 1 : 0;
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_validate_display_context(
    const uint8_t *display_utf8, size_t display_len, const uint8_t *xauthority_utf8,
    size_t xauthority_len, int32_t is_xvfb) {
    if (display_len == 0u) {
        if (xauthority_len != 0u || is_xvfb != 0) {
            return DRACUA_LINUX_ERR_INVALID_ARG;
        }
        return DRACUA_LINUX_OK;
    }
    if (display_utf8 == NULL || display_len >= 64u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    char disp[64];
    for (size_t i = 0u; i < display_len; i++) {
        uint8_t c = display_utf8[i];
        if (c < 0x21u || c >= 0x7Fu) {
            return DRACUA_LINUX_ERR_INVALID_ARG;
        }
        disp[i] = (char)c;
    }
    disp[display_len] = '\0';
    if (!dracua_x11_is_valid_display_syntax(disp)) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (is_xvfb != 0 && !dracua_x11_is_isolated_display(disp)) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (xauthority_len > 0u) {
        if (xauthority_utf8 == NULL || xauthority_len >= 512u || xauthority_utf8[0] != '/') {
            return DRACUA_LINUX_ERR_INVALID_ARG;
        }
        char xauth[512];
        for (size_t i = 0u; i < xauthority_len; i++) {
            uint8_t c = xauthority_utf8[i];
            if (c < 0x20u || c == 0x7Fu) {
                return DRACUA_LINUX_ERR_INVALID_ARG;
            }
            xauth[i] = (char)c;
        }
        xauth[xauthority_len] = '\0';
        if (strcmp(xauth, "..") == 0 || strncmp(xauth, "../", 3u) == 0 ||
            strstr(xauth, "/../") != NULL ||
            (xauthority_len >= 3u && strcmp(xauth + xauthority_len - 3u, "/..") == 0)) {
            return DRACUA_LINUX_ERR_INVALID_ARG;
        }
    }
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_validate_ax_req(const dracua_linux_ax_req_t *req) {
    if (req == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (req->pid <= 0 || req->node_budget == 0u || req->time_budget_ms == 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_copy_out(const uint8_t *src, size_t src_len,
                                                    uint8_t *dst, size_t dst_cap,
                                                    uint64_t *out_len) {
    if (out_len == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (src_len > 0u && src == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_len = (uint64_t)src_len;
    if (dst == NULL) {
        if (dst_cap == 0u) {
            return (src_len == 0u) ? DRACUA_LINUX_OK : DRACUA_LINUX_ERR_BUFFER_TOO_SMALL;
        }
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (dst_cap < src_len) {
        return DRACUA_LINUX_ERR_BUFFER_TOO_SMALL;
    }
    if (src_len > 0u) {
        memcpy(dst, src, src_len);
    }
    return DRACUA_LINUX_OK;
}

/* ---------------------------------------------------------------- monotonic 53-bit element IDs */

DRACUA_LINUX_INTERNAL void dracua_linux_id_table_init(dracua_linux_id_table_t *tbl) {
    if (tbl == NULL) {
        return;
    }
    memset(tbl, 0, sizeof(*tbl));
    tbl->next_id = 1u;
}

DRACUA_LINUX_INTERNAL uint64_t dracua_linux_id_table_intern(dracua_linux_id_table_t *tbl,
                                                            const char *bus_name,
                                                            const char *object_path,
                                                            uint32_t generation,
                                                            uint32_t role_id,
                                                            uint64_t parent_id) {
    if (tbl == NULL || !dracua_non_empty(bus_name) || !dracua_non_empty(object_path)) {
        return 0u;
    }
    uint64_t h = 14695981039346656037ULL;
    h = dracua_fnv1a64(h, (const uint8_t *)bus_name, strlen(bus_name));
    uint8_t sep = 0x1Fu;
    h = dracua_fnv1a64(h, &sep, 1u);
    h = dracua_fnv1a64(h, (const uint8_t *)object_path, strlen(object_path));
    h = dracua_fnv1a64(h, (const uint8_t *)&generation, sizeof(generation));

    for (uint32_t i = 0; i < tbl->count; i++) {
        dracua_linux_id_entry_t *e = &tbl->entries[i];
        if (e->active && e->key_hash == h && e->generation == generation) {
            e->role_id = role_id;
            e->parent_id = parent_id;
            e->last_used = ++tbl->use_clock;
            return e->element_id;
        }
    }

    if (tbl->count >= DRACUA_LINUX_ID_TABLE_CAP) {
        /* Evict an inactive slot if available; never reuse an old element_id. */
        uint32_t slot = DRACUA_LINUX_ID_TABLE_CAP;
        for (uint32_t i = 0; i < tbl->count; i++) {
            if (!tbl->entries[i].active) {
                slot = i;
                break;
            }
        }
        if (slot == DRACUA_LINUX_ID_TABLE_CAP) {
            return 0u;
        }
        uint64_t id = tbl->next_id++;
        if (id == 0u || id > DRACUA_LINUX_JSON_SAFE_MASK) {
            return 0u;
        }
        dracua_linux_id_entry_t *e = &tbl->entries[slot];
        e->key_hash = h;
        e->element_id = id;
        e->parent_id = parent_id;
        e->last_used = ++tbl->use_clock;
        e->role_id = role_id;
        e->generation = generation;
        e->active = 1;
        return id;
    }

    uint64_t id = tbl->next_id++;
    if (id == 0u || id > DRACUA_LINUX_JSON_SAFE_MASK) {
        return 0u;
    }
    dracua_linux_id_entry_t *e = &tbl->entries[tbl->count++];
    e->key_hash = h;
    e->element_id = id;
    e->parent_id = parent_id;
    e->last_used = ++tbl->use_clock;
    e->role_id = role_id;
    e->generation = generation;
    e->active = 1;
    return id;
}

DRACUA_LINUX_INTERNAL uint64_t dracua_linux_id_table_intern_lru(dracua_linux_id_table_t *tbl,
                                                                const char *bus_name,
                                                                const char *object_path,
                                                                uint32_t generation,
                                                                uint32_t role_id,
                                                                uint64_t parent_id,
                                                                uint64_t *out_evicted_id) {
    if (out_evicted_id != NULL) {
        *out_evicted_id = 0u;
    }
    if (tbl == NULL || !dracua_non_empty(bus_name) || !dracua_non_empty(object_path)) {
        return 0u;
    }
    uint64_t h = 14695981039346656037ULL;
    h = dracua_fnv1a64(h, (const uint8_t *)bus_name, strlen(bus_name));
    uint8_t sep = 0x1Fu;
    h = dracua_fnv1a64(h, &sep, 1u);
    h = dracua_fnv1a64(h, (const uint8_t *)object_path, strlen(object_path));
    h = dracua_fnv1a64(h, (const uint8_t *)&generation, sizeof(generation));

    for (uint32_t i = 0; i < tbl->count; i++) {
        dracua_linux_id_entry_t *e = &tbl->entries[i];
        if (e->active && e->key_hash == h && e->generation == generation) {
            e->role_id = role_id;
            e->parent_id = parent_id;
            e->last_used = ++tbl->use_clock;
            return e->element_id;
        }
    }

    if (tbl->next_id == 0u || tbl->next_id > DRACUA_LINUX_JSON_SAFE_MASK) {
        return 0u;
    }

    uint32_t slot = DRACUA_LINUX_ID_TABLE_CAP;
    if (tbl->count < DRACUA_LINUX_ID_TABLE_CAP) {
        slot = tbl->count++;
    } else {
        for (uint32_t i = 0; i < tbl->count; i++) {
            if (!tbl->entries[i].active) {
                slot = i;
                break;
            }
        }
        if (slot == DRACUA_LINUX_ID_TABLE_CAP) {
            uint64_t oldest = UINT64_MAX;
            slot = 0u;
            for (uint32_t i = 0; i < tbl->count; i++) {
                if (tbl->entries[i].last_used < oldest) {
                    oldest = tbl->entries[i].last_used;
                    slot = i;
                }
            }
            if (out_evicted_id != NULL) {
                *out_evicted_id = tbl->entries[slot].element_id;
            }
        }
    }

    uint64_t id = tbl->next_id++;
    dracua_linux_id_entry_t *e = &tbl->entries[slot];
    e->key_hash = h;
    e->element_id = id;
    e->parent_id = parent_id;
    e->last_used = ++tbl->use_clock;
    e->role_id = role_id;
    e->generation = generation;
    e->active = 1;
    return id;
}

DRACUA_LINUX_INTERNAL int32_t dracua_linux_id_table_revalidate(const dracua_linux_id_table_t *tbl,
                                                               uint64_t element_id,
                                                               uint32_t expected_role_id,
                                                               uint64_t expected_parent_id) {
    if (tbl == NULL || element_id == 0u || element_id > DRACUA_LINUX_JSON_SAFE_MASK) {
        return DRACUA_LINUX_ERR_ELEMENT_STALE;
    }
    for (uint32_t i = 0; i < tbl->count; i++) {
        const dracua_linux_id_entry_t *e = &tbl->entries[i];
        if (e->active && e->element_id == element_id) {
            if (e->role_id == expected_role_id && e->parent_id == expected_parent_id) {
                return DRACUA_LINUX_OK;
            }
            return DRACUA_LINUX_ERR_ELEMENT_STALE;
        }
    }
    return DRACUA_LINUX_ERR_ELEMENT_STALE;
}

DRACUA_LINUX_INTERNAL void dracua_linux_id_table_retire(dracua_linux_id_table_t *tbl,
                                                        uint64_t element_id) {
    if (tbl == NULL || element_id == 0u) {
        return;
    }
    for (uint32_t i = 0; i < tbl->count; i++) {
        if (tbl->entries[i].element_id == element_id) {
            tbl->entries[i].active = 0;
            return;
        }
    }
}

/* ---------------------------------------------------------------- ABI entrypoints */

DRACUA_LINUX_EXPORT int32_t dracua_linux_abi_version(void) {
    return DRACUA_LINUX_ABI_VERSION;
}

#if !defined(__linux__) && !defined(DRACUA_LINUX_TEST_POSIX_MOCK)
/*
 * Non-Linux host entrypoints (e.g., macOS arm64 builds and Tier 1 tests).
 * Validate caller arguments strictly and fail closed with DRACUA_LINUX_ERR_UNSUPPORTED (-14).
 */

DRACUA_LINUX_EXPORT int32_t dracua_linux_doctor_probe(dracua_linux_doctor_t *out,
                                                      uint8_t *facts_buf, size_t facts_cap,
                                                      uint64_t *facts_len) {
    if (out == NULL || facts_len == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (facts_buf == NULL && facts_cap > 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    *facts_len = 0u;
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_list_displays(dracua_linux_display_t *out, size_t cap,
                                                       uint64_t *out_count) {
    if (out_count == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (out == NULL && cap > 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_count = 0u;
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_list_windows_json(uint32_t include_offscreen,
                                                           uint8_t *json_buf, size_t json_cap,
                                                           uint64_t *bytes_written) {
    (void)include_offscreen;
    if (bytes_written == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (json_buf == NULL && json_cap > 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *bytes_written = 0u;
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_frontmost_pid(int32_t *out_pid) {
    if (out_pid == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_pid = 0;
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_ax_snapshot_json(const dracua_linux_ax_req_t *req,
                                                          dracua_linux_ax_stats_t *stats,
                                                          uint8_t *json_buf, size_t json_cap) {
    if (stats == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    memset(stats, 0, sizeof(*stats));
    int32_t rc = dracua_linux_validate_ax_req(req);
    if (rc != DRACUA_LINUX_OK) {
        return rc;
    }
    if (json_buf == NULL && json_cap > 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_ax_perform(int32_t pid, uint64_t window_id,
                                                    const uint8_t *action_utf8, size_t action_len,
                                                    const uint8_t *value_utf8, size_t value_len,
                                                    uint64_t element_id, int32_t *out_ax_error) {
    if (out_ax_error == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_ax_error = 0;
    if (pid <= 0 || window_id == 0u || element_id == 0u ||
        element_id > DRACUA_LINUX_JSON_SAFE_MASK || action_utf8 == NULL || action_len == 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (value_len > 0u && value_utf8 == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_bg_event(const dracua_linux_event_t *event,
                                                  const uint8_t *text_utf8, size_t text_len) {
    int32_t rc = dracua_linux_validate_event(event, text_utf8, text_len);
    if (rc != DRACUA_LINUX_OK) {
        return rc;
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_foreground_event(const dracua_linux_event_t *event,
                                                          const uint8_t *text_utf8,
                                                          size_t text_len) {
    int32_t rc = dracua_linux_validate_event(event, text_utf8, text_len);
    if (rc != DRACUA_LINUX_OK) {
        return rc;
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_set_window_frame(const dracua_linux_frame_t *frame) {
    int32_t rc = dracua_linux_validate_frame(frame);
    if (rc != DRACUA_LINUX_OK) {
        return rc;
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_human_events(uint64_t window_id, uint64_t *out_count) {
    (void)window_id;
    if (out_count == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_count = 0u;
    return DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_capture_window_jpeg(uint64_t window_id, uint32_t max_edge,
                                                             uint32_t quality, uint32_t timeout_ms,
                                                             dracua_linux_capture_t *meta,
                                                             uint8_t *jpeg_buf, size_t jpeg_cap) {
    (void)max_edge;
    if (meta == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    memset(meta, 0, sizeof(*meta));
    if (window_id == 0u || quality > 100u || timeout_ms == 0u || timeout_ms > 60000u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (jpeg_buf == NULL && jpeg_cap > 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_portal_query(dracua_linux_portal_state_t *out) {
    if (out == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->session_kind = DRACUA_LINUX_SESSION_UNKNOWN;
    out->portal_grant_state = DRACUA_LINUX_PORTAL_NOT_APPLICABLE;
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_portal_close(uint64_t session_handle) {
    if (session_handle == 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_portal_open(uint32_t want_flags, uint32_t persist_mode,
                                                     uint32_t timeout_ms,
                                                     uint64_t *out_session_handle,
                                                     dracua_linux_portal_state_t *out_state) {
    if (out_session_handle == NULL || out_state == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_session_handle = 0u;
    memset(out_state, 0, sizeof(*out_state));
    out_state->session_kind = DRACUA_LINUX_SESSION_UNKNOWN;
    out_state->portal_grant_state = DRACUA_LINUX_PORTAL_NOT_APPLICABLE;
    uint32_t allowed = DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP | DRACUA_LINUX_PORTAL_WANT_SCREENCAST;
    if (want_flags == 0u || (want_flags & ~allowed) != 0u || persist_mode > 2u ||
        timeout_ms == 0u || timeout_ms > 120000u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_set_display_context(const uint8_t *display_utf8,
                                                             size_t display_len,
                                                             const uint8_t *xauthority_utf8,
                                                             size_t xauthority_len,
                                                             int32_t is_xvfb) {
    int32_t vrc = dracua_linux_validate_display_context(display_utf8, display_len, xauthority_utf8,
                                                        xauthority_len, is_xvfb);
    if (vrc != DRACUA_LINUX_OK) {
        return vrc;
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}
#endif /* !__linux__ && !DRACUA_LINUX_TEST_POSIX_MOCK */
