/*
 * Permanent C11 Tier 1 unit harness for ffi/windows portable core.
 *
 * Compiled and executed under ASan + UBSan by scripts/gate/ffi-windows.sh (G2-FFI-WINDOWS).
 * Touches no live OS state, steals no focus, and sends no events.
 */
#include "dracua_windows_internal.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

_Static_assert(sizeof(dracua_windows_doctor_t) == 32, "dracua_windows_doctor_t must be 32 bytes");
_Static_assert(sizeof(dracua_windows_display_t) == 64, "dracua_windows_display_t must be 64 bytes");
_Static_assert(offsetof(dracua_windows_display_t, is_virtual) == 56,
               "dracua_windows_display_t.is_virtual must sit at offset 56");
_Static_assert(sizeof(dracua_windows_ax_req_t) == 24, "dracua_windows_ax_req_t must be 24 bytes");
_Static_assert(sizeof(dracua_windows_ax_stats_t) == 24,
               "dracua_windows_ax_stats_t must be 24 bytes");
_Static_assert(sizeof(dracua_windows_event_t) == 32, "dracua_windows_event_t must be 32 bytes");
_Static_assert(sizeof(dracua_windows_frame_t) == 32, "dracua_windows_frame_t must be 32 bytes");
_Static_assert(sizeof(dracua_windows_capture_t) == 40,
               "dracua_windows_capture_t must be 40 bytes");

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        g_checks++;                                                                      \
        if (!(cond)) {                                                                   \
            g_failures++;                                                                \
            printf("FAIL %s:%d %s: %s\n", __FILE__, __LINE__, __func__, #cond);          \
        }                                                                                \
    } while (0)

static int close_to(double a, double b) { return fabs(a - b) < 1e-6; }

static dracua_windows_display_t make_disp(uint32_t id, uint32_t main, double x, double y, double w,
                                          double h, double scale, uint32_t is_virtual) {
    dracua_windows_display_t d;
    memset(&d, 0, sizeof(d));
    d.display_id = id;
    d.is_main = main;
    d.x = x;
    d.y = y;
    d.width = w;
    d.height = h;
    d.pixel_width = (uint32_t)w;
    d.pixel_height = (uint32_t)h;
    d.scale_factor = scale;
    d.is_virtual = is_virtual;
    d.reserved = 0;
    return d;
}

