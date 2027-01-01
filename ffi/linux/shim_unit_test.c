/*
 * Tier 1 C11 unit tests for ffi/linux/dracua_linux_core.c.
 *
 * Built and executed under AddressSanitizer and UndefinedBehaviorSanitizer by
 * scripts/gate/ffi-linux.sh (G2-FFI-LINUX). Tests only pure C11 logic and non-Linux
 * fail-closed stubs; touches no desktop, D-Bus service, or display server.
 */
#include "dracua_linux_core.c"
#define DRACUA_LINUX_TEST_JPEG 1
#include "dracua_linux_capture.c"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(condition)                                                                   \
    do {                                                                                   \
        g_checks++;                                                                        \
        if (!(condition)) {                                                                \
            g_failures++;                                                                  \
            printf("FAIL %s:%d %s: %s\n", __FILE__, __LINE__, __func__, #condition);       \
        }                                                                                  \
    } while (0)

static void test_abi_layout_and_status_bands(void) {
    CHECK(dracua_linux_abi_version() == DRACUA_LINUX_ABI_VERSION);
    CHECK(sizeof(dracua_linux_doctor_t) == 32u);
    CHECK(sizeof(dracua_linux_display_t) == 64u);
    CHECK(sizeof(dracua_linux_ax_req_t) == 24u);
    CHECK(sizeof(dracua_linux_ax_stats_t) == 24u);
    CHECK(sizeof(dracua_linux_event_t) == 48u);
    CHECK(sizeof(dracua_linux_frame_t) == 48u);
    CHECK(sizeof(dracua_linux_capture_t) == 40u);
    CHECK(sizeof(dracua_linux_portal_state_t) == 32u);

    /* Non-colliding negative status bands. */
    CHECK(DRACUA_LINUX_OK == 0);
    CHECK(DRACUA_LINUX_ERR_USER_INTERFERENCE == -16);
    CHECK(DRACUA_LINUX_ERR_SCREEN_LOCKED == -17);
    CHECK(DRACUA_LINUX_ERR_SUBSTRATE_UNAVAILABLE == -18);
    CHECK(DRACUA_LINUX_ERR_SUBSTRATE_LIMIT_EXCEEDED == -19);
    CHECK(DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED == -40);
    CHECK(DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE == -41);
    CHECK(DRACUA_LINUX_ERR_COMPOSITOR_UNSUPPORTED == -42);
    CHECK(DRACUA_LINUX_ERR_PIPEWIRE_UNAVAILABLE == -43);
    CHECK(DRACUA_LINUX_ERR_X11_UNAVAILABLE == -44);
    CHECK(DRACUA_LINUX_ERR_DLOPEN_MISSING == -45);
    CHECK(DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE == -46);
    CHECK(DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE != DRACUA_LINUX_ERR_USER_INTERFERENCE);
    CHECK(DRACUA_LINUX_ERR_INTERNAL == -99);
}

static void test_session_classifier_and_capabilities(void) {
    CHECK(dracua_linux_classify_session("wayland-0", ":0", "wayland", 0) ==
          DRACUA_LINUX_SESSION_WAYLAND);
    CHECK(dracua_linux_classify_session(NULL, ":0", "x11", 0) == DRACUA_LINUX_SESSION_X11);
    CHECK(dracua_linux_classify_session("wayland-0", ":0", "x11", 0) == DRACUA_LINUX_SESSION_X11);
    CHECK(dracua_linux_classify_session(NULL, ":99", "x11", 1) == DRACUA_LINUX_SESSION_XVFB);
    CHECK(dracua_linux_classify_session("wayland-0", ":99", "wayland", 1) ==
          DRACUA_LINUX_SESSION_XVFB);
    /* Host display :0 / :0.0 must never be misclassified as an isolated Xvfb display. */
    CHECK(dracua_linux_classify_session(NULL, ":0", "x11", 1) == DRACUA_LINUX_SESSION_X11);
    CHECK(dracua_linux_classify_session(NULL, ":0.0", "x11", 1) == DRACUA_LINUX_SESSION_X11);
    CHECK(dracua_linux_classify_session("wayland-0", ":0", "wayland", 1) ==
          DRACUA_LINUX_SESSION_WAYLAND);
    CHECK(dracua_linux_classify_session("dracua-headless-1", NULL, "wayland", 0) ==
          DRACUA_LINUX_SESSION_HEADLESS_WAYLAND);
    CHECK(dracua_linux_classify_session("wayland-7", NULL, "headless_wayland", 0) ==
          DRACUA_LINUX_SESSION_HEADLESS_WAYLAND);
    CHECK(dracua_linux_classify_session(NULL, NULL, "wayland", 0) == DRACUA_LINUX_SESSION_UNKNOWN);
    CHECK(dracua_linux_classify_session("", "", "", 1) == DRACUA_LINUX_SESSION_UNKNOWN);

    dracua_linux_session_caps_t wl = dracua_linux_session_capabilities(DRACUA_LINUX_SESSION_WAYLAND);
    CHECK(wl.portal_grant_required == 1);
    CHECK(wl.atspi_supported == 1);
    CHECK(wl.x11_windowing_supported == 0);
    CHECK(wl.isolated_headless == 0);
    CHECK(wl.global_coords_available == 0);

    dracua_linux_session_caps_t x11 = dracua_linux_session_capabilities(DRACUA_LINUX_SESSION_X11);
    CHECK(x11.portal_grant_required == 0);
    CHECK(x11.atspi_supported == 1);
    CHECK(x11.x11_windowing_supported == 1);
    CHECK(x11.isolated_headless == 0);
    CHECK(x11.global_coords_available == 1);

    dracua_linux_session_caps_t xvfb = dracua_linux_session_capabilities(DRACUA_LINUX_SESSION_XVFB);
    CHECK(xvfb.portal_grant_required == 0);
    CHECK(xvfb.atspi_supported == 1);
    CHECK(xvfb.x11_windowing_supported == 1);
    CHECK(xvfb.isolated_headless == 1);
    CHECK(xvfb.global_coords_available == 1);

    dracua_linux_session_caps_t unk = dracua_linux_session_capabilities(DRACUA_LINUX_SESSION_UNKNOWN);
    CHECK(unk.atspi_supported == 0);
    CHECK(unk.x11_windowing_supported == 0);
}

static void test_atspi_redaction_and_gtk3_budgets(void) {
    /* Unconditional redaction on ROLE_PASSWORD_TEXT (AT-SPI2 literal 40u), secret/protected flags,
       sensitive names, and any descendant inside a sensitive subtree. Literal 26u is ATSPI_ROLE_ICON
       and must not be treated as a password role. */
    CHECK(DRACUA_LINUX_ATSPI_ROLE_PASSWORD_TEXT == 40u);
    CHECK(dracua_linux_should_redact_node(40u, 0u, "PIN", 0) == 1);
    CHECK(dracua_linux_should_redact_node(26u, 0u, "Home", 0) == 0);
    CHECK(dracua_linux_should_redact_node(DRACUA_LINUX_ATSPI_ROLE_PASSWORD_TEXT, 0u, "Entry", 0) == 1);
    CHECK(dracua_linux_should_redact_node(0u, DRACUA_LINUX_NODE_FLAG_SECRET, "Box", 0) == 1);
    CHECK(dracua_linux_should_redact_node(0u, DRACUA_LINUX_NODE_FLAG_PROTECTED, "Box", 0) == 1);
    CHECK(dracua_linux_should_redact_node(0u, 0u, "Master Passphrase", 0) == 1);
    CHECK(dracua_linux_should_redact_node(0u, 0u, "API Key Input", 0) == 1);
    CHECK(dracua_linux_should_redact_node(0u, 0u, "Plain Child Text", 1) == 1);
    CHECK(dracua_linux_should_redact_node(0u, DRACUA_LINUX_NODE_FLAG_ENABLED, "Save", 0) == 0);
    CHECK(dracua_linux_should_redact_node(0u, DRACUA_LINUX_NODE_FLAG_FOCUSED, NULL, 0) == 0);

    /* GTK3 chunk clamping (4..8). */
    CHECK(dracua_linux_gtk3_chunk_count(0u, 6u) == 0u);
    CHECK(dracua_linux_gtk3_chunk_count(2u, 6u) == 2u);
    CHECK(dracua_linux_gtk3_chunk_count(20u, 1u) == 4u);
    CHECK(dracua_linux_gtk3_chunk_count(20u, 6u) == 6u);
    CHECK(dracua_linux_gtk3_chunk_count(20u, 99u) == 8u);

    /* Finite node, depth, and time budget enforcement. */
    dracua_linux_ax_req_t req = {.pid = 42, .node_budget = 2u, .depth_budget = 1u, .time_budget_ms = 50u, .window_id = 10u};
    dracua_linux_budget_t b;
    dracua_linux_budget_init(&b, &req, 6u);
    CHECK(b.chunk_size == 6u);
    CHECK(dracua_linux_budget_try_visit(&b, 0u, 5u) == 1);
    CHECK(dracua_linux_budget_try_visit(&b, 2u, 10u) == 0); /* depth exceeded */
    CHECK(b.truncated == 1u && b.truncation_reason == DRACUA_LINUX_TRUNCATED_DEPTH);
    CHECK(dracua_linux_budget_try_visit(&b, 1u, 12u) == 1);
    CHECK(dracua_linux_budget_try_visit(&b, 1u, 15u) == 0); /* node budget exceeded */
    CHECK(b.truncation_reason == DRACUA_LINUX_TRUNCATED_NODES);
    CHECK(dracua_linux_budget_try_visit(&b, 1u, 50u) == 0); /* time budget exceeded */
    CHECK(b.truncation_reason == DRACUA_LINUX_TRUNCATED_TIME);
    CHECK(b.nodes_visited == 2u && b.nodes_pending == 3u);
}

static void test_monotonic_element_ids(void) {
    dracua_linux_id_table_t *tbl = (dracua_linux_id_table_t *)calloc(1u, sizeof(*tbl));
    CHECK(tbl != NULL);
    dracua_linux_id_table_init(tbl);

    uint64_t root_id = dracua_linux_id_table_intern(tbl, ":1.42", "/org/a11y/atspi/accessible/0", 1u, 10u, 0u);
    uint64_t btn_id = dracua_linux_id_table_intern(tbl, ":1.42", "/org/a11y/atspi/accessible/1", 1u, 42u, root_id);
    CHECK(root_id == 1u && btn_id == 2u);
    CHECK(dracua_linux_id_table_intern(tbl, ":1.42", "/org/a11y/atspi/accessible/1", 1u, 42u, root_id) == btn_id);
    CHECK(dracua_linux_id_table_revalidate(tbl, btn_id, 42u, root_id) == DRACUA_LINUX_OK);
    CHECK(dracua_linux_id_table_revalidate(tbl, btn_id, 99u, root_id) == DRACUA_LINUX_ERR_ELEMENT_STALE);

    /* Retiring an ID makes it stale forever; a new generation mints a fresh ID. */
    dracua_linux_id_table_retire(tbl, btn_id);
    CHECK(dracua_linux_id_table_revalidate(tbl, btn_id, 42u, root_id) == DRACUA_LINUX_ERR_ELEMENT_STALE);
    uint64_t btn_v2 = dracua_linux_id_table_intern(tbl, ":1.42", "/org/a11y/atspi/accessible/1", 2u, 42u, root_id);
    CHECK(btn_v2 != btn_id && btn_v2 == 3u);

    /* Verify capacity expanded past 512 up to 4096 entries. */
    CHECK(DRACUA_LINUX_ID_TABLE_CAP == 4096u);
    for (uint32_t i = 0u; i < 600u; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/org/a11y/atspi/accessible/bulk/%u", i);
        uint64_t eid = dracua_linux_id_table_intern(tbl, ":1.42", path, 1u, 43u, root_id);
        CHECK(eid != 0u);
    }

    /* Verify LRU interning evicts oldest active entries past 4,096 without reusing old IDs. */
    dracua_linux_id_table_init(tbl);
    uint64_t first_id = 0u;
    uint64_t prev_id = 0u;
    for (uint32_t i = 0u; i < DRACUA_LINUX_ID_TABLE_CAP; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/org/lru/%u", i);
        uint64_t evicted = 99u;
        uint64_t eid = dracua_linux_id_table_intern_lru(tbl, ":1.42", path, 1u, 43u, 0u, &evicted);
        CHECK(eid > prev_id && evicted == 0u);
        if (i == 0u) first_id = eid;
        prev_id = eid;
    }
    /* Touch entry 0 so entry 1 becomes the oldest unseen entry. */
    uint64_t evicted = 99u;
    CHECK(dracua_linux_id_table_intern_lru(tbl, ":1.42", "/org/lru/0", 1u, 43u, 0u, &evicted) == first_id);
    CHECK(evicted == 0u);
    uint64_t next_id = dracua_linux_id_table_intern_lru(tbl, ":1.42", "/org/lru/overflow", 1u, 43u, 0u, &evicted);
    CHECK(next_id > prev_id && next_id <= DRACUA_LINUX_JSON_SAFE_MASK);
    CHECK(evicted == first_id + 1u);
    CHECK(dracua_linux_id_table_revalidate(tbl, first_id, 43u, 0u) == DRACUA_LINUX_OK);
    CHECK(dracua_linux_id_table_revalidate(tbl, evicted, 43u, 0u) == DRACUA_LINUX_ERR_ELEMENT_STALE);
    CHECK(dracua_linux_id_table_revalidate(tbl, next_id, 43u, 0u) == DRACUA_LINUX_OK);
    free(tbl);
}

static void test_portal_state_machine_and_restore_tokens(void) {
    dracua_linux_portal_lifecycle_t lc;
    dracua_linux_portal_lifecycle_init(&lc, DRACUA_LINUX_SESSION_WAYLAND);
    CHECK(lc.state.portal_grant_state == DRACUA_LINUX_PORTAL_REQUIRED);
    CHECK(dracua_linux_portal_check_grant(&lc.state, 1, 0) == DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED);
    CHECK(dracua_linux_portal_check_grant(&lc.state, 0, 1) == DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED);

    /* Validate opaque restore token metadata without leaking raw bytes. */
    const uint8_t sample_rt[] = "opaque-rt-sample";
    dracua_linux_restore_meta_t rmeta;
    CHECK(dracua_linux_validate_restore_token_meta(sample_rt, sizeof(sample_rt) - 1u, 2u, &rmeta) == DRACUA_LINUX_OK);
    CHECK(rmeta.valid == 1 && rmeta.has_token == 1 && rmeta.persist_mode == 2u);
    CHECK(strcmp(rmeta.redacted_label, "[redacted-portal-token]") == 0);
    CHECK(strstr(rmeta.redacted_label, "opaque-rt") == NULL);

    /* Control characters and invalid persist_mode must fail closed. */
    const uint8_t bad_rt[] = "bad\nrt";
    CHECK(dracua_linux_validate_restore_token_meta(bad_rt, sizeof(bad_rt) - 1u, 2u, &rmeta) == DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_validate_restore_token_meta(sample_rt, sizeof(sample_rt) - 1u, 9u, &rmeta) == DRACUA_LINUX_ERR_INVALID_ARG);

    /* Activate granted portal session, verify access, then close cleanly. */
    CHECK(dracua_linux_validate_restore_token_meta(sample_rt, sizeof(sample_rt) - 1u, 2u, &rmeta) == DRACUA_LINUX_OK);
    uint64_t handle = 0u;
    CHECK(dracua_linux_portal_lifecycle_activate(&lc, 1, 1, 1, &rmeta, &handle) == DRACUA_LINUX_OK);
    CHECK(handle != 0u);
    CHECK(lc.state.portal_grant_state == DRACUA_LINUX_PORTAL_GRANTED);
    CHECK(lc.state.has_restore_token == 1 && lc.state.persist_mode == 2u);
    CHECK(dracua_linux_portal_check_grant(&lc.state, 1, 1) == DRACUA_LINUX_OK);

    /* Closing revokes live access and rejects double-close. */
    CHECK(dracua_linux_portal_lifecycle_close(&lc, handle) == DRACUA_LINUX_OK);
    CHECK(lc.state.portal_grant_state == DRACUA_LINUX_PORTAL_REQUIRED);
    CHECK(lc.state.remote_desktop_active == 0 && lc.state.eis_connected == 0 && lc.state.screencast_active == 0);
    CHECK(dracua_linux_portal_check_grant(&lc.state, 1, 0) == DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED);
    CHECK(dracua_linux_portal_lifecycle_close(&lc, handle) == DRACUA_LINUX_ERR_INVALID_ARG);
}

static void test_input_route_selector(void) {
    int32_t route = DRACUA_LINUX_ROUTE_NONE;
    dracua_linux_portal_state_t wl_ungranted;
    memset(&wl_ungranted, 0, sizeof(wl_ungranted));
    wl_ungranted.session_kind = DRACUA_LINUX_SESSION_WAYLAND;
    wl_ungranted.portal_grant_state = DRACUA_LINUX_PORTAL_REQUIRED;

    dracua_linux_portal_state_t wl_granted = wl_ungranted;
    wl_granted.portal_grant_state = DRACUA_LINUX_PORTAL_GRANTED;
    wl_granted.remote_desktop_active = 1;
    wl_granted.eis_connected = 1;

    /* Rung 1 AT-SPI2 always wins first when available. */
    CHECK(dracua_linux_select_input_route(DRACUA_LINUX_SESSION_WAYLAND, 1, 1, 0, &wl_ungranted, &route) == DRACUA_LINUX_OK);
    CHECK(route == DRACUA_LINUX_ROUTE_ATSPI);

    /* Rung 2: isolated Xvfb allows scoped dispatch under background_only; host X11 & Wayland refuse. */
    CHECK(dracua_linux_select_input_route(DRACUA_LINUX_SESSION_XVFB, 1, 0, 0, NULL, &route) == DRACUA_LINUX_OK);
    CHECK(route == DRACUA_LINUX_ROUTE_XVFB_SCOPED);
    CHECK(dracua_linux_select_input_route(DRACUA_LINUX_SESSION_X11, 1, 0, 1, NULL, &route) == DRACUA_LINUX_ERR_BACKGROUND_UNAVAILABLE);
    CHECK(dracua_linux_select_input_route(DRACUA_LINUX_SESSION_WAYLAND, 1, 0, 1, &wl_granted, &route) == DRACUA_LINUX_ERR_BACKGROUND_UNAVAILABLE);

    /* Rung 4: requires !background_only, foreground grant, and (on Wayland) active portal grant. */
    CHECK(dracua_linux_select_input_route(DRACUA_LINUX_SESSION_X11, 0, 0, 0, NULL, &route) == DRACUA_LINUX_ERR_PERMISSION_MISSING);
    CHECK(dracua_linux_select_input_route(DRACUA_LINUX_SESSION_X11, 0, 0, 1, NULL, &route) == DRACUA_LINUX_OK);
    CHECK(route == DRACUA_LINUX_ROUTE_X11_XTEST);
    CHECK(dracua_linux_select_input_route(DRACUA_LINUX_SESSION_WAYLAND, 0, 0, 1, &wl_ungranted, &route) == DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED);
    CHECK(dracua_linux_select_input_route(DRACUA_LINUX_SESSION_WAYLAND, 0, 0, 1, &wl_granted, &route) == DRACUA_LINUX_OK);
    CHECK(route == DRACUA_LINUX_ROUTE_PORTAL_EIS);
    CHECK(dracua_linux_select_input_route(DRACUA_LINUX_SESSION_UNKNOWN, 0, 0, 1, NULL, &route) == DRACUA_LINUX_ERR_COMPOSITOR_UNSUPPORTED);
}

static void test_buffer_protocol_and_nonlinux_stubs(void) {
    const uint8_t payload[] = "hello-linux";
    size_t plen = sizeof(payload) - 1u;
    uint64_t needed = 0u;
    CHECK(dracua_linux_copy_out(payload, plen, NULL, 0u, &needed) == DRACUA_LINUX_ERR_BUFFER_TOO_SMALL);
    CHECK(needed == plen);

    uint8_t small[4] = {0xAA, 0xBB, 0xCC, 0xDD};
    CHECK(dracua_linux_copy_out(payload, plen, small, sizeof(small), &needed) == DRACUA_LINUX_ERR_BUFFER_TOO_SMALL);
    CHECK(needed == plen);
    CHECK(small[0] == 0xAA && small[3] == 0xDD); /* untouched */

    uint8_t exact[16];
    CHECK(dracua_linux_copy_out(payload, plen, exact, sizeof(exact), &needed) == DRACUA_LINUX_OK);
    CHECK(needed == plen && memcmp(exact, payload, plen) == 0);

#ifndef __linux__
    /* Verify fail-closed non-Linux ABI stubs across all 13 runtime entrypoints. */
    dracua_linux_doctor_t doc;
    uint8_t buf[32];
    uint64_t out_len = 99u;
    CHECK(dracua_linux_doctor_probe(NULL, buf, sizeof(buf), &out_len) == DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_doctor_probe(&doc, buf, sizeof(buf), &out_len) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(out_len == 0u);

    dracua_linux_display_t disp[2];
    CHECK(dracua_linux_list_displays(disp, 2u, &out_len) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(dracua_linux_list_windows_json(0u, buf, sizeof(buf), &out_len) == DRACUA_LINUX_ERR_UNSUPPORTED);

    int32_t pid = 5;
    CHECK(dracua_linux_frontmost_pid(&pid) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(pid == 0);

    dracua_linux_ax_req_t req = {.pid = 10, .node_budget = 50u, .depth_budget = 4u, .time_budget_ms = 500u, .window_id = 1u};
    dracua_linux_ax_stats_t stats;
    CHECK(dracua_linux_ax_snapshot_json(&req, &stats, buf, sizeof(buf)) == DRACUA_LINUX_ERR_UNSUPPORTED);

    int32_t ax_err = 9;
    const uint8_t act[] = "click";
    CHECK(dracua_linux_ax_perform(10, 1u, act, 5u, NULL, 0u, 7u, &ax_err) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(ax_err == 0);

    dracua_linux_event_t ev = {.pid = 10, .kind = DRACUA_LINUX_EVENT_MOUSE_CLICK, .window_id = 1u, .local_x = 12.0, .local_y = 8.0, .button = 0u, .click_count = 1u, .modifiers = 0u, .flags = 0u};
    CHECK(dracua_linux_bg_event(&ev, NULL, 0u) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(dracua_linux_foreground_event(&ev, NULL, 0u) == DRACUA_LINUX_ERR_UNSUPPORTED);

    dracua_linux_frame_t bad_frame = {.pid = 10, .flags = 0u, .window_id = 1u, .x = NAN, .y = 0.0, .width = 100.0, .height = 100.0};
    CHECK(dracua_linux_set_window_frame(&bad_frame) == DRACUA_LINUX_ERR_INVALID_ARG);
    dracua_linux_frame_t good_frame = {.pid = 10, .flags = 0u, .window_id = 1u, .x = 0.0, .y = 0.0, .width = 800.0, .height = 600.0};
    CHECK(dracua_linux_set_window_frame(&good_frame) == DRACUA_LINUX_ERR_UNSUPPORTED);

    uint64_t hcount = 9u;
    CHECK(dracua_linux_human_events(0u, &hcount) == DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(hcount == 0u);

    dracua_linux_capture_t cap_meta;
    CHECK(dracua_linux_capture_window_jpeg(1u, 1280u, 80u, 1000u, &cap_meta, buf, sizeof(buf)) == DRACUA_LINUX_ERR_UNSUPPORTED);

    dracua_linux_portal_state_t pstate;
    CHECK(dracua_linux_portal_query(&pstate) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(dracua_linux_portal_close(0u) == DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_portal_close(1u) == DRACUA_LINUX_ERR_UNSUPPORTED);
#endif
}

static void test_frame_int_bounds_and_monitor_code(void) {
    /* #121: dracua_linux_validate_frame must bound x/y to [INT_MIN, INT_MAX] and
       width/height to [1, INT_MAX] before casting to C int / unsigned int. */
    dracua_linux_frame_t valid_min = {
        .pid = 10, .flags = 0u, .window_id = 1u,
        .x = (double)INT_MIN, .y = (double)INT_MIN, .width = 1.0, .height = 1.0,
    };
    dracua_linux_frame_t valid_max = {
        .pid = 10, .flags = 0u, .window_id = 1u,
        .x = (double)INT_MAX, .y = (double)INT_MAX,
        .width = (double)INT_MAX, .height = (double)INT_MAX,
    };
    CHECK(dracua_linux_validate_frame(&valid_min) == DRACUA_LINUX_OK);
    CHECK(dracua_linux_validate_frame(&valid_max) == DRACUA_LINUX_OK);

    const dracua_linux_frame_t out_of_range[] = {
        {.pid = 10, .flags = 0u, .window_id = 1u, .x = (double)INT_MIN - 1.0, .y = 0.0, .width = 100.0, .height = 100.0},
        {.pid = 10, .flags = 0u, .window_id = 1u, .x = (double)INT_MAX + 1.0, .y = 0.0, .width = 100.0, .height = 100.0},
        {.pid = 10, .flags = 0u, .window_id = 1u, .x = 0.0, .y = (double)INT_MIN - 1.0, .width = 100.0, .height = 100.0},
        {.pid = 10, .flags = 0u, .window_id = 1u, .x = 0.0, .y = (double)INT_MAX + 1.0, .width = 100.0, .height = 100.0},
        {.pid = 10, .flags = 0u, .window_id = 1u, .x = 1e20, .y = 0.0, .width = 100.0, .height = 100.0},
        {.pid = 10, .flags = 0u, .window_id = 1u, .x = 0.0, .y = -1e20, .width = 100.0, .height = 100.0},
        {.pid = 10, .flags = 0u, .window_id = 1u, .x = 0.0, .y = 0.0, .width = (double)INT_MAX + 1.0, .height = 100.0},
        {.pid = 10, .flags = 0u, .window_id = 1u, .x = 0.0, .y = 0.0, .width = 100.0, .height = (double)INT_MAX + 1.0},
        {.pid = 10, .flags = 0u, .window_id = 1u, .x = 0.0, .y = 0.0, .width = 0.5, .height = 100.0},
        {.pid = 10, .flags = 0u, .window_id = 1u, .x = 0.0, .y = 0.0, .width = 100.0, .height = 0.5},
    };
    for (size_t i = 0; i < sizeof(out_of_range) / sizeof(out_of_range[0]); i++) {
        CHECK(dracua_linux_validate_frame(&out_of_range[i]) == DRACUA_LINUX_ERR_INVALID_ARG);
    }

    /* #120: human-event monitor guard returns dedicated non-colliding status when inactive. */
    CHECK(dracua_linux_check_human_monitor(0) == DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(dracua_linux_check_human_monitor(1) == DRACUA_LINUX_OK);
}

static void test_hover_scroll_drag_and_defaults(void) {
    /* All-apps mandate: generous default walk budgets when req == NULL. */
    dracua_linux_budget_t def_b;
    dracua_linux_budget_init(&def_b, NULL, 6u);
    CHECK(def_b.node_budget == 400u);
    CHECK(def_b.depth_budget == 32u);
    CHECK(def_b.time_budget_ms == 500u);

    /* Hover (MOUSE_MOVE). */
    dracua_linux_event_t hover = {
        .pid = 42, .kind = DRACUA_LINUX_EVENT_MOUSE_MOVE, .window_id = 10u,
        .local_x = 12.5, .local_y = 24.0, .button = 0u, .click_count = 1u,
        .modifiers = 0u, .flags = 0u,
    };
    CHECK(dracua_linux_validate_event(&hover, NULL, 0u) == DRACUA_LINUX_OK);
    hover.local_x = NAN;
    CHECK(dracua_linux_validate_event(&hover, NULL, 0u) == DRACUA_LINUX_ERR_INVALID_ARG);

    /* Scroll (MOUSE_SCROLL). */
    dracua_linux_event_t scroll = {
        .pid = 42, .kind = DRACUA_LINUX_EVENT_MOUSE_SCROLL, .window_id = 10u,
        .local_x = 50.0, .local_y = 60.0, .button = 1u, .click_count = 4u,
        .modifiers = 0u, .flags = 0u,
    };
    CHECK(dracua_linux_validate_event(&scroll, NULL, 0u) == DRACUA_LINUX_OK);
    scroll.button = 4u;
    CHECK(dracua_linux_validate_event(&scroll, NULL, 0u) == DRACUA_LINUX_ERR_INVALID_ARG);
    scroll.button = 0u;
    scroll.click_count = 0u;
    CHECK(dracua_linux_validate_event(&scroll, NULL, 0u) == DRACUA_LINUX_ERR_INVALID_ARG);
    /* #300: diagonal scroll encodes orthogonal secondary axis "<dir>,<notches>". */
    scroll.button = 1u;
    scroll.click_count = 2u;
    const uint8_t diag_ok[] = "3,2";
    const uint8_t diag_same_axis[] = "0,2";
    const uint8_t diag_zero[] = "3,0";
    CHECK(dracua_linux_validate_event(&scroll, diag_ok, sizeof(diag_ok) - 1u) == DRACUA_LINUX_OK);
    CHECK(dracua_linux_validate_event(&scroll, diag_same_axis, sizeof(diag_same_axis) - 1u) ==
          DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_validate_event(&scroll, diag_zero, sizeof(diag_zero) - 1u) ==
          DRACUA_LINUX_ERR_INVALID_ARG);

    /* Drag (MOUSE_DRAG) with strict target parsing. */
    dracua_linux_event_t drag = {
        .pid = 42, .kind = DRACUA_LINUX_EVENT_MOUSE_DRAG, .window_id = 10u,
        .local_x = 10.0, .local_y = 20.0, .button = 0u, .click_count = 1u,
        .modifiers = 0u, .flags = 0u,
    };
    const uint8_t target_ok[] = "140.5,220";
    CHECK(dracua_linux_validate_event(&drag, target_ok, sizeof(target_ok) - 1u) == DRACUA_LINUX_OK);
    double ex = 0.0, ey = 0.0;
    CHECK(dracua_linux_parse_drag_target(target_ok, sizeof(target_ok) - 1u, &ex, &ey) == DRACUA_LINUX_OK);
    CHECK(ex == 140.5 && ey == 220.0);

    const uint8_t target_nan[] = "nan,20";
    const uint8_t target_bad[] = "10,20,30";
    CHECK(dracua_linux_validate_event(&drag, target_nan, sizeof(target_nan) - 1u) == DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_validate_event(&drag, target_bad, sizeof(target_bad) - 1u) == DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_validate_event(&drag, NULL, 0u) == DRACUA_LINUX_ERR_INVALID_ARG);
}

static void test_jpeg_encoder_and_downscale(void) {
    uint32_t w = 32u, h = 24u;
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3u);
    CHECK(rgb != NULL);
    for (uint32_t y = 0u; y < h; y++) {
        for (uint32_t x = 0u; x < w; x++) {
            uint8_t *p = rgb + ((size_t)y * w + x) * 3u;
            p[0] = (uint8_t)(x * 8u);
            p[1] = (uint8_t)(y * 10u);
            p[2] = (uint8_t)((x + y) * 4u);
        }
    }
    uint8_t *jpeg = NULL;
    size_t jlen = 0u;
    CHECK(dracua_jpeg_encode_rgb24(rgb, w, h, 80u, &jpeg, &jlen) == DRACUA_LINUX_OK);
    CHECK(jpeg != NULL && jlen > 64u);
    CHECK(jpeg[0] == 0xFFu && jpeg[1] == 0xD8u);
    CHECK(jpeg[jlen - 2u] == 0xFFu && jpeg[jlen - 1u] == 0xD9u);
    /* Locate SOF0 (0xFF 0xC0) and verify height/width. */
    int found_sof0 = 0;
    for (size_t i = 0u; i + 9u < jlen; i++) {
        if (jpeg[i] == 0xFFu && jpeg[i + 1u] == 0xC0u) {
            uint32_t jh = ((uint32_t)jpeg[i + 5u] << 8) | (uint32_t)jpeg[i + 6u];
            uint32_t jw = ((uint32_t)jpeg[i + 7u] << 8) | (uint32_t)jpeg[i + 8u];
            CHECK(jw == w && jh == h);
            found_sof0 = 1;
            break;
        }
    }
    CHECK(found_sof0 == 1);
    free(jpeg);

    uint8_t *scaled = NULL;
    uint32_t sw = 0u, sh = 0u;
    CHECK(dracua_downscale_rgb24(rgb, w, h, 16u, &scaled, &sw, &sh) == DRACUA_LINUX_OK);
    CHECK(sw == 16u && sh == 12u);
    CHECK(scaled != NULL);
    free(scaled);

    /* #313: JPEG SOF0 dimensions cap at 65,535. */
    uint8_t *wide = (uint8_t *)calloc(65536u, 3u);
    CHECK(wide != NULL);
    jpeg = NULL;
    jlen = 0u;
    CHECK(dracua_jpeg_encode_rgb24(wide, 65536u, 1u, 80u, &jpeg, &jlen) ==
          DRACUA_LINUX_ERR_INVALID_ARG);
    free(jpeg);
    free(wide);
    free(rgb);
}

static void test_display_context_validation(void) {
    /* Clearing context requires empty display, empty xauthority, and is_xvfb == 0. */
    CHECK(dracua_linux_validate_display_context(NULL, 0u, NULL, 0u, 0) == DRACUA_LINUX_OK);
    CHECK(dracua_linux_validate_display_context(NULL, 0u, (const uint8_t *)"/tmp/xauth", 10u, 0) ==
          DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_validate_display_context(NULL, 0u, NULL, 0u, 1) ==
          DRACUA_LINUX_ERR_INVALID_ARG);

    /* Valid isolated Xvfb display and Xauthority paths pass. */
    const uint8_t d101[] = ":101";
    const uint8_t d101s[] = ":101.0";
    const uint8_t xauth[] = "/tmp/dracua-xvfb-1/Xauthority";
    CHECK(dracua_linux_validate_display_context(d101, 4u, xauth, sizeof(xauth) - 1u, 1) ==
          DRACUA_LINUX_OK);
    CHECK(dracua_linux_validate_display_context(d101s, 6u, NULL, 0u, 1) == DRACUA_LINUX_OK);

    /* Host :0 / :0.0 is allowed only when is_xvfb == 0, NEVER when is_xvfb == 1. */
    const uint8_t d0[] = ":0";
    const uint8_t d00[] = ":0.0";
    CHECK(dracua_linux_validate_display_context(d0, 2u, NULL, 0u, 0) == DRACUA_LINUX_OK);
    CHECK(dracua_linux_validate_display_context(d0, 2u, NULL, 0u, 1) ==
          DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_validate_display_context(d00, 4u, NULL, 0u, 1) ==
          DRACUA_LINUX_ERR_INVALID_ARG);

    /* Bad display syntax, control bytes, and relative or ".." Xauthority paths fail closed. */
    const uint8_t bad_disp[] = "not-a-display";
    const uint8_t rel_auth[] = "tmp/Xauthority";
    const uint8_t dotdot_auth[] = "/tmp/../etc/passwd";
    CHECK(dracua_linux_validate_display_context(bad_disp, sizeof(bad_disp) - 1u, NULL, 0u, 0) ==
          DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_validate_display_context(d101, 4u, rel_auth, sizeof(rel_auth) - 1u, 1) ==
          DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_validate_display_context(d101, 4u, dotdot_auth, sizeof(dotdot_auth) - 1u,
                                                1) == DRACUA_LINUX_ERR_INVALID_ARG);
#ifndef __linux__
    CHECK(dracua_linux_set_display_context(d0, 2u, NULL, 0u, 1) == DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_set_display_context(d101, 4u, xauth, sizeof(xauth) - 1u, 1) ==
          DRACUA_LINUX_ERR_UNSUPPORTED);
#endif
}

int main(void) {
    test_abi_layout_and_status_bands();
    test_session_classifier_and_capabilities();
    test_atspi_redaction_and_gtk3_budgets();
    test_monotonic_element_ids();
    test_portal_state_machine_and_restore_tokens();
    test_input_route_selector();
    test_buffer_protocol_and_nonlinux_stubs();
    test_frame_int_bounds_and_monitor_code();
    test_hover_scroll_drag_and_defaults();
    test_jpeg_encoder_and_downscale();
    test_display_context_validation();

    printf("%d shim checks, %d failed\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
