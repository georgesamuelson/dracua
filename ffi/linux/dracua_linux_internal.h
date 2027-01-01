/*
 * Internal declarations shared between dracua_linux_core.c and dracua_linux_posix.c.
 *
 * Not part of the public ABI. On non-Linux hosts (macOS verification builds), helper
 * definitions compile as static inside dracua_linux_core.c so nm -gU on core.o reports
 * only the 14 public ABI entrypoints. On Linux, they compile with hidden visibility so
 * dracua_linux_posix.c links cleanly without exporting them.
 */
#ifndef DRACUA_LINUX_INTERNAL_H
#define DRACUA_LINUX_INTERNAL_H

#include "dracua_linux_abi.h"

#ifdef __linux__
#define DRACUA_LINUX_INTERNAL __attribute__((visibility("hidden")))
#define DRACUA_LINUX_EXPORT __attribute__((visibility("default")))
#else
#if defined(__GNUC__) || defined(__clang__)
#define DRACUA_LINUX_INTERNAL static __attribute__((unused))
#else
#define DRACUA_LINUX_INTERNAL static
#endif
#define DRACUA_LINUX_EXPORT
#endif

#define DRACUA_LINUX_JSON_SAFE_MASK 0x1FFFFFFFFFFFFFULL /* 2^53 - 1 */
#define DRACUA_LINUX_DEFAULT_NODE_BUDGET 400u
#define DRACUA_LINUX_DEFAULT_DEPTH_BUDGET 32u
#define DRACUA_LINUX_DEFAULT_TIME_BUDGET_MS 500u
#define DRACUA_LINUX_GTK3_CHUNK_MIN 4u
#define DRACUA_LINUX_GTK3_CHUNK_MAX 8u
#define DRACUA_LINUX_ID_TABLE_CAP 4096u
#define DRACUA_LINUX_MODIFIER_MASK \
    (DRACUA_LINUX_MODIFIER_SUPER | DRACUA_LINUX_MODIFIER_SHIFT | \
     DRACUA_LINUX_MODIFIER_ALT | DRACUA_LINUX_MODIFIER_CONTROL)

typedef struct dracua_linux_session_caps {
    int32_t session_kind;
    int32_t portal_grant_required;
    int32_t atspi_supported;
    int32_t x11_windowing_supported;
    int32_t isolated_headless;
    int32_t global_coords_available;
} dracua_linux_session_caps_t;

typedef struct dracua_linux_budget {
    uint32_t node_budget;
    uint32_t depth_budget;
    uint32_t time_budget_ms;
    uint32_t chunk_size;
    uint32_t nodes_visited;
    uint32_t nodes_pending;
    uint32_t truncated;
    uint32_t truncation_reason;
} dracua_linux_budget_t;

typedef struct dracua_linux_restore_meta {
    int32_t valid;
    int32_t has_token;
    uint32_t persist_mode;
    uint32_t byte_len;
    char redacted_label[32]; /* always "[redacted-portal-token]" or "" */
} dracua_linux_restore_meta_t;

typedef struct dracua_linux_portal_lifecycle {
    uint64_t active_handle;
    uint64_t next_handle;
    dracua_linux_portal_state_t state;
    dracua_linux_restore_meta_t restore_meta;
} dracua_linux_portal_lifecycle_t;

typedef struct dracua_linux_id_entry {
    uint64_t key_hash;
    uint64_t element_id;
    uint64_t parent_id;
    uint64_t last_used;
    uint32_t role_id;
    uint32_t generation;
    int32_t active;
} dracua_linux_id_entry_t;

typedef struct dracua_linux_id_table {
    uint64_t next_id;
    uint64_t use_clock;
    uint32_t count;
    dracua_linux_id_entry_t entries[DRACUA_LINUX_ID_TABLE_CAP];
} dracua_linux_id_table_t;

/* Compile-time layout parity checks across all shared @repr(C) structs. */
_Static_assert(sizeof(dracua_linux_doctor_t) == 32, "dracua_linux_doctor_t must be 32 bytes");
_Static_assert(sizeof(dracua_linux_display_t) == 64, "dracua_linux_display_t must be 64 bytes");
_Static_assert(sizeof(dracua_linux_ax_req_t) == 24, "dracua_linux_ax_req_t must be 24 bytes");
_Static_assert(sizeof(dracua_linux_ax_stats_t) == 24, "dracua_linux_ax_stats_t must be 24 bytes");
_Static_assert(sizeof(dracua_linux_event_t) == 48, "dracua_linux_event_t must be 48 bytes");
_Static_assert(sizeof(dracua_linux_frame_t) == 48, "dracua_linux_frame_t must be 48 bytes");
_Static_assert(sizeof(dracua_linux_capture_t) == 40, "dracua_linux_capture_t must be 40 bytes");
_Static_assert(sizeof(dracua_linux_portal_state_t) == 32, "dracua_linux_portal_state_t must be 32 bytes");