static void test_multimonitor_dip_scaling(void) {
    /* #49 canonical layout: 150% primary (0..3840), 100% left (-1920..0), two 100% right. */
    dracua_windows_display_t desk[4] = {
        make_disp(1, 1, 0.0, 0.0, 3840.0, 2160.0, 1.5, 0),
        make_disp(2, 0, -1920.0, 0.0, 1920.0, 1080.0, 1.0, 0),
        make_disp(3, 0, 3840.0, 0.0, 1920.0, 1080.0, 1.0, 0),
        make_disp(4, 0, 5760.0, 0.0, 1920.0, 1080.0, 1.0, 1),
    };
    CHECK(dracua_win_displays_are_disjoint(desk, 4) == 1);

    /* Overlapping layout must be detected as non-disjoint. */
    dracua_windows_display_t bad_desk[2] = {
        make_disp(1, 1, 0.0, 0.0, 3840.0, 2160.0, 1.5, 0),
        make_disp(2, 0, -1280.0, 0.0, 1920.0, 1080.0, 1.0, 0), /* overlaps 0..640 */
    };
    CHECK(dracua_win_displays_are_disjoint(bad_desk, 2) == 0);

    /* Unambiguous monitor lookup across seams, including negative origins. */
    size_t idx = 99;
    CHECK(dracua_win_find_display_for_phys_point(desk, 4, -1920.0, 0.0, &idx) == DRACUA_WINDOWS_OK);
    CHECK(idx == 1);
    CHECK(dracua_win_find_display_for_phys_point(desk, 4, -1.0, 1079.0, &idx) == DRACUA_WINDOWS_OK);
    CHECK(idx == 1);
    CHECK(dracua_win_find_display_for_phys_point(desk, 4, 0.0, 0.0, &idx) == DRACUA_WINDOWS_OK);
    CHECK(idx == 0);
    CHECK(dracua_win_find_display_for_phys_point(desk, 4, 3839.0, 2159.0, &idx) ==
          DRACUA_WINDOWS_OK);
    CHECK(idx == 0);
    CHECK(dracua_win_find_display_for_phys_point(desk, 4, 3840.0, 100.0, &idx) ==
          DRACUA_WINDOWS_OK);
    CHECK(idx == 2);
    CHECK(dracua_win_find_display_for_phys_point(desk, 4, 5760.0, 100.0, &idx) ==
          DRACUA_WINDOWS_OK);
    CHECK(idx == 3);
    CHECK(dracua_win_find_display_for_phys_point(desk, 4, 7680.0, 100.0, &idx) ==
          DRACUA_WINDOWS_ERR_WINDOW_NOT_FOUND);

    /* Exact physical <-> local-DIP round-trip across scales and negative origins. */
    const double scales[6] = {1.0, 1.25, 1.5, 1.75, 2.0, 3.0};
    for (size_t i = 0; i < 6; i++) {
        dracua_windows_display_t d = make_disp(10, 0, -2560.0, -1440.0, 2560.0, 1440.0, scales[i], 0);
        double dip_x = 0.0, dip_y = 0.0, phys_x = 0.0, phys_y = 0.0;
        CHECK(dracua_win_phys_to_local_dip(&d, -1280.0, -720.0, &dip_x, &dip_y) ==
              DRACUA_WINDOWS_OK);
        CHECK(close_to(dip_x, 1280.0 / scales[i]));
        CHECK(close_to(dip_y, 720.0 / scales[i]));
        CHECK(dracua_win_local_dip_to_phys(&d, dip_x, dip_y, &phys_x, &phys_y) ==
              DRACUA_WINDOWS_OK);
        CHECK(close_to(phys_x, -1280.0));
        CHECK(close_to(phys_y, -720.0));
    }

    /* Invalid inputs are rejected cleanly. */
    double dx = 0.0, dy = 0.0;
    dracua_windows_display_t zero_scale = make_disp(1, 1, 0.0, 0.0, 1920.0, 1080.0, 0.0, 0);
    CHECK(dracua_win_phys_to_local_dip(&zero_scale, 10.0, 10.0, &dx, &dy) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_phys_to_local_dip(&desk[0], NAN, 10.0, &dx, &dy) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_local_dip_to_phys(&desk[0], 10.0, INFINITY, &dx, &dy) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_find_display_for_phys_point(NULL, 1, 0.0, 0.0, &idx) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
}

static void test_sendinput_virtual_desk_clamping(void) {
    int32_t ax = -1, ay = -1;
    /* Virtual desktop spanning x: -1920..7680 (w=9600), y: -500..1660 (h=2160). */
    CHECK(dracua_win_phys_to_virtual_desk_abs(-1920.0, -500.0, -1920.0, -500.0, 9600.0, 2160.0, &ax,
                                              &ay) == DRACUA_WINDOWS_OK);
    CHECK(ax == 0 && ay == 0);

    CHECK(dracua_win_phys_to_virtual_desk_abs(7679.0, 1659.0, -1920.0, -500.0, 9600.0, 2160.0, &ax,
                                              &ay) == DRACUA_WINDOWS_OK);
    CHECK(ax == 65535 && ay == 65535);

    /* Out-of-bounds clamp safely into [0, 65535]. */
    CHECK(dracua_win_phys_to_virtual_desk_abs(-99999.0, -99999.0, -1920.0, -500.0, 9600.0, 2160.0,
                                              &ax, &ay) == DRACUA_WINDOWS_OK);
    CHECK(ax == 0 && ay == 0);

    CHECK(dracua_win_phys_to_virtual_desk_abs(99999.0, 99999.0, -1920.0, -500.0, 9600.0, 2160.0,
                                              &ax, &ay) == DRACUA_WINDOWS_OK);
    CHECK(ax == 65535 && ay == 65535);

    /* Degenerate 1x1 desktop and invalid desktop dimensions. */
    CHECK(dracua_win_phys_to_virtual_desk_abs(0.0, 0.0, 0.0, 0.0, 1.0, 1.0, &ax, &ay) ==
          DRACUA_WINDOWS_OK);
    CHECK(ax == 0 && ay == 0);
    CHECK(dracua_win_phys_to_virtual_desk_abs(0.0, 0.0, 0.0, 0.0, 0.0, 1080.0, &ax, &ay) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_phys_to_virtual_desk_abs(NAN, 0.0, 0.0, 0.0, 1920.0, 1080.0, &ax, &ay) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
}

static void test_uipi_matrix(void) {
    /* Same or lower non-elevated integrity passes. */
    CHECK(dracua_win_check_uipi(DRACUA_WIN_RID_MEDIUM, DRACUA_WIN_RID_MEDIUM, 0) ==
          DRACUA_WINDOWS_OK);
    CHECK(dracua_win_check_uipi(DRACUA_WIN_RID_MEDIUM, DRACUA_WIN_RID_LOW, 0) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_check_uipi(DRACUA_WIN_RID_MEDIUM, DRACUA_WIN_RID_UNTRUSTED, 0) ==
          DRACUA_WINDOWS_OK);

    /* Higher target without UIAccess fails with UIPI blocked (-30). */
    CHECK(dracua_win_check_uipi(DRACUA_WIN_RID_LOW, DRACUA_WIN_RID_MEDIUM, 0) ==
          DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED);
    CHECK(dracua_win_check_uipi(DRACUA_WIN_RID_LOW, DRACUA_WIN_RID_MEDIUM, 1) ==
          DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED);
    CHECK(dracua_win_check_uipi(DRACUA_WIN_RID_MEDIUM, DRACUA_WIN_RID_MEDIUM_PLUS, 0) ==
          DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED);

    /* UIAccess at Medium may bridge only Medium+ non-elevated UI, never High or System. */
    CHECK(dracua_win_check_uipi(DRACUA_WIN_RID_MEDIUM, DRACUA_WIN_RID_MEDIUM_PLUS, 1) ==
          DRACUA_WINDOWS_OK);
    CHECK(dracua_win_check_uipi(DRACUA_WIN_RID_MEDIUM, DRACUA_WIN_RID_HIGH, 0) ==
          DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED);
    CHECK(dracua_win_check_uipi(DRACUA_WIN_RID_MEDIUM, DRACUA_WIN_RID_HIGH, 1) ==
          DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED);
    CHECK(dracua_win_check_uipi(DRACUA_WIN_RID_HIGH, DRACUA_WIN_RID_HIGH, 1) ==
          DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED);
    CHECK(dracua_win_check_uipi(DRACUA_WIN_RID_HIGH, DRACUA_WIN_RID_SYSTEM, 1) ==
          DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED);

    /* Session isolation. */
    CHECK(dracua_win_check_session_match(1, 1) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_check_session_match(1, 2) == DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED);
}

static void test_desktop_state_gate(void) {
    CHECK(dracua_win_check_desktop_state(1, "Default", DRACUA_WIN_WTS_ACTIVE, 0, 0) ==
          DRACUA_WINDOWS_OK);
    CHECK(dracua_win_check_desktop_state(1, "default", DRACUA_WIN_WTS_ACTIVE, 0, 0) ==
          DRACUA_WINDOWS_OK);

    /* Secure desktop / UAC / Winlogon. */
    CHECK(dracua_win_check_desktop_state(0, "Default", DRACUA_WIN_WTS_ACTIVE, 0, 0) ==
          DRACUA_WINDOWS_ERR_WIN_SECURE_DESKTOP);
    CHECK(dracua_win_check_desktop_state(1, "Winlogon", DRACUA_WIN_WTS_ACTIVE, 0, 0) ==
          DRACUA_WINDOWS_ERR_WIN_SECURE_DESKTOP);
    CHECK(dracua_win_check_desktop_state(1, "Screen-saver", DRACUA_WIN_WTS_ACTIVE, 0, 0) ==
          DRACUA_WINDOWS_ERR_WIN_SECURE_DESKTOP);
    CHECK(dracua_win_check_desktop_state(1, NULL, DRACUA_WIN_WTS_ACTIVE, 0, 0) ==
          DRACUA_WINDOWS_ERR_WIN_SECURE_DESKTOP);

    /* Locked or disconnected WTS session. */
    CHECK(dracua_win_check_desktop_state(1, "Default", DRACUA_WIN_WTS_DISCONNECTED, 0, 0) ==
          DRACUA_WINDOWS_ERR_SCREEN_LOCKED);
    CHECK(dracua_win_check_desktop_state(1, "Default", DRACUA_WIN_WTS_ACTIVE, 1, 0) ==
          DRACUA_WINDOWS_ERR_SCREEN_LOCKED);

    /* Display asleep. */
    CHECK(dracua_win_check_desktop_state(1, "Default", DRACUA_WIN_WTS_ACTIVE, 0, 1) ==
          DRACUA_WINDOWS_ERR_DISPLAY_ASLEEP);
}

static void test_bg_surface_allowlist_and_bounds(void) {
    /* Only verified uia_win32 is allowed. */
    CHECK(dracua_win_bg_surface_allowed(DRACUA_WINDOWS_SURFACE_UIA_WIN32, 0, 0.0, 0.0) ==
          DRACUA_WINDOWS_OK);
    CHECK(dracua_win_bg_surface_allowed(DRACUA_WINDOWS_SURFACE_UIA_WIN32, 1, -32768.0, 32767.0) ==
          DRACUA_WINDOWS_OK);
    CHECK(dracua_win_bg_surface_allowed(DRACUA_WINDOWS_SURFACE_UIA_WIN32, 1, 32767.0, -32768.0) ==
          DRACUA_WINDOWS_OK);

    /* Out-of-range client coords on Win32 fail with ERR_INVALID_ARG. */
    CHECK(dracua_win_bg_surface_allowed(DRACUA_WINDOWS_SURFACE_UIA_WIN32, 1, -32769.0, 0.0) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_bg_surface_allowed(DRACUA_WINDOWS_SURFACE_UIA_WIN32, 1, 0.0, 32768.0) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_bg_surface_allowed(DRACUA_WINDOWS_SURFACE_UIA_WIN32, 1, NAN, 0.0) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);

    /* Non-Win32 surfaces are refused with ERR_WIN_SURFACE_UNSUPPORTED (-34). */
    const uint32_t refused[] = {
        DRACUA_WINDOWS_SURFACE_UNKNOWN,        DRACUA_WINDOWS_SURFACE_UIA_XAML,
        DRACUA_WINDOWS_SURFACE_UIA_WPF,        DRACUA_WINDOWS_SURFACE_CHROMIUM,
        DRACUA_WINDOWS_SURFACE_POINTER_READING, 99u,
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        CHECK(dracua_win_bg_surface_allowed(refused[i], 1, 10.0, 10.0) ==
              DRACUA_WINDOWS_ERR_WIN_SURFACE_UNSUPPORTED);
    }
}

static void test_password_redaction_and_runtime_id(void) {
    CHECK(dracua_win_should_redact_uia_element(1, 50000, "Button", "btn1") == 1);
    CHECK(dracua_win_should_redact_uia_element(0, DRACUA_WIN_UIA_EDIT_CONTROL_TYPE,
                                               "Enter Password", "txt1") == 1);
    CHECK(dracua_win_should_redact_uia_element(0, DRACUA_WIN_UIA_EDIT_CONTROL_TYPE, "Input",
                                               "api_key_field") == 1);
    CHECK(dracua_win_should_redact_uia_element(0, DRACUA_WIN_UIA_EDIT_CONTROL_TYPE, "OTP Code",
                                               "box") == 1);
    CHECK(dracua_win_should_redact_uia_element(0, DRACUA_WIN_UIA_EDIT_CONTROL_TYPE, "Search",
                                               "search_box") == 0);
    CHECK(dracua_win_should_redact_uia_element(0, 50000, "Reset Password", "btn_reset") == 0);

    const int32_t rid_a[3] = {42, 1001, 7};
    const int32_t rid_b[3] = {42, 1001, 8};
    uint64_t h1 = dracua_win_hash_runtime_id(1, rid_a, 3, 0);
    uint64_t h2 = dracua_win_hash_runtime_id(1, rid_b, 3, 0);
    uint64_t h3 = dracua_win_hash_runtime_id(1, rid_a, 3, 1);
    uint64_t h4 = dracua_win_hash_runtime_id(2, rid_a, 3, 0);
    CHECK(h1 >= 1 && h1 <= DRACUA_WIN_ELEMENT_ID_MASK);
    CHECK(h2 >= 1 && h2 <= DRACUA_WIN_ELEMENT_ID_MASK);
    CHECK(h1 != h2 && h1 != h3 && h1 != h4);
}

static void test_buffer_protocol_and_host_stubs(void) {
    const uint8_t msg[5] = {'h', 'e', 'l', 'l', 'o'};
    uint8_t out[8] = {9, 9, 9, 9, 9, 9, 9, 9};
    uint64_t len = 0;

    /* Size query */
    CHECK(dracua_win_copy_utf8_buf(msg, 5, NULL, 0, &len) == DRACUA_WINDOWS_ERR_BUFFER_TOO_SMALL);
    CHECK(len == 5);

    /* Short buffer stays untouched */
    CHECK(dracua_win_copy_utf8_buf(msg, 5, out, 3, &len) == DRACUA_WINDOWS_ERR_BUFFER_TOO_SMALL);
    CHECK(len == 5 && out[0] == 9 && out[1] == 9 && out[2] == 9);

    /* Exact fit succeeds */
    CHECK(dracua_win_copy_utf8_buf(msg, 5, out, 5, &len) == DRACUA_WINDOWS_OK);
    CHECK(len == 5 && memcmp(out, msg, 5) == 0);

    /* ABI version and fail-closed non-Windows stubs */
    CHECK(dracua_windows_abi_version() == DRACUA_WINDOWS_ABI_VERSION);
#ifndef _WIN32
    dracua_windows_doctor_t doc;
    uint64_t out_len = 99;
    CHECK(dracua_windows_doctor_probe(&doc, out, sizeof(out), &out_len) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(out_len == 0);

    dracua_windows_display_t disp;
    uint64_t disp_count = 99;
    CHECK(dracua_windows_list_displays(&disp, 1, &disp_count) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(disp_count == 0);

    CHECK(dracua_windows_list_windows_json(0, out, sizeof(out), &out_len) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED);

    int32_t pid = 77;
    CHECK(dracua_windows_frontmost_pid(&pid) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(pid == 0);

    dracua_windows_ax_req_t req = {100, 50, 4, 1000, 1};
    dracua_windows_ax_stats_t stats;
    CHECK(dracua_windows_ax_snapshot_json(&req, &stats, out, sizeof(out)) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED);

    int32_t ax_err = 5;
    CHECK(dracua_windows_ax_perform(100, 1, msg, 5, NULL, 0, 1, &ax_err) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(ax_err == 0);

    dracua_windows_event_t ev = {DRACUA_WINDOWS_EVENT_MOUSE_CLICK, 0, 1, 0, 10.0, 20.0};
    CHECK(dracua_windows_bg_event(100, 1, DRACUA_WINDOWS_SURFACE_UIA_WIN32, &ev, NULL, 0) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_windows_foreground_input(100, 1, &ev, NULL, 0) == DRACUA_WINDOWS_ERR_UNSUPPORTED);

    dracua_windows_frame_t frame = {0.0, 0.0, 800.0, 600.0};
    CHECK(dracua_windows_set_window_frame(100, 1, &frame) == DRACUA_WINDOWS_ERR_UNSUPPORTED);

    uint64_t human = 11;
    CHECK(dracua_windows_human_events(0, &human) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(human == 0);

    dracua_windows_capture_t cap;
    CHECK(dracua_windows_capture_window_jpeg(1, 1280, 80, 2000, &cap, out, sizeof(out)) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED);
#endif
}

static void test_modifiers_and_ax_action_allowlist(void) {
    /* Valid foreground modifier masks pass, and unknown bits fail with ERR_UNSUPPORTED (-14). */
    CHECK(dracua_win_validate_modifiers(0u, 0) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_validate_modifiers(DRACUA_WINDOWS_MODIFIER_SHIFT, 0) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_validate_modifiers(DRACUA_WIN_MODIFIER_KNOWN_MASK, 0) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_validate_modifiers(0x10u, 0) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_win_validate_modifiers(DRACUA_WINDOWS_MODIFIER_CONTROL | 0x80u, 0) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_win_validate_modifiers(0xFFFFFFFFu, 0) == DRACUA_WINDOWS_ERR_UNSUPPORTED);

    /* Background PostMessageW accepts zero modifiers only; any non-zero mask returns -14. */
    CHECK(dracua_win_validate_modifiers(0u, 1) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_validate_modifiers(DRACUA_WINDOWS_MODIFIER_SHIFT, 1) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_win_validate_modifiers(DRACUA_WINDOWS_MODIFIER_CONTROL, 1) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_win_validate_modifiers(DRACUA_WINDOWS_MODIFIER_OPTION, 1) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_win_validate_modifiers(DRACUA_WINDOWS_MODIFIER_COMMAND, 1) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_win_validate_modifiers(0x20u, 1) == DRACUA_WINDOWS_ERR_UNSUPPORTED);

    /* Ordered modifier VK expansion for matched SendInput key-down / reverse key-up. */
    uint16_t vks[4] = {0, 0, 0, 0};
    size_t n = 99;
    CHECK(dracua_win_modifier_vks(0u, vks, &n) == DRACUA_WINDOWS_OK);
    CHECK(n == 0);

    uint32_t all_mods = DRACUA_WINDOWS_MODIFIER_CONTROL | DRACUA_WINDOWS_MODIFIER_SHIFT |
                        DRACUA_WINDOWS_MODIFIER_OPTION | DRACUA_WINDOWS_MODIFIER_COMMAND;
    CHECK(dracua_win_modifier_vks(all_mods, vks, &n) == DRACUA_WINDOWS_OK);
    CHECK(n == 4);
    CHECK(vks[0] == DRACUA_WIN_VK_CONTROL);
    CHECK(vks[1] == DRACUA_WIN_VK_SHIFT);
    CHECK(vks[2] == DRACUA_WIN_VK_MENU);
    CHECK(vks[3] == DRACUA_WIN_VK_LWIN);

    CHECK(dracua_win_modifier_vks(0x40u, vks, &n) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(n == 0);
    CHECK(dracua_win_modifier_vks(0u, NULL, &n) == DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_modifier_vks(0u, vks, NULL) == DRACUA_WINDOWS_ERR_INVALID_ARG);

    /* Strict ax_perform allowlist: only press, invoke, toggle, select, set_value, and focus. */
    CHECK(dracua_win_classify_ax_action((const uint8_t *)"press", 5) == DRACUA_WIN_ACTION_PRESS);
    CHECK(dracua_win_classify_ax_action((const uint8_t *)"invoke", 6) == DRACUA_WIN_ACTION_INVOKE);
    CHECK(dracua_win_classify_ax_action((const uint8_t *)"toggle", 6) == DRACUA_WIN_ACTION_TOGGLE);
    CHECK(dracua_win_classify_ax_action((const uint8_t *)"set_value", 9) ==
          DRACUA_WIN_ACTION_SET_VALUE);
    CHECK(dracua_win_classify_ax_action((const uint8_t *)"focus", 5) == DRACUA_WIN_ACTION_FOCUS);

    CHECK(dracua_win_classify_ax_action((const uint8_t *)"", 0) == DRACUA_WIN_ACTION_UNKNOWN);
    CHECK(dracua_win_classify_ax_action(NULL, 5) == DRACUA_WIN_ACTION_UNKNOWN);
    CHECK(dracua_win_classify_ax_action((const uint8_t *)"Press", 5) == DRACUA_WIN_ACTION_UNKNOWN);
    CHECK(dracua_win_classify_ax_action((const uint8_t *)"delete", 6) == DRACUA_WIN_ACTION_UNKNOWN);
    CHECK(dracua_win_classify_ax_action((const uint8_t *)"expand", 6) == DRACUA_WIN_ACTION_UNKNOWN);
}

static void test_offered_actions_match_what_perform_runs(void) {
    char out[64];
    CHECK(dracua_win_actions_json(0u, out, sizeof(out)) == 2 && strcmp(out, "[]") == 0);
    CHECK(dracua_win_actions_json(DRACUA_WIN_PATTERN_TOGGLE, out, sizeof(out)) > 0);
    CHECK(strcmp(out, "[\"press\",\"toggle\"]") == 0);
    CHECK(dracua_win_actions_json(DRACUA_WIN_PATTERN_SELECT, out, sizeof(out)) > 0);
    CHECK(strcmp(out, "[\"select\"]") == 0);

    /* For every pattern mix, each offered name must be one that ax_perform accepts on Rung 1. */
    for (uint32_t mask = 0; mask < 16u; mask++) {
        size_t len = dracua_win_actions_json(mask, out, sizeof(out));
        CHECK(len >= 2 && len == strlen(out));
        const char *p = out;
        while ((p = strchr(p, '"')) != NULL) {
            const char *end = strchr(p + 1, '"');
            CHECK(end != NULL);
            if (!end) break;
            int32_t kind =
                dracua_win_classify_ax_action((const uint8_t *)(p + 1), (size_t)(end - p - 1));
            CHECK(dracua_win_check_ax_action(kind) == DRACUA_WINDOWS_OK);
            p = end + 1;
        }
    }

    /* A short buffer is refused, never overrun. */
    size_t full = dracua_win_actions_json(15u, out, sizeof(out));
    for (size_t cap = 0; cap <= full; cap++) {
        CHECK(dracua_win_actions_json(15u, out, cap) == 0);
    }
    CHECK(dracua_win_actions_json(15u, NULL, 64) == 0);

    /* Rung 1 refuses focus by name, and anything it does not know. */
    CHECK(dracua_win_check_ax_action(DRACUA_WIN_ACTION_FOCUS) ==
          DRACUA_WINDOWS_ERR_BACKGROUND_UNAVAILABLE);
    CHECK(dracua_win_check_ax_action(DRACUA_WIN_ACTION_UNKNOWN) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_win_check_ax_action(99) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
}

static void test_human_hook_verification(void) {
    CHECK(DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE == -35);
    CHECK(DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE != DRACUA_WINDOWS_ERR_USER_INTERFERENCE);

    /* Both WH_KEYBOARD_LL and WH_MOUSE_LL hooks AND an active message loop are required. */
    CHECK(dracua_win_check_human_hooks(1, 1, 1) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_check_human_hooks(0, 0, 0) == DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE);
    CHECK(dracua_win_check_human_hooks(1, 0, 1) == DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE);
    CHECK(dracua_win_check_human_hooks(0, 1, 1) == DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE);
    CHECK(dracua_win_check_human_hooks(1, 1, 0) == DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE);
    CHECK(dracua_win_check_human_hooks(1, 0, 0) == DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE);
    CHECK(dracua_win_check_human_hooks(0, 1, 0) == DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE);
    CHECK(dracua_win_check_human_hooks(0, 0, 1) == DRACUA_WINDOWS_ERR_WIN_HOOK_UNAVAILABLE);
}

int main(void) {
    test_multimonitor_dip_scaling();
    test_sendinput_virtual_desk_clamping();
    test_uipi_matrix();
    test_desktop_state_gate();
    test_bg_surface_allowlist_and_bounds();
    test_password_redaction_and_runtime_id();
    test_buffer_protocol_and_host_stubs();
    test_modifiers_and_ax_action_allowlist();
    test_offered_actions_match_what_perform_runs();
    test_human_hook_verification();
    printf("%d shim checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
