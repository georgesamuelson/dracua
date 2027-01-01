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

    /* ABI version macro is verified unconditionally; host stubs exist only when !_WIN32. */
    CHECK(DRACUA_WINDOWS_ABI_VERSION == 2);
#ifndef _WIN32
    CHECK(dracua_windows_abi_version() == DRACUA_WINDOWS_ABI_VERSION);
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

    uint64_t ph = 99;
    CHECK(dracua_windows_pipe_default_name(DRACUA_WINDOWS_PIPE_CHANNEL_AGENT, out, sizeof(out), &out_len) ==
          DRACUA_WINDOWS_ERR_UNSUPPORTED && out_len == 0);
    CHECK(dracua_windows_pipe_listen(msg, 5, 8, &ph) == DRACUA_WINDOWS_ERR_UNSUPPORTED && ph == 0);
    CHECK(dracua_windows_pipe_accept(1, 10, &ph) == DRACUA_WINDOWS_ERR_UNSUPPORTED && ph == 0);
    CHECK(dracua_windows_pipe_connect(msg, 5, 10, &ph) == DRACUA_WINDOWS_ERR_UNSUPPORTED && ph == 0);
    CHECK(dracua_windows_pipe_read(1, 10, out, sizeof(out), &out_len) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_windows_pipe_write(1, 10, msg, 5, &out_len) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_windows_pipe_close(1) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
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

static void test_w5_element_fingerprint_and_readonly(void) {
    /* Exact match passes; NULL and empty strings are treated identically. */
    CHECK(dracua_win_check_element_fingerprint(50000, 50000, "btn_save", "btn_save", "Save",
                                               "Save") == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_check_element_fingerprint(50004, 50004, NULL, "", "", NULL) ==
          DRACUA_WINDOWS_OK);
    CHECK(dracua_win_check_element_fingerprint(50004, 50004, "", NULL, "Search", "Search") ==
          DRACUA_WINDOWS_OK);

    /* Any drift in ControlType, AutomationId, or Name is refused as ELEMENT_STALE. */
    CHECK(dracua_win_check_element_fingerprint(50000, 50004, "btn_save", "btn_save", "Save",
                                               "Save") == DRACUA_WINDOWS_ERR_ELEMENT_STALE);
    CHECK(dracua_win_check_element_fingerprint(50000, 50000, "btn_save", "btn_delete", "Save",
                                               "Save") == DRACUA_WINDOWS_ERR_ELEMENT_STALE);
    CHECK(dracua_win_check_element_fingerprint(50000, 50000, "btn_save", "btn_save", "Save",
                                               "Delete") == DRACUA_WINDOWS_ERR_ELEMENT_STALE);
    CHECK(dracua_win_check_element_fingerprint(50000, 50000, "btn_save", "", "Save", "Save") ==
          DRACUA_WINDOWS_ERR_ELEMENT_STALE);
    CHECK(dracua_win_check_element_fingerprint(50000, 50000, "", "btn_save", "Save", "Save") ==
          DRACUA_WINDOWS_ERR_ELEMENT_STALE);
    CHECK(dracua_win_check_element_fingerprint(50000, 50000, "btn_save", "BTN_SAVE", "Save",
                                               "Save") == DRACUA_WINDOWS_ERR_ELEMENT_STALE);
    CHECK(dracua_win_check_element_fingerprint(50000, 50000, "btn_save", "btn_save", "Save",
                                               "save") == DRACUA_WINDOWS_ERR_ELEMENT_STALE);

    /* Read-only ValuePattern controls fail pre-send with UNSUPPORTED, never ACTION_FAILED. */
    CHECK(dracua_win_check_value_writable(1, 0) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_check_value_writable(1, 1) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_win_check_value_writable(0, 0) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_win_check_value_writable(0, 1) == DRACUA_WINDOWS_ERR_UNSUPPORTED);
    CHECK(dracua_win_check_value_writable(1, 1) != DRACUA_WINDOWS_ERR_ACTION_FAILED);
}

static void test_w6_hwnd_owner_validation(void) {
    /* Exact PID ownership match passes. */
    CHECK(dracua_win_check_hwnd_owner(1234, 1, 1234u) == DRACUA_WINDOWS_OK);

    /* Recycled HWND now owned by another PID fails closed with WINDOW_NOT_FOUND. */
    CHECK(dracua_win_check_hwnd_owner(1234, 1, 5678u) == DRACUA_WINDOWS_ERR_WINDOW_NOT_FOUND);
    CHECK(dracua_win_check_hwnd_owner(1234, 0, 1234u) == DRACUA_WINDOWS_ERR_WINDOW_NOT_FOUND);
    CHECK(dracua_win_check_hwnd_owner(1234, 1, 0u) == DRACUA_WINDOWS_ERR_WINDOW_NOT_FOUND);

    /* Expected PID 0 (for entrypoints without a pid parameter) still requires live non-zero owner. */
    CHECK(dracua_win_check_hwnd_owner(0, 1, 4321u) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_check_hwnd_owner(0, 1, 0u) == DRACUA_WINDOWS_ERR_WINDOW_NOT_FOUND);
    CHECK(dracua_win_check_hwnd_owner(0, 0, 4321u) == DRACUA_WINDOWS_ERR_WINDOW_NOT_FOUND);

    /* Negative PIDs are rejected as invalid arguments. */
    CHECK(dracua_win_check_hwnd_owner(-1, 1, 1234u) == DRACUA_WINDOWS_ERR_INVALID_ARG);
}

static void test_w7_dwm_border_compensation_and_verification(void) {
    /* Standard Win10/11 7 px left, right, and bottom invisible shadow borders. */
    dracua_win_rect_t win_rc = {93, 100, 907, 707};
    dracua_win_rect_t ext_rc = {100, 100, 900, 700};
    dracua_windows_frame_t target = {200.0, 150.0, 800.0, 600.0};
    int32_t ax = 0, ay = 0, aw = 0, ah = 0;

    CHECK(dracua_win_compensate_dwm_frame(&target, &win_rc, &ext_rc, 1, &ax, &ay, &aw, &ah) ==
          DRACUA_WINDOWS_OK);
    CHECK(ax == 193 && ay == 150 && aw == 814 && ah == 607);

    /* Negative-origin multi-monitor target with 8 px borders on all sides except top. */
    dracua_win_rect_t win_neg = {-1928, -500, -632, 228};
    dracua_win_rect_t ext_neg = {-1920, -500, -640, 220};
    dracua_windows_frame_t target_neg = {-1920.0, -500.0, 1280.0, 720.0};
    CHECK(dracua_win_compensate_dwm_frame(&target_neg, &win_neg, &ext_neg, 1, &ax, &ay, &aw,
                                          &ah) == DRACUA_WINDOWS_OK);
    CHECK(ax == -1928 && ay == -500 && aw == 1296 && ah == 728);

    /* Without DWM extended bounds, target passes through uncompensated. */
    CHECK(dracua_win_compensate_dwm_frame(&target, NULL, NULL, 0, &ax, &ay, &aw, &ah) ==
          DRACUA_WINDOWS_OK);
    CHECK(ax == 200 && ay == 150 && aw == 800 && ah == 600);

    /* Negative DWM margins (extended wider than window) clamp to zero and never shrink target. */
    dracua_win_rect_t tight_win = {100, 100, 900, 700};
    dracua_win_rect_t wide_ext = {95, 98, 905, 704};
    CHECK(dracua_win_compensate_dwm_frame(&target, &tight_win, &wide_ext, 1, &ax, &ay, &aw,
                                          &ah) == DRACUA_WINDOWS_OK);
    CHECK(ax == 200 && ay == 150 && aw == 800 && ah == 600);

    /* Empty current rects fall back cleanly to zero margins rather than corrupting target. */
    dracua_win_rect_t empty_rc = {100, 100, 100, 100};
    CHECK(dracua_win_compensate_dwm_frame(&target, &empty_rc, &ext_rc, 1, &ax, &ay, &aw, &ah) ==
          DRACUA_WINDOWS_OK);
    CHECK(ax == 200 && ay == 150 && aw == 800 && ah == 600);

    /* Overflow, non-finite, empty, and null inputs are rejected cleanly with zero UB. */
    dracua_windows_frame_t huge_target = {2147483640.0, 0.0, 100.0, 100.0};
    CHECK(dracua_win_compensate_dwm_frame(&huge_target, &win_rc, &ext_rc, 1, &ax, &ay, &aw, &ah) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    dracua_windows_frame_t extreme_target = {1e18, 0.0, 100.0, 100.0};
    CHECK(dracua_win_compensate_dwm_frame(&extreme_target, &win_rc, &ext_rc, 1, &ax, &ay, &aw,
                                          &ah) == DRACUA_WINDOWS_ERR_INVALID_ARG);
    dracua_windows_frame_t nan_target = {NAN, 0.0, 800.0, 600.0};
    CHECK(dracua_win_compensate_dwm_frame(&nan_target, &win_rc, &ext_rc, 1, &ax, &ay, &aw, &ah) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    dracua_windows_frame_t zero_w = {0.0, 0.0, 0.0, 600.0};
    CHECK(dracua_win_compensate_dwm_frame(&zero_w, &win_rc, &ext_rc, 1, &ax, &ay, &aw, &ah) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_compensate_dwm_frame(&target, NULL, &ext_rc, 1, &ax, &ay, &aw, &ah) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_compensate_dwm_frame(NULL, &win_rc, &ext_rc, 1, &ax, &ay, &aw, &ah) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);

    /* Post-move extended-frame verification accepts exact and within-tolerance landings. */
    dracua_win_rect_t landed_exact = {200, 150, 1000, 750};
    CHECK(dracua_win_verify_window_frame(&target, &landed_exact, 2) == DRACUA_WINDOWS_OK);
    dracua_win_rect_t landed_tol = {202, 148, 1001, 749};
    CHECK(dracua_win_verify_window_frame(&target, &landed_tol, 2) == DRACUA_WINDOWS_OK);

    /* Shifted or clamped moves fail honestly with ERR_ACTION_FAILED. */
    dracua_win_rect_t shifted_x = {210, 150, 1010, 750};
    CHECK(dracua_win_verify_window_frame(&target, &shifted_x, 2) == DRACUA_WINDOWS_ERR_ACTION_FAILED);
    dracua_win_rect_t clamped_w = {200, 150, 950, 750};
    CHECK(dracua_win_verify_window_frame(&target, &clamped_w, 2) == DRACUA_WINDOWS_ERR_ACTION_FAILED);
    dracua_win_rect_t inverted = {200, 150, 100, 750};
    CHECK(dracua_win_verify_window_frame(&target, &inverted, 2) == DRACUA_WINDOWS_ERR_ACTION_FAILED);

    /* Negative-origin post-move verification and invalid argument checks. */
    dracua_win_rect_t neg_ok = {-1920, -500, -640, 220};
    CHECK(dracua_win_verify_window_frame(&target_neg, &neg_ok, 0) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_verify_window_frame(&target, &landed_exact, -1) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_verify_window_frame(&target, NULL, 2) == DRACUA_WINDOWS_ERR_INVALID_ARG);
}

static void test_w9_wgc_format_and_print_window_crop(void) {
    /* WGC pixel format guard accepts only 32-bit BGRA formats and rejects HDR / unknown. */
    CHECK(dracua_win_wgc_format_supported(DRACUA_WIN_DXGI_FORMAT_B8G8R8A8_UNORM) ==
          DRACUA_WINDOWS_OK);
    CHECK(dracua_win_wgc_format_supported(DRACUA_WIN_DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) ==
          DRACUA_WINDOWS_OK);
    CHECK(dracua_win_wgc_format_supported(DRACUA_WIN_DXGI_FORMAT_R16G16B16A16_FLOAT) ==
          DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE);
    CHECK(dracua_win_wgc_format_supported(DRACUA_WIN_DXGI_FORMAT_R10G10B10A2_UNORM) ==
          DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE);
    CHECK(dracua_win_wgc_format_supported(DRACUA_WIN_DXGI_FORMAT_R8G8B8A8_UNORM) ==
          DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE);
    CHECK(dracua_win_wgc_format_supported(DRACUA_WIN_DXGI_FORMAT_UNKNOWN) ==
          DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE);
    CHECK(dracua_win_wgc_format_supported(9999u) == DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE);

    /* PrintWindow crop geometry: standard shadow borders and negative-origin monitors. */
    dracua_win_crop_rect_t crop = {0, 0, 0, 0};
    dracua_win_rect_t win_rc = {93, 100, 907, 707};
    dracua_win_rect_t ext_rc = {100, 100, 900, 700};
    CHECK(dracua_win_compute_print_crop(&win_rc, &ext_rc, 1, &crop) == DRACUA_WINDOWS_OK);
    CHECK(crop.x == 7u && crop.y == 0u && crop.width == 800u && crop.height == 600u);

    dracua_win_rect_t neg_win = {-1927, -200, -1113, 407};
    dracua_win_rect_t neg_ext = {-1920, -200, -1120, 400};
    CHECK(dracua_win_compute_print_crop(&neg_win, &neg_ext, 1, &crop) == DRACUA_WINDOWS_OK);
    CHECK(crop.x == 7u && crop.y == 0u && crop.width == 800u && crop.height == 600u);

    /* Overhanging extended bounds clamp cleanly to window_rect. */
    dracua_win_rect_t small_win = {100, 100, 500, 400};
    dracua_win_rect_t over_ext = {90, 95, 510, 390};
    CHECK(dracua_win_compute_print_crop(&small_win, &over_ext, 1, &crop) == DRACUA_WINDOWS_OK);
    CHECK(crop.x == 0u && crop.y == 0u && crop.width == 400u && crop.height == 290u);

    /* Without extended bounds, full window dimensions are returned. */
    CHECK(dracua_win_compute_print_crop(&win_rc, NULL, 0, &crop) == DRACUA_WINDOWS_OK);
    CHECK(crop.x == 0u && crop.y == 0u && crop.width == 814u && crop.height == 607u);

    /* Empty, disjoint, null, and INT32-overflowing rects are rejected with zero UB. */
    dracua_win_rect_t empty_win = {100, 100, 100, 400};
    CHECK(dracua_win_compute_print_crop(&empty_win, &ext_rc, 1, &crop) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    dracua_win_rect_t disjoint_ext = {1000, 1000, 1200, 1200};
    CHECK(dracua_win_compute_print_crop(&win_rc, &disjoint_ext, 1, &crop) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    dracua_win_rect_t empty_ext = {200, 200, 200, 300};
    CHECK(dracua_win_compute_print_crop(&win_rc, &empty_ext, 1, &crop) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    dracua_win_rect_t overflow_win = {-2147483647, 0, 2147483647, 100};
    CHECK(dracua_win_compute_print_crop(&overflow_win, NULL, 0, &crop) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_compute_print_crop(NULL, &ext_rc, 1, &crop) == DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_compute_print_crop(&win_rc, &ext_rc, 1, NULL) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);

    /* BGRA pixel crop copies exact rows with padded source stride and enforces bounds. */
    uint8_t src[5 * 28];
    memset(src, 0, sizeof(src));
    for (uint32_t r = 0; r < 5u; r++) {
        for (uint32_t c = 0; c < 6u; c++) {
            uint8_t *px = src + r * 28u + c * 4u;
            px[0] = (uint8_t)(r * 16u + c);
            px[1] = (uint8_t)(r + 10u);
            px[2] = (uint8_t)(c + 20u);
            px[3] = 255u;
        }
    }
    dracua_win_crop_rect_t px_crop = {1u, 2u, 3u, 2u};
    uint8_t dst[24];
    memset(dst, 0xAA, sizeof(dst));
    size_t written = 0;

    /* Size query and short buffer leave destination untouched. */
    CHECK(dracua_win_crop_bgra(src, 6u, 5u, 28u, &px_crop, dst, 10u, &written) ==
          DRACUA_WINDOWS_ERR_BUFFER_TOO_SMALL);
    CHECK(written == 24u && dst[0] == 0xAA);

    /* Exact fit copies rows (2..3) x cols (1..3). */
    CHECK(dracua_win_crop_bgra(src, 6u, 5u, 28u, &px_crop, dst, sizeof(dst), &written) ==
          DRACUA_WINDOWS_OK);
    CHECK(written == 24u);
    CHECK(dst[0] == (uint8_t)(2u * 16u + 1u) && dst[1] == 12u && dst[2] == 21u && dst[3] == 255u);
    CHECK(dst[12] == (uint8_t)(3u * 16u + 1u) && dst[13] == 13u && dst[14] == 21u &&
          dst[15] == 255u);
    CHECK(dst[20] == (uint8_t)(3u * 16u + 3u) && dst[21] == 13u && dst[22] == 23u &&
          dst[23] == 255u);

    /* Out-of-bounds, wraparound, and short-stride arguments fail cleanly. */
    dracua_win_crop_rect_t oob_crop = {4u, 0u, 3u, 2u};
    CHECK(dracua_win_crop_bgra(src, 6u, 5u, 28u, &oob_crop, dst, sizeof(dst), &written) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    dracua_win_crop_rect_t wrap_crop = {0xFFFFFFFFu, 0u, 2u, 1u};
    CHECK(dracua_win_crop_bgra(src, 6u, 5u, 28u, &wrap_crop, dst, sizeof(dst), &written) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_crop_bgra(src, 6u, 5u, 20u, &px_crop, dst, sizeof(dst), &written) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_crop_bgra(NULL, 6u, 5u, 28u, &px_crop, dst, sizeof(dst), &written) ==
          DRACUA_WINDOWS_ERR_INVALID_ARG);
}

static void test_named_pipe_ipc_and_denylist_328(void) {
    uint8_t buf[320]; uint64_t len = 0;
    CHECK(dracua_win_pipe_build_name("Alice.Smith", DRACUA_WINDOWS_PIPE_CHANNEL_AGENT, buf, sizeof(buf), &len) == DRACUA_WINDOWS_OK && len == 33u && !memcmp(buf, "\\\\.\\pipe\\dracua-alice_smith-agent", 33u));
    CHECK(dracua_win_pipe_build_name("Alice.Smith", DRACUA_WINDOWS_PIPE_CHANNEL_HUMAN, buf, sizeof(buf), &len) == DRACUA_WINDOWS_OK && len == 33u && !memcmp(buf, "\\\\.\\pipe\\dracua-alice_smith-human", 33u));
    CHECK(dracua_win_pipe_build_name("...", DRACUA_WINDOWS_PIPE_CHANNEL_AGENT, buf, sizeof(buf), &len) == DRACUA_WINDOWS_ERR_INVALID_ARG && dracua_win_pipe_build_name("alice", 9u, buf, sizeof(buf), &len) == DRACUA_WINDOWS_ERR_INVALID_ARG);
    const char *ag = "\\\\.\\pipe\\dracua-alice-agent", *hu = "\\\\.\\pipe\\dracua-alice-human";
    CHECK(dracua_win_pipe_validate_name((const uint8_t *)ag, strlen(ag)) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_pipe_validate_name((const uint8_t *)"\\\\server\\pipe\\dracua-a", 22u) == DRACUA_WINDOWS_ERR_INVALID_ARG && dracua_win_pipe_validate_name((const uint8_t *)"\\\\.\\pipe\\dracua", 15u) == DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_pipe_validate_name((const uint8_t *)"\\\\.\\pipe\\dracua-a..b", 20u) == DRACUA_WINDOWS_ERR_INVALID_ARG && dracua_win_pipe_validate_name((const uint8_t *)"tcp://127.0.0.1:9222", 20u) == DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_pipe_human_name_for((const uint8_t *)ag, strlen(ag), buf, sizeof(buf), &len) == DRACUA_WINDOWS_OK && len == strlen(hu) && !memcmp(buf, hu, strlen(hu)) && dracua_win_pipe_human_name_for((const uint8_t *)hu, strlen(hu), buf, sizeof(buf), &len) == DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_pipe_validate_security_policy(DRACUA_WIN_PIPE_SDDL, DRACUA_WIN_PIPE_FLAG_REJECT_REMOTE, DRACUA_WIN_PIPE_OPEN_FIRST_INSTANCE, 1, 1) == DRACUA_WINDOWS_OK && dracua_win_pipe_validate_security_policy(DRACUA_WIN_PIPE_SDDL, DRACUA_WIN_PIPE_FLAG_REJECT_REMOTE, 0u, 0, 1) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_pipe_validate_security_policy("D:(A;;GA;;;WD)", DRACUA_WIN_PIPE_FLAG_REJECT_REMOTE, DRACUA_WIN_PIPE_OPEN_FIRST_INSTANCE, 1, 1) == DRACUA_WINDOWS_ERR_PERMISSION_MISSING && dracua_win_pipe_validate_security_policy(DRACUA_WIN_PIPE_SDDL, 0u, DRACUA_WIN_PIPE_OPEN_FIRST_INSTANCE, 1, 1) == DRACUA_WINDOWS_ERR_PERMISSION_MISSING);
    CHECK(dracua_win_pipe_validate_security_policy(DRACUA_WIN_PIPE_SDDL, DRACUA_WIN_PIPE_FLAG_REJECT_REMOTE, 0u, 1, 1) == DRACUA_WINDOWS_ERR_PERMISSION_MISSING && dracua_win_pipe_validate_security_policy(DRACUA_WIN_PIPE_SDDL, DRACUA_WIN_PIPE_FLAG_REJECT_REMOTE, 0u, 0, 0) == DRACUA_WINDOWS_ERR_PERMISSION_MISSING);
    dracua_win_mock_broker_t br; dracua_win_mock_pipe_init(&br);
    uint64_t ls = 0, ls2 = 0, cli = 0, srv = 0, n = 0;
    CHECK(dracua_win_mock_pipe_listen(&br, (const uint8_t *)ag, strlen(ag), 1001u, 1u, DRACUA_WIN_PIPE_SDDL, DRACUA_WIN_PIPE_FLAG_REJECT_REMOTE, DRACUA_WIN_PIPE_OPEN_FIRST_INSTANCE, &ls) == DRACUA_WINDOWS_OK && ls > 0);
    CHECK(dracua_win_mock_pipe_listen(&br, (const uint8_t *)ag, strlen(ag), 1001u, 1u, DRACUA_WIN_PIPE_SDDL, DRACUA_WIN_PIPE_FLAG_REJECT_REMOTE, DRACUA_WIN_PIPE_OPEN_FIRST_INSTANCE, &ls2) == DRACUA_WINDOWS_ERR_WIN_IPC_EXISTS);
    CHECK(dracua_win_mock_pipe_connect(&br, (const uint8_t *)ag, strlen(ag), 1001u, 1, &cli) == DRACUA_WINDOWS_ERR_PERMISSION_MISSING && dracua_win_mock_pipe_connect(&br, (const uint8_t *)ag, strlen(ag), 2002u, 0, &cli) == DRACUA_WINDOWS_ERR_PERMISSION_MISSING);
    CHECK(dracua_win_mock_pipe_accept(&br, ls, 1001u, &srv) == DRACUA_WINDOWS_ERR_WIN_IPC_TIMEOUT && dracua_win_mock_pipe_connect(&br, (const uint8_t *)ag, strlen(ag), 1001u, 0, &cli) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_mock_pipe_connect(&br, (const uint8_t *)ag, strlen(ag), 1001u, 0, &ls2) == DRACUA_WINDOWS_ERR_WIN_IPC_BUSY && dracua_win_mock_pipe_accept(&br, ls, 1001u, &srv) == DRACUA_WINDOWS_OK);
    const char *req = "{\"id\":1,\"method\":\"ping\"}\n", *rep = "{\"id\":1,\"ok\":true}\n";
    CHECK(dracua_win_mock_pipe_write(&br, cli, (const uint8_t *)req, strlen(req), &n) == DRACUA_WINDOWS_OK && n == strlen(req) && dracua_win_mock_pipe_read(&br, srv, buf, sizeof(buf), &n) == DRACUA_WINDOWS_OK && n == strlen(req) && !memcmp(buf, req, strlen(req)));
    CHECK(dracua_win_mock_pipe_read(&br, srv, buf, sizeof(buf), &n) == DRACUA_WINDOWS_ERR_WIN_IPC_TIMEOUT && dracua_win_mock_pipe_write(&br, srv, (const uint8_t *)rep, strlen(rep), &n) == DRACUA_WINDOWS_OK && n == strlen(rep));
    CHECK(dracua_win_mock_pipe_read(&br, cli, buf, sizeof(buf), &n) == DRACUA_WINDOWS_OK && n == strlen(rep) && !memcmp(buf, rep, strlen(rep)));
    CHECK(dracua_win_mock_pipe_close(&br, cli) == DRACUA_WINDOWS_OK && dracua_win_mock_pipe_read(&br, srv, buf, sizeof(buf), &n) == DRACUA_WINDOWS_OK && n == 0u);
    CHECK(dracua_win_mock_pipe_close(&br, srv) == DRACUA_WINDOWS_OK && dracua_win_mock_pipe_close(&br, srv) == DRACUA_WINDOWS_ERR_INVALID_ARG && dracua_win_mock_pipe_close(&br, ls) == DRACUA_WINDOWS_OK);
    CHECK(dracua_win_strip_verbatim_drive_prefix("\\\\?\\C:\\Users\\alice\\AppData\\Local", buf, sizeof(buf), &len) == DRACUA_WINDOWS_OK && len == 28u && !memcmp(buf, "C:\\Users\\alice\\AppData\\Local", 28u));
    CHECK(dracua_win_strip_verbatim_drive_prefix("\\\\?\\UNC\\srv\\share\\x", buf, sizeof(buf), &len) == DRACUA_WINDOWS_ERR_INVALID_ARG && dracua_win_strip_verbatim_drive_prefix("C:\\Users\\alice\\..\\evil", buf, sizeof(buf), &len) == DRACUA_WINDOWS_ERR_INVALID_ARG);
    CHECK(dracua_win_is_denied_app_spelling("\\\\?\\C:\\Users\\alice\\1password.exe.") == 1 && dracua_win_is_denied_app_spelling("C:\\Tools\\BITWAR~1.EXE") == 1 && dracua_win_is_denied_app_spelling("C:\\Windows\\System32\\Consent.exe ") == 1 && dracua_win_is_denied_app_spelling("C:\\Windows\\System32\\notepad.exe") == 0);
    CHECK(dracua_win_is_denied_profile_or_upload_path("\\\\?\\C:\\Users\\alice\\AppData\\Local\\Google\\Chrome.\\User Data.\\Default\\Cookies") == 1 && dracua_win_is_denied_profile_or_upload_path("C:\\Custom\\Google\\Chrome\\USERDA~1\\Default\\Cookies") == 1);
    CHECK(dracua_win_is_denied_profile_or_upload_path("C:\\Users\\alice\\AppData\\Roaming\\Mozilla\\Firefox\\Profiles\\abc\\logins.json") == 1 && dracua_win_is_denied_profile_or_upload_path("C:\\Users\\alice\\APPDAT~1\\Roaming\\MOZILL~1\\FIREFO~1\\key4.db") == 1);
    CHECK(dracua_win_is_denied_profile_or_upload_path("C:\\Users\\alice\\AppData\\Roaming\\Microsoft\\Credentials\\blob") == 1 && dracua_win_is_denied_profile_or_upload_path("C:\\Users\\alice\\Documents\\report.pdf") == 0 && dracua_win_is_denied_profile_or_upload_path("C:\\Users\\alice\\AppData\\Local\\dracua\\profiles\\work") == 0);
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
    test_w5_element_fingerprint_and_readonly();
    test_w6_hwnd_owner_validation();
    test_w7_dwm_border_compensation_and_verification();
    test_w9_wgc_format_and_print_window_crop();
    test_named_pipe_ipc_and_denylist_328();
    printf("%d shim checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