#ifdef __linux__
/* Cross-TU internal prototypes for Linux builds (dracua_linux_core.c -> dracua_linux_posix.c). */
DRACUA_LINUX_INTERNAL int32_t dracua_linux_classify_session(const char *wayland_display,
                                                            const char *x11_display,
                                                            const char *xdg_session_type,
                                                            int32_t is_xvfb);
DRACUA_LINUX_INTERNAL dracua_linux_session_caps_t dracua_linux_session_capabilities(
    int32_t session_kind);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_should_redact_node(uint32_t role_id,
                                                              uint32_t state_bits,
                                                              const char *name,
                                                              int32_t within_sensitive);
DRACUA_LINUX_INTERNAL void dracua_linux_budget_init(dracua_linux_budget_t *b,
                                                    const dracua_linux_ax_req_t *req,
                                                    uint32_t chunk_size);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_budget_try_visit(dracua_linux_budget_t *b,
                                                            uint32_t depth,
                                                            uint32_t elapsed_ms);
DRACUA_LINUX_INTERNAL uint32_t dracua_linux_gtk3_chunk_count(uint32_t remaining_children,
                                                             uint32_t requested_chunk);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_portal_check_grant(
    const dracua_linux_portal_state_t *state, int32_t needs_input, int32_t needs_capture);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_validate_restore_token_meta(
    const uint8_t *raw_token, size_t raw_len, uint32_t persist_mode,
    dracua_linux_restore_meta_t *out_meta);
DRACUA_LINUX_INTERNAL void dracua_linux_portal_lifecycle_init(dracua_linux_portal_lifecycle_t *lc,
                                                              int32_t session_kind);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_portal_lifecycle_activate(
    dracua_linux_portal_lifecycle_t *lc, int32_t remote_desktop, int32_t screencast,
    int32_t eis_connected, const dracua_linux_restore_meta_t *restore_meta,
    uint64_t *out_handle);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_portal_lifecycle_close(
    dracua_linux_portal_lifecycle_t *lc, uint64_t handle);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_select_input_route(
    int32_t session_kind, int32_t background_only, int32_t has_atspi_action,
    int32_t has_foreground_grant, const dracua_linux_portal_state_t *portal,
    int32_t *out_route);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_parse_drag_target(const uint8_t *text_utf8,
                                                             size_t text_len, double *out_x,
                                                             double *out_y);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_parse_scroll_secondary(const uint8_t *text_utf8,
                                                                  size_t text_len,
                                                                  uint32_t primary_button,
                                                                  uint32_t *out_button,
                                                                  uint32_t *out_notches);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_validate_event(const dracua_linux_event_t *event,
                                                          const uint8_t *text_utf8,
                                                          size_t text_len);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_validate_frame(const dracua_linux_frame_t *frame);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_check_human_monitor(int32_t monitor_active);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_validate_display_context(
    const uint8_t *display_utf8, size_t display_len, const uint8_t *xauthority_utf8,
    size_t xauthority_len, int32_t is_xvfb);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_validate_ax_req(const dracua_linux_ax_req_t *req);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_copy_out(const uint8_t *src, size_t src_len,
                                                    uint8_t *dst, size_t dst_cap,
                                                    uint64_t *out_len);
DRACUA_LINUX_INTERNAL void dracua_linux_id_table_init(dracua_linux_id_table_t *tbl);
DRACUA_LINUX_INTERNAL uint64_t dracua_linux_id_table_intern(dracua_linux_id_table_t *tbl,
                                                            const char *bus_name,
                                                            const char *object_path,
                                                            uint32_t generation,
                                                            uint32_t role_id,
                                                            uint64_t parent_id);
DRACUA_LINUX_INTERNAL uint64_t dracua_linux_id_table_intern_lru(dracua_linux_id_table_t *tbl,
                                                                const char *bus_name,
                                                                const char *object_path,
                                                                uint32_t generation,
                                                                uint32_t role_id,
                                                                uint64_t parent_id,
                                                                uint64_t *out_evicted_id);
DRACUA_LINUX_INTERNAL int32_t dracua_linux_id_table_revalidate(const dracua_linux_id_table_t *tbl,
                                                               uint64_t element_id,
                                                               uint32_t expected_role_id,
                                                               uint64_t expected_parent_id);
DRACUA_LINUX_INTERNAL void dracua_linux_id_table_retire(dracua_linux_id_table_t *tbl,
                                                        uint64_t element_id);
#endif /* __linux__ */

#endif /* DRACUA_LINUX_INTERNAL_H */
