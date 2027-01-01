/*
 * Non-Apple fail-closed C11 stubs for the 15 dracua_macos_* ABI symbols.
 *
 * Linked on Linux and Windows so every workspace package builds and links cleanly
 * across operating systems. dracua_macos_abi_version reports DRACUA_MACOS_ABI_VERSION
 * without reading OS state; every other entrypoint zeroes caller output pointers and
 * returns DRACUA_MACOS_ERR_UNSUPPORTED (-14).
 */
#include "dracua_macos_abi.h"

#ifndef __APPLE__

#include <string.h>

int32_t dracua_macos_abi_version(void) { return DRACUA_MACOS_ABI_VERSION; }

int32_t dracua_macos_doctor_probe(dracua_macos_doctor_t *out, uint8_t *bundle_buf,
                                  size_t bundle_cap, uint64_t *bundle_len) {
    (void)bundle_buf;
    (void)bundle_cap;
    if (out) memset(out, 0, sizeof(*out));
    if (bundle_len) *bundle_len = 0;
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_list_displays(dracua_macos_display_t *out, size_t cap, uint64_t *out_count) {
    (void)out;
    (void)cap;
    if (out_count) *out_count = 0;
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_list_windows_json(uint32_t include_offscreen, uint8_t *json_buf,
                                       size_t json_cap, uint64_t *bytes_written) {
    (void)include_offscreen;
    (void)json_buf;
    (void)json_cap;
    if (bytes_written) *bytes_written = 0;
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_find_window_json(uint64_t window_id, uint8_t *json_buf, size_t json_cap,
                                      uint64_t *bytes_written) {
    (void)window_id;
    (void)json_buf;
    (void)json_cap;
    if (bytes_written) *bytes_written = 0;
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_frontmost_pid(int32_t *out_pid) {
    if (out_pid) *out_pid = 0;
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_ax_snapshot_json(const dracua_macos_ax_req_t *req,
                                      dracua_macos_ax_stats_t *stats, uint8_t *json_buf,
                                      size_t json_cap) {
    (void)req;
    (void)json_buf;
    (void)json_cap;
    if (stats) memset(stats, 0, sizeof(*stats));
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_ax_perform(int32_t pid, uint64_t window_id, const uint8_t *action_utf8,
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
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_bg_event(int32_t pid, uint64_t window_id, uint32_t kind, double local_x,
                              double local_y, double extra_x, double extra_y, uint32_t button,
                              uint32_t click_count, uint32_t modifiers, const uint8_t *text_utf8,
                              size_t text_len) {
    (void)pid;
    (void)window_id;
    (void)kind;
    (void)local_x;
    (void)local_y;
    (void)extra_x;
    (void)extra_y;
    (void)button;
    (void)click_count;
    (void)modifiers;
    (void)text_utf8;
    (void)text_len;
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_fg_event(int32_t pid, uint64_t window_id, uint32_t kind, double local_x,
                              double local_y, double extra_x, double extra_y, uint32_t button,
                              uint32_t click_count, uint32_t modifiers, const uint8_t *text_utf8,
                              size_t text_len) {
    (void)pid;
    (void)window_id;
    (void)kind;
    (void)local_x;
    (void)local_y;
    (void)extra_x;
    (void)extra_y;
    (void)button;
    (void)click_count;
    (void)modifiers;
    (void)text_utf8;
    (void)text_len;
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_set_window_frame(int32_t pid, uint64_t window_id, double x, double y,
                                      double width, double height) {
    (void)pid;
    (void)window_id;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_focus_window(int32_t pid, uint64_t window_id) {
    (void)pid;
    (void)window_id;
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_human_events(uint64_t window_id, uint64_t *out_count) {
    (void)window_id;
    if (out_count) *out_count = 0;
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_capture_window_jpeg(uint64_t window_id, uint32_t max_edge, uint32_t quality,
                                         uint32_t timeout_ms, dracua_macos_capture_meta_t *meta,
                                         uint8_t *jpeg_buf, size_t jpeg_cap) {
    (void)window_id;
    (void)max_edge;
    (void)quality;
    (void)timeout_ms;
    (void)jpeg_buf;
    (void)jpeg_cap;
    if (meta) memset(meta, 0, sizeof(*meta));
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

int32_t dracua_macos_ocr_window(uint64_t window_id, uint32_t max_edge, uint32_t max_boxes,
                                uint32_t timeout_ms, uint8_t *json_buf, size_t json_cap,
                                uint64_t *bytes_written) {
    (void)window_id;
    (void)max_edge;
    (void)max_boxes;
    (void)timeout_ms;
    (void)json_buf;
    (void)json_cap;
    if (bytes_written) *bytes_written = 0;
    return DRACUA_MACOS_ERR_UNSUPPORTED;
}

#endif /* !__APPLE__ */
