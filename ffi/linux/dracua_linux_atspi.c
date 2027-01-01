/*
 * dracua Linux AT-SPI2 accessibility backend.
 *
 * Uses only runtime-loaded libdbus-1.so.3 function pointers from dracua_linux_posix.c
 * (zero direct link dependency, zero auto-start/activation on discovery).
 *
 * Supports:
 * - Non-activating org.a11y.Bus discovery (AT_SPI_BUS_ADDRESS or NameHasOwner + GetAddress)
 * - Wayland accessible frame enumeration for dracua_linux_list_windows_json
 * - Cache.GetItems() batch snapshot (skipped for Chromium/Electron) with both a(so) and ii layouts
 * - Chunked BFS fallback (4..8 children/chunk) bounded by monotonic remaining-budget deadlines
 * - Strict password/secret redaction (ROLE_PASSWORD_TEXT 40, GetAttributes, sensitive names,
 *   and sensitive ancestor inheritance; never triggers from ATSPI_STATE_SENSITIVE)
 * - Live role + parent revalidation before Action.DoAction / EditableText.SetTextContents
 */
#if defined(__linux__) && !defined(_GNU_SOURCE) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "dracua_linux_runtime.h"

#if defined(__linux__) || defined(DRACUA_LINUX_TEST_POSIX_MOCK)

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef DRACUA_LINUX_TEST_POSIX_MOCK
#define getenv dracua_mock_getenv
#endif

#define DRACUA_ATSPI_IFACE_ACCESSIBLE "org.a11y.atspi.Accessible"
#define DRACUA_ATSPI_IFACE_APPLICATION "org.a11y.atspi.Application"
#define DRACUA_ATSPI_IFACE_ACTION "org.a11y.atspi.Action"
#define DRACUA_ATSPI_IFACE_CACHE "org.a11y.atspi.Cache"
#define DRACUA_ATSPI_IFACE_COMPONENT "org.a11y.atspi.Component"
#define DRACUA_ATSPI_IFACE_EDITABLE_TEXT "org.a11y.atspi.EditableText"
#define DRACUA_ATSPI_IFACE_TEXT "org.a11y.atspi.Text"
#define DRACUA_ATSPI_ROOT_PATH "/org/a11y/atspi/accessible/root"
#define DRACUA_ATSPI_CACHE_PATH "/org/a11y/atspi/cache"
#define DRACUA_ATSPI_BUS_REGISTRY "org.a11y.atspi.Registry"

/* GNOME atspi-constants.h AtspiStateType bit positions. */
#define DRACUA_ATSPI_STATE_CHECKED (1u << 4)
#define DRACUA_ATSPI_STATE_ENABLED (1u << 8)
#define DRACUA_ATSPI_STATE_EXPANDED (1u << 10)
#define DRACUA_ATSPI_STATE_FOCUSED (1u << 12)
#define DRACUA_ATSPI_STATE_PRESSED (1u << 20)
#define DRACUA_ATSPI_STATE_SELECTED (1u << 23)
/* Word 1 bit 0 == AT-SPI2 state 32 (ATSPI_STATE_INDETERMINATE). */
#define DRACUA_ATSPI_STATE1_INDETERMINATE (1u << 0)

/* GNOME atspi-constants.h AtspiRole enum values. */
#define DRACUA_ATSPI_ROLE_ALERT 2u
#define DRACUA_ATSPI_ROLE_DIALOG 16u
#define DRACUA_ATSPI_ROLE_FRAME 23u
#define DRACUA_ATSPI_ROLE_PASSWORD_TEXT 40u
#define DRACUA_ATSPI_ROLE_WINDOW 69u

#define DRACUA_ATSPI_DEFAULT_TIMEOUT_MS 250
#define DRACUA_ATSPI_MIN_TIMEOUT_MS 20
#define DRACUA_ATSPI_TEXT_CAP 256
#define DRACUA_ATSPI_WL_FRAME_CAP 128u
#define DRACUA_ATSPI_MAX_ACTIONS 16u
#define DRACUA_ATSPI_MAX_CHILDREN 256u
#define DRACUA_ATSPI_CACHE_CAP 4096u
#define DRACUA_ATSPI_BUS_LEN 96u
#define DRACUA_ATSPI_PATH_LEN 192u

typedef struct dracua_atspi_meta {
    int32_t active;
    uint64_t element_id;
    uint64_t parent_id;
    uint64_t window_id;
    int32_t pid;
    uint32_t role_id;
    int32_t sensitive;
    char bus_name[DRACUA_ATSPI_BUS_LEN];
    char object_path[DRACUA_ATSPI_PATH_LEN];
    char parent_path[DRACUA_ATSPI_PATH_LEN];
} dracua_atspi_meta_t;

typedef struct dracua_atspi_wl_frame {
    uint64_t window_id;
    int32_t pid;
    char bus_name[DRACUA_ATSPI_BUS_LEN];
    char object_path[DRACUA_ATSPI_PATH_LEN];
} dracua_atspi_wl_frame_t;

typedef struct dracua_atspi_ref {
    char bus_name[DRACUA_ATSPI_BUS_LEN];
    char object_path[DRACUA_ATSPI_PATH_LEN];
} dracua_atspi_ref_t;

typedef enum dracua_atspi_children_mode {
    DRACUA_ATSPI_CHILDREN_EXPLICIT_LIST = 0,      /* legacy a(so) layout, still used by Qt */
    DRACUA_ATSPI_CHILDREN_COUNTED_BY_PARENT = 1,  /* current GTK/ATK ii layout with child_count >= 0 */
    DRACUA_ATSPI_CHILDREN_UNCACHED_LIVE = 2       /* current GTK/ATK ii layout with child_count < 0 (e.g. -1 for MANAGES_DESCENDANTS, GTK menus, or defunct objects) */
} dracua_atspi_children_mode_t;

typedef struct dracua_atspi_cache_item {
    dracua_atspi_ref_t self;
    dracua_atspi_ref_t parent;
    dracua_atspi_ref_t *children;
    size_t child_count;
    size_t child_omitted;
    dracua_atspi_children_mode_t children_mode;
    int32_t expected_child_count;
    char name[192];
    char description[192];
    uint32_t role_id;
    uint32_t state0;
    uint32_t state1;
    uint32_t ifaces;
} dracua_atspi_cache_item_t;

#define DRACUA_IFACE_ACTION (1u << 0)
#define DRACUA_IFACE_COMPONENT (1u << 1)
#define DRACUA_IFACE_TEXT (1u << 2)
#define DRACUA_IFACE_EDITABLE_TEXT (1u << 3)
#define DRACUA_IFACE_VALUE (1u << 4)

static dracua_atspi_meta_t *g_atspi_meta = NULL;
static dracua_atspi_wl_frame_t g_wl_frames[DRACUA_ATSPI_WL_FRAME_CAP];
static size_t g_wl_frame_count = 0u;
static uint32_t g_atspi_generation = 1u;

static void dracua_atspi_ensure_meta_locked(void) {
    if (g_atspi_meta == NULL) {
        g_atspi_meta =
            (dracua_atspi_meta_t *)calloc(DRACUA_LINUX_ID_TABLE_CAP, sizeof(dracua_atspi_meta_t));
    }
}

DRACUA_LINUX_RUNTIME_INTERNAL void dracua_atspi_reset_cache(void) {
    pthread_mutex_lock(&g_state_mu);
    if (g_atspi_meta != NULL) {
        memset(g_atspi_meta, 0, DRACUA_LINUX_ID_TABLE_CAP * sizeof(dracua_atspi_meta_t));
    }
    memset(g_wl_frames, 0, sizeof(g_wl_frames));
    g_wl_frame_count = 0u;
    g_atspi_generation = 1u;
    pthread_mutex_unlock(&g_state_mu);
}

static void dracua_copy_cstr(char *dst, size_t cap, const char *src) {
    if (cap == 0u) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1u;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int dracua_atspi_eq_ci(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return 0;
    }
    while (*a != '\0' && *b != '\0') {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca + ('a' - 'A'));
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb + ('a' - 'A'));
        }
        if (ca != cb) {
            return 0;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int dracua_ascii_contains_ci_atspi(const char *haystack, const char *needle) {
    if (haystack == NULL || needle == NULL || needle[0] == '\0') {
        return 0;
    }
    for (const char *h = haystack; *h != '\0'; h++) {
        const char *p = h;
        const char *q = needle;
        while (*p != '\0' && *q != '\0') {
            char a = *p;
            char b = *q;
            if (a >= 'A' && a <= 'Z') {
                a = (char)(a + ('a' - 'A'));
            }
            if (b >= 'A' && b <= 'Z') {
                b = (char)(b + ('a' - 'A'));
            }
            if (a != b) {
                break;
            }
            p++;
            q++;
        }
        if (*q == '\0') {
            return 1;
        }
    }
    return 0;
}

static uint64_t dracua_fnv1a_pair(const char *a, const char *b) {
    uint64_t h = 1469598103934665603ULL;
    const char *parts[2] = {a ? a : "", b ? b : ""};
    for (int p = 0; p < 2; p++) {
        for (const unsigned char *s = (const unsigned char *)parts[p]; *s != '\0'; s++) {
            h ^= (uint64_t)(*s);
            h *= 1099511628211ULL;
        }
        h ^= 0xFFu;
        h *= 1099511628211ULL;
    }
    h &= DRACUA_LINUX_JSON_SAFE_MASK;
    return (h == 0u) ? 1u : h;
}

static const char *dracua_atspi_role_name(uint32_t role_id) {
    switch (role_id) {
        case 2u: return "alert";
        case 7u: return "check_box";
        case 8u: return "check_menu_item";
        case 11u: return "combo_box";
        case 16u: return "dialog";
        case 20u: return "filler";
        case 23u: return "frame";
        case 27u: return "image";
        case 29u: return "label";
        case 31u: return "list";
        case 32u: return "list_item";
        case 33u: return "menu";
        case 34u: return "menu_bar";
        case 35u: return "menu_item";
        case 37u: return "page_tab";
        case 38u: return "page_tab_list";
        case 39u: return "panel";
        case 40u: return "password_text";
        case 41u: return "popup_menu";
        case 43u: return "push_button";
        case 44u: return "radio_button";
        case 45u: return "radio_menu_item";
        case 48u: return "scroll_bar";
        case 49u: return "scroll_pane";
        case 51u: return "slider";
        case 52u: return "spin_button";
        case 53u: return "split_pane";
        case 55u: return "table";
        case 56u: return "table_cell";
        case 61u: return "text";
        case 62u: return "toggle_button";
        case 63u: return "tool_bar";
        case 65u: return "tree";
        case 66u: return "tree_table";
        case 69u: return "window";
        case 75u: return "application";
        case 79u: return "entry";
        case 83u: return "heading";
        case 88u: return "link";
        case 90u: return "table_row";
        case 91u: return "tree_item";
        case 95u: return "document_web";
        case 98u: return "list_box";
        case 99u: return "grouping";
        case 130u: return "switch";
        default: return "unknown";
    }
}

static int dracua_atspi_is_frame_role(uint32_t role_id) {
    return role_id == DRACUA_ATSPI_ROLE_FRAME || role_id == DRACUA_ATSPI_ROLE_DIALOG ||
           role_id == DRACUA_ATSPI_ROLE_WINDOW || role_id == DRACUA_ATSPI_ROLE_ALERT;
}

static int dracua_remaining_timeout_ms(int64_t deadline_ms) {
    if (deadline_ms <= 0) {
        return DRACUA_ATSPI_DEFAULT_TIMEOUT_MS;
    }
    int64_t now = dracua_mono_ms();
    if (now < 0) {
        return DRACUA_ATSPI_DEFAULT_TIMEOUT_MS;
    }
    if (now >= deadline_ms) {
        return 0;
    }
    int64_t rem = deadline_ms - now;
    if (rem > DRACUA_ATSPI_DEFAULT_TIMEOUT_MS) {
        rem = DRACUA_ATSPI_DEFAULT_TIMEOUT_MS;
    }
    if (rem < DRACUA_ATSPI_MIN_TIMEOUT_MS) {
        rem = DRACUA_ATSPI_MIN_TIMEOUT_MS;
    }
    return (int)rem;
}

/* ---------------------------------------------------------------- D-Bus call helpers */

static int dracua_dbus_valid_object_path(const char *path) {
    if (path == NULL || path[0] != '/') {
        return 0;
    }
    if (path[1] == '\0') {
        return 1;
    }
    size_t len = 0u;
    int prev_slash = 1;
    for (const char *p = path + 1; *p != '\0'; p++) {
        unsigned char c = (unsigned char)*p;
        if (++len >= DRACUA_ATSPI_PATH_LEN) {
            return 0;
        }
        if (c == '/') {
            if (prev_slash) {
                return 0;
            }
            prev_slash = 1;
        } else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                   c == '_') {
            prev_slash = 0;
        } else {
            return 0;
        }
    }
    return !prev_slash;
}

static int dracua_dbus_valid_bus_name(const char *name) {
    if (name == NULL || name[0] == '\0') {
        return 0;
    }
    int is_unique = (name[0] == ':');
    const char *p = is_unique ? (name + 1) : name;
    if (*p == '\0') {
        return 0;
    }
    size_t len = is_unique ? 1u : 0u;
    size_t elems = 0u;
    size_t elem_len = 0u;
    while (*p != '\0') {
        unsigned char c = (unsigned char)*p;
        if (++len > 255u) {
            return 0;
        }
        if (c == '.') {
            if (elem_len == 0u) {
                return 0;
            }
            elems++;
            elem_len = 0u;
        } else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                   c == '_' || c == '-') {
            if (elem_len == 0u && !is_unique && (c >= '0' && c <= '9')) {
                return 0;
            }
            elem_len++;
        } else {
            return 0;
        }
        p++;
    }
    if (elem_len == 0u) {
        return 0;
    }
    elems++;
    return (elems >= 2u);
}

static DBusMessage *dracua_dbus_call(DBusConnection *conn, const char *dest, const char *path,
                                     const char *iface, const char *method, int timeout_ms) {
    if (!g_dbus.loaded || conn == NULL || timeout_ms <= 0 || iface == NULL || method == NULL ||
        !dracua_dbus_valid_bus_name(dest) || !dracua_dbus_valid_object_path(path)) {
        return NULL;
    }
    DBusMessage *msg = g_dbus.message_new_method_call(dest, path, iface, method);
    if (msg == NULL) {
        return NULL;
    }
    g_dbus.message_set_auto_start(msg, 0);
    DBusError err;
    g_dbus.error_init(&err);
    DBusMessage *reply =
        g_dbus.connection_send_with_reply_and_block(conn, msg, timeout_ms, &err);
    g_dbus.message_unref(msg);
    if (reply == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        if (reply != NULL) {
            g_dbus.message_unref(reply);
        }
        return NULL;
    }
    if (g_dbus.message_get_type != NULL &&
        g_dbus.message_get_type(reply) == DRACUA_DBUS_MESSAGE_TYPE_ERROR) {
        g_dbus.message_unref(reply);
        return NULL;
    }
    return reply;
}

static DBusMessage *dracua_dbus_get_prop(DBusConnection *conn, const char *dest, const char *path,
                                         const char *iface, const char *prop, int timeout_ms) {
    if (!g_dbus.loaded || conn == NULL || timeout_ms <= 0 || iface == NULL || prop == NULL ||
        !dracua_dbus_valid_bus_name(dest) || !dracua_dbus_valid_object_path(path)) {
        return NULL;
    }
    DBusMessage *msg =
        g_dbus.message_new_method_call(dest, path, "org.freedesktop.DBus.Properties", "Get");
    if (msg == NULL) {
        return NULL;
    }
    g_dbus.message_set_auto_start(msg, 0);
    if (!g_dbus.message_append_args(msg, DRACUA_DBUS_TYPE_STRING, &iface, DRACUA_DBUS_TYPE_STRING,
                                    &prop, DRACUA_DBUS_TYPE_INVALID)) {
        g_dbus.message_unref(msg);
        return NULL;
    }
    DBusError err;
    g_dbus.error_init(&err);
    DBusMessage *reply =
        g_dbus.connection_send_with_reply_and_block(conn, msg, timeout_ms, &err);
    g_dbus.message_unref(msg);
    if (reply == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        if (reply != NULL) {
            g_dbus.message_unref(reply);
        }
        return NULL;
    }
    if (g_dbus.message_get_type != NULL &&
        g_dbus.message_get_type(reply) == DRACUA_DBUS_MESSAGE_TYPE_ERROR) {
        g_dbus.message_unref(reply);
        return NULL;
    }
    return reply;
}

static int dracua_read_ref_from_iter(DBusMessageIter *it, dracua_atspi_ref_t *out) {
    memset(out, 0, sizeof(*out));
    if (g_dbus.message_iter_get_arg_type(it) != DRACUA_DBUS_TYPE_STRUCT) {
        return 0;
    }
    DBusMessageIter st;
    g_dbus.message_iter_recurse(it, &st);
    if (g_dbus.message_iter_get_arg_type(&st) != DRACUA_DBUS_TYPE_STRING) {
        return 0;
    }
    const char *bus = NULL;
    g_dbus.message_iter_get_basic(&st, &bus);
    if (!g_dbus.message_iter_next(&st)) {
        return 0;
    }
    int ptype = g_dbus.message_iter_get_arg_type(&st);
    if (ptype != DRACUA_DBUS_TYPE_OBJECT_PATH && ptype != DRACUA_DBUS_TYPE_STRING) {
        return 0;
    }
    const char *path = NULL;
    g_dbus.message_iter_get_basic(&st, &path);
    if (bus != NULL && bus[0] != '\0' && !dracua_dbus_valid_bus_name(bus)) {
        return 0;
    }
    if (!dracua_dbus_valid_object_path(path)) {
        return 0;
    }
    if (bus != NULL && strlen(bus) >= sizeof(out->bus_name)) {
        return 0;
    }
    if (strlen(path) >= sizeof(out->object_path)) {
        return 0;
    }
    dracua_copy_cstr(out->bus_name, sizeof(out->bus_name), bus);
    dracua_copy_cstr(out->object_path, sizeof(out->object_path), path);
    return (out->object_path[0] != '\0');
}

static int dracua_atspi_get_str_prop(DBusConnection *conn, const char *bus, const char *path,
                                     const char *iface, const char *prop, char *out, size_t cap,
                                     int timeout_ms) {
    out[0] = '\0';
    DBusMessage *reply = dracua_dbus_get_prop(conn, bus, path, iface, prop, timeout_ms);
    if (reply == NULL) {
        return 0;
    }
    int ok = 0;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it)) {
        DBusMessageIter *val = &it;
        DBusMessageIter sub;
        if (g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_VARIANT) {
            g_dbus.message_iter_recurse(&it, &sub);
            val = &sub;
        }
        if (g_dbus.message_iter_get_arg_type(val) == DRACUA_DBUS_TYPE_STRING) {
            const char *s = NULL;
            g_dbus.message_iter_get_basic(val, &s);
            if (s != NULL) {
                dracua_copy_cstr(out, cap, s);
                ok = 1;
            }
        }
    }
    g_dbus.message_unref(reply);
    return ok;
}

static int dracua_atspi_get_parent(DBusConnection *conn, const char *bus, const char *path,
                                   dracua_atspi_ref_t *out, int timeout_ms) {
    memset(out, 0, sizeof(*out));
    DBusMessage *reply =
        dracua_dbus_get_prop(conn, bus, path, DRACUA_ATSPI_IFACE_ACCESSIBLE, "Parent", timeout_ms);
    if (reply == NULL) {
        return 0;
    }
    int ok = 0;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it)) {
        DBusMessageIter *val = &it;
        DBusMessageIter sub;
        if (g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_VARIANT) {
            g_dbus.message_iter_recurse(&it, &sub);
            val = &sub;
        }
        ok = dracua_read_ref_from_iter(val, out);
    }
    g_dbus.message_unref(reply);
    return ok;
}

static int dracua_atspi_get_role(DBusConnection *conn, const char *bus, const char *path,
                                 uint32_t *out_role, int timeout_ms) {
    *out_role = 0u;
    DBusMessage *reply =
        dracua_dbus_call(conn, bus, path, DRACUA_ATSPI_IFACE_ACCESSIBLE, "GetRole", timeout_ms);
    if (reply == NULL) {
        return 0;
    }
    int ok = 0;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) &&
        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_UINT32) {
        g_dbus.message_iter_get_basic(&it, out_role);
        ok = 1;
    }
    g_dbus.message_unref(reply);
    return ok;
}

static int dracua_atspi_get_state(DBusConnection *conn, const char *bus, const char *path,
                                  uint32_t *out_s0, uint32_t *out_s1, int timeout_ms) {
    *out_s0 = 0u;
    *out_s1 = 0u;
    DBusMessage *reply =
        dracua_dbus_call(conn, bus, path, DRACUA_ATSPI_IFACE_ACCESSIBLE, "GetState", timeout_ms);
    if (reply == NULL) {
        return 0;
    }
    int ok = 0;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) &&
        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_ARRAY) {
        DBusMessageIter sub;
        g_dbus.message_iter_recurse(&it, &sub);
        int idx = 0;
        while (g_dbus.message_iter_get_arg_type(&sub) == DRACUA_DBUS_TYPE_UINT32) {
            uint32_t word = 0u;
            g_dbus.message_iter_get_basic(&sub, &word);
            if (idx == 0) {
                *out_s0 = word;
            } else if (idx == 1) {
                *out_s1 = word;
            }
            idx++;
            if (!g_dbus.message_iter_next(&sub)) {
                break;
            }
        }
        ok = (idx > 0);
    }
    g_dbus.message_unref(reply);
    return ok;
}

static uint32_t dracua_parse_iface_mask(DBusMessageIter *arr_it) {
    uint32_t mask = 0u;
    if (g_dbus.message_iter_get_arg_type(arr_it) != DRACUA_DBUS_TYPE_ARRAY) {
        return 0u;
    }
    DBusMessageIter sub;
    g_dbus.message_iter_recurse(arr_it, &sub);
    while (g_dbus.message_iter_get_arg_type(&sub) == DRACUA_DBUS_TYPE_STRING) {
        const char *iface = NULL;
        g_dbus.message_iter_get_basic(&sub, &iface);
        if (iface != NULL) {
            if (strcmp(iface, DRACUA_ATSPI_IFACE_ACTION) == 0) {
                mask |= DRACUA_IFACE_ACTION;
            } else if (strcmp(iface, DRACUA_ATSPI_IFACE_COMPONENT) == 0) {
                mask |= DRACUA_IFACE_COMPONENT;
            } else if (strcmp(iface, DRACUA_ATSPI_IFACE_TEXT) == 0) {
                mask |= DRACUA_IFACE_TEXT;
            } else if (strcmp(iface, DRACUA_ATSPI_IFACE_EDITABLE_TEXT) == 0) {
                mask |= DRACUA_IFACE_EDITABLE_TEXT;
            } else if (strcmp(iface, "org.a11y.atspi.Value") == 0) {
                mask |= DRACUA_IFACE_VALUE;
            }
        }
        if (!g_dbus.message_iter_next(&sub)) {
            break;
        }
    }
    return mask;
}

static uint32_t dracua_atspi_get_interfaces(DBusConnection *conn, const char *bus, const char *path,
                                            int timeout_ms) {
    DBusMessage *reply = dracua_dbus_call(conn, bus, path, DRACUA_ATSPI_IFACE_ACCESSIBLE,
                                          "GetInterfaces", timeout_ms);
    if (reply == NULL) {
        return 0u;
    }
    uint32_t mask = 0u;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it)) {
        mask = dracua_parse_iface_mask(&it);
    }
    g_dbus.message_unref(reply);
    return mask;
}

/* Returns 1 when GetAttributes reveals password/pin/secret input-purpose or protection flags,
 * 0 on a clean non-sensitive dictionary, and -1 on D-Bus error or malformed reply (fail closed). */
static int dracua_atspi_has_sensitive_attr(DBusConnection *conn, const char *bus, const char *path,
                                           int timeout_ms) {
    DBusMessage *reply = dracua_dbus_call(conn, bus, path, DRACUA_ATSPI_IFACE_ACCESSIBLE,
                                          "GetAttributes", timeout_ms);
    if (reply == NULL) {
        return -1;
    }
    int sensitive = 0;
    DBusMessageIter it;
    if (!g_dbus.message_iter_init(reply, &it) ||
        g_dbus.message_iter_get_arg_type(&it) != DRACUA_DBUS_TYPE_ARRAY) {
        g_dbus.message_unref(reply);
        return -1;
    }
    DBusMessageIter entry;
    g_dbus.message_iter_recurse(&it, &entry);
    while (g_dbus.message_iter_get_arg_type(&entry) == DRACUA_DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter kv;
        g_dbus.message_iter_recurse(&entry, &kv);
        const char *k = NULL;
        const char *v = NULL;
        if (g_dbus.message_iter_get_arg_type(&kv) == DRACUA_DBUS_TYPE_STRING) {
            g_dbus.message_iter_get_basic(&kv, &k);
            if (g_dbus.message_iter_next(&kv) &&
                g_dbus.message_iter_get_arg_type(&kv) == DRACUA_DBUS_TYPE_STRING) {
                g_dbus.message_iter_get_basic(&kv, &v);
            }
        }
        if (k != NULL && v != NULL) {
            if (dracua_atspi_eq_ci(k, "input-purpose") &&
                (dracua_atspi_eq_ci(v, "password") || dracua_atspi_eq_ci(v, "pin"))) {
                sensitive = 1;
                break;
            }
            if (dracua_atspi_eq_ci(k, "text-input-type") &&
                (dracua_atspi_eq_ci(v, "password") || dracua_atspi_eq_ci(v, "pin"))) {
                sensitive = 1;
                break;
            }
            if (dracua_atspi_eq_ci(k, "protected") &&
                (dracua_atspi_eq_ci(v, "true") || strcmp(v, "1") == 0)) {
                sensitive = 1;
                break;
            }
        }
        if (!g_dbus.message_iter_next(&entry)) {
            break;
        }
    }
    g_dbus.message_unref(reply);
    return sensitive;
}

static size_t dracua_atspi_get_children(DBusConnection *conn, const char *bus, const char *path,
                                        dracua_atspi_ref_t *out, size_t max_out, int timeout_ms,
                                        int *out_ok, size_t *out_omitted) {
    if (out_ok != NULL) {
        *out_ok = 0;
    }
    if (out_omitted != NULL) {
        *out_omitted = 0u;
    }
    DBusMessage *reply = dracua_dbus_call(conn, bus, path, DRACUA_ATSPI_IFACE_ACCESSIBLE,
                                          "GetChildren", timeout_ms);
    if (reply == NULL) {
        return 0u;
    }
    size_t count = 0u;
    size_t omitted = 0u;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) &&
        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_ARRAY) {
        if (out_ok != NULL) {
            *out_ok = 1;
        }
        DBusMessageIter sub;
        g_dbus.message_iter_recurse(&it, &sub);
        while (g_dbus.message_iter_get_arg_type(&sub) != DRACUA_DBUS_TYPE_INVALID) {
            if (count < max_out &&
                g_dbus.message_iter_get_arg_type(&sub) == DRACUA_DBUS_TYPE_STRUCT &&
                dracua_read_ref_from_iter(&sub, &out[count])) {
                count++;
            } else {
                omitted++;
            }
            if (!g_dbus.message_iter_next(&sub)) {
                break;
            }
        }
    }
    if (out_omitted != NULL) {
        *out_omitted = omitted;
    }
    g_dbus.message_unref(reply);
    return count;
}

static int dracua_atspi_get_extents(DBusConnection *conn, const char *bus, const char *path,
                                    int32_t *ox, int32_t *oy, int32_t *ow, int32_t *oh,
                                    int timeout_ms) {
    *ox = 0;
    *oy = 0;
    *ow = 0;
    *oh = 0;
    if (!g_dbus.loaded || conn == NULL || timeout_ms <= 0 || !dracua_dbus_valid_bus_name(bus) ||
        !dracua_dbus_valid_object_path(path)) {
        return 0;
    }
    DBusMessage *msg =
        g_dbus.message_new_method_call(bus, path, DRACUA_ATSPI_IFACE_COMPONENT, "GetExtents");
    if (msg == NULL) {
        return 0;
    }
    g_dbus.message_set_auto_start(msg, 0);
    uint32_t coord_screen = 0u;
    if (!g_dbus.message_append_args(msg, DRACUA_DBUS_TYPE_UINT32, &coord_screen,
                                    DRACUA_DBUS_TYPE_INVALID)) {
        g_dbus.message_unref(msg);
        return 0;
    }
    DBusError err;
    g_dbus.error_init(&err);
    DBusMessage *reply =
        g_dbus.connection_send_with_reply_and_block(conn, msg, timeout_ms, &err);
    g_dbus.message_unref(msg);
    if (reply == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        if (reply != NULL) {
            g_dbus.message_unref(reply);
        }
        return 0;
    }
    if (g_dbus.message_get_type != NULL &&
        g_dbus.message_get_type(reply) == DRACUA_DBUS_MESSAGE_TYPE_ERROR) {
        g_dbus.message_unref(reply);
        return 0;
    }
    int ok = 0;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) &&
        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_STRUCT) {
        DBusMessageIter st;
        g_dbus.message_iter_recurse(&it, &st);
        int32_t vals[4] = {0, 0, 0, 0};
        int idx = 0;
        while (idx < 4 && g_dbus.message_iter_get_arg_type(&st) == DRACUA_DBUS_TYPE_INT32) {
            g_dbus.message_iter_get_basic(&st, &vals[idx++]);
            if (!g_dbus.message_iter_next(&st)) {
                break;
            }
        }
        if (idx == 4) {
            *ox = vals[0];
            *oy = vals[1];
            *ow = vals[2];
            *oh = vals[3];
            ok = 1;
        }
    }
    g_dbus.message_unref(reply);
    return ok;
}

static size_t dracua_atspi_get_actions(DBusConnection *conn, const char *bus, const char *path,
                                       char names[DRACUA_ATSPI_MAX_ACTIONS][48], int timeout_ms) {
    DBusMessage *reply =
        dracua_dbus_call(conn, bus, path, DRACUA_ATSPI_IFACE_ACTION, "GetActions", timeout_ms);
    if (reply == NULL) {
        return 0u;
    }
    size_t count = 0u;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) &&
        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_ARRAY) {
        DBusMessageIter sub;
        g_dbus.message_iter_recurse(&it, &sub);
        while (count < DRACUA_ATSPI_MAX_ACTIONS &&
               g_dbus.message_iter_get_arg_type(&sub) == DRACUA_DBUS_TYPE_STRUCT) {
            DBusMessageIter st;
            g_dbus.message_iter_recurse(&sub, &st);
            if (g_dbus.message_iter_get_arg_type(&st) == DRACUA_DBUS_TYPE_STRING) {
                const char *aname = NULL;
                g_dbus.message_iter_get_basic(&st, &aname);
                if (aname != NULL && aname[0] != '\0') {
                    dracua_copy_cstr(names[count], 48u, aname);
                    count++;
                }
            }
            if (!g_dbus.message_iter_next(&sub)) {
                break;
            }
        }
    }
    g_dbus.message_unref(reply);
    return count;
}

/* Never invoke on sensitive nodes. Caller must gate with !sensitive before calling. */
static int dracua_atspi_get_text(DBusConnection *conn, const char *bus, const char *path,
                                 char *out, size_t cap, int timeout_ms) {
    out[0] = '\0';
    if (!g_dbus.loaded || conn == NULL || timeout_ms <= 0 || !dracua_dbus_valid_bus_name(bus) ||
        !dracua_dbus_valid_object_path(path)) {
        return 0;
    }
    DBusMessage *msg =
        g_dbus.message_new_method_call(bus, path, DRACUA_ATSPI_IFACE_TEXT, "GetText");
    if (msg == NULL) {
        return 0;
    }
    g_dbus.message_set_auto_start(msg, 0);
    int32_t start = 0;
    int32_t end = DRACUA_ATSPI_TEXT_CAP;
    if (!g_dbus.message_append_args(msg, DRACUA_DBUS_TYPE_INT32, &start, DRACUA_DBUS_TYPE_INT32,
                                    &end, DRACUA_DBUS_TYPE_INVALID)) {
        g_dbus.message_unref(msg);
        return 0;
    }
    DBusError err;
    g_dbus.error_init(&err);
    DBusMessage *reply =
        g_dbus.connection_send_with_reply_and_block(conn, msg, timeout_ms, &err);
    g_dbus.message_unref(msg);
    if (reply == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        if (reply != NULL) {
            g_dbus.message_unref(reply);
        }
        return 0;
    }
    if (g_dbus.message_get_type != NULL &&
        g_dbus.message_get_type(reply) == DRACUA_DBUS_MESSAGE_TYPE_ERROR) {
        g_dbus.message_unref(reply);
        return 0;
    }
    int ok = 0;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) &&
        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_STRING) {
        const char *txt = NULL;
        g_dbus.message_iter_get_basic(&it, &txt);
        if (txt != NULL) {
            dracua_copy_cstr(out, cap, txt);
            ok = 1;
        }
    }
    g_dbus.message_unref(reply);
    return ok;
}

static int32_t dracua_atspi_get_pid(DBusConnection *conn, const char *bus_name, int timeout_ms) {
    if (!g_dbus.loaded || conn == NULL || timeout_ms <= 0 ||
        !dracua_dbus_valid_bus_name(bus_name)) {
        return 0;
    }
    DBusMessage *msg = g_dbus.message_new_method_call(
        "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "GetConnectionUnixProcessID");
    if (msg == NULL) {
        return 0;
    }
    g_dbus.message_set_auto_start(msg, 0);
    if (!g_dbus.message_append_args(msg, DRACUA_DBUS_TYPE_STRING, &bus_name,
                                    DRACUA_DBUS_TYPE_INVALID)) {
        g_dbus.message_unref(msg);
        return 0;
    }
    DBusError err;
    g_dbus.error_init(&err);
    DBusMessage *reply =
        g_dbus.connection_send_with_reply_and_block(conn, msg, timeout_ms, &err);
    g_dbus.message_unref(msg);
    if (reply == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        if (reply != NULL) {
            g_dbus.message_unref(reply);
        }
        return 0;
    }
    if (g_dbus.message_get_type != NULL &&
        g_dbus.message_get_type(reply) == DRACUA_DBUS_MESSAGE_TYPE_ERROR) {
        g_dbus.message_unref(reply);
        return 0;
    }
    uint32_t pid = 0u;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) &&
        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_UINT32) {
        g_dbus.message_iter_get_basic(&it, &pid);
    }
    g_dbus.message_unref(reply);
    return (pid > 0u && pid <= (uint32_t)INT32_MAX) ? (int32_t)pid : 0;
}

/* Non-activating open of the AT-SPI2 accessibility bus. */
static DBusConnection *dracua_atspi_open_bus(void) {
    if (!g_dbus.loaded || g_dbus.connection_open_private == NULL) {
        return NULL;
    }
    char addr_buf[512];
    addr_buf[0] = '\0';

    const char *env_addr = getenv("AT_SPI_BUS_ADDRESS");
    if (env_addr != NULL && env_addr[0] != '\0') {
        dracua_copy_cstr(addr_buf, sizeof(addr_buf), env_addr);
    } else {
        DBusError err;
        g_dbus.error_init(&err);
        DBusConnection *session_conn = g_dbus.bus_get_private(DRACUA_DBUS_BUS_SESSION, &err);
        if (session_conn == NULL || g_dbus.error_is_set(&err)) {
            g_dbus.error_free(&err);
            if (session_conn != NULL) {
                g_dbus.connection_close(session_conn);
                g_dbus.connection_unref(session_conn);
            }
            return NULL;
        }
        g_dbus.connection_set_exit_on_disconnect(session_conn, 0);
        if (dracua_dbus_name_has_owner(session_conn, "org.a11y.Bus")) {
            DBusMessage *reply = dracua_dbus_call(session_conn, "org.a11y.Bus", "/org/a11y/bus",
                                                  "org.a11y.Bus", "GetAddress",
                                                  DRACUA_ATSPI_DEFAULT_TIMEOUT_MS);
            if (reply != NULL) {
                DBusMessageIter it;
                if (g_dbus.message_iter_init(reply, &it) &&
                    g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_STRING) {
                    const char *a = NULL;
                    g_dbus.message_iter_get_basic(&it, &a);
                    if (a != NULL && a[0] != '\0') {
                        dracua_copy_cstr(addr_buf, sizeof(addr_buf), a);
                    }
                }
                g_dbus.message_unref(reply);
            }
        }
        g_dbus.connection_close(session_conn);
        g_dbus.connection_unref(session_conn);
    }

    if (addr_buf[0] == '\0') {
        return NULL;
    }

    DBusError err;
    g_dbus.error_init(&err);
    DBusConnection *a11y = g_dbus.connection_open_private(addr_buf, &err);
    if (a11y == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        if (a11y != NULL) {
            g_dbus.connection_close(a11y);
            g_dbus.connection_unref(a11y);
        }
        return NULL;
    }
    g_dbus.connection_set_exit_on_disconnect(a11y, 0);
    if (g_dbus.bus_register != NULL) {
        g_dbus.error_init(&err);
        int reg_ok = g_dbus.bus_register(a11y, &err);
        if (!reg_ok || g_dbus.error_is_set(&err)) {
            g_dbus.error_free(&err);
            g_dbus.connection_close(a11y);
            g_dbus.connection_unref(a11y);
            return NULL;
        }
    }
    return a11y;
}

static void dracua_atspi_close_bus(DBusConnection *conn) {
    if (conn != NULL) {
        g_dbus.connection_close(conn);
        g_dbus.connection_unref(conn);
    }
}

/* ---------------------------------------------------------------- Wayland frame table */

static uint64_t dracua_atspi_record_wl_frame(int32_t pid, const char *bus, const char *path) {
    uint64_t wid = dracua_fnv1a_pair(bus, path);
    pthread_mutex_lock(&g_state_mu);
    for (size_t i = 0u; i < g_wl_frame_count; i++) {
        if (g_wl_frames[i].window_id == wid) {
            g_wl_frames[i].pid = pid;
            dracua_copy_cstr(g_wl_frames[i].bus_name, sizeof(g_wl_frames[i].bus_name), bus);
            dracua_copy_cstr(g_wl_frames[i].object_path, sizeof(g_wl_frames[i].object_path), path);
            pthread_mutex_unlock(&g_state_mu);
            return wid;
        }
    }
    size_t idx = g_wl_frame_count;
    if (idx < DRACUA_ATSPI_WL_FRAME_CAP) {
        g_wl_frame_count++;
    } else {
        idx = 0u;
    }
    g_wl_frames[idx].window_id = wid;
    g_wl_frames[idx].pid = pid;
    dracua_copy_cstr(g_wl_frames[idx].bus_name, sizeof(g_wl_frames[idx].bus_name), bus);
    dracua_copy_cstr(g_wl_frames[idx].object_path, sizeof(g_wl_frames[idx].object_path), path);
    pthread_mutex_unlock(&g_state_mu);
    return wid;
}

static int dracua_atspi_lookup_wl_frame(uint64_t wid, int32_t pid, dracua_atspi_ref_t *out) {
    int found = 0;
    pthread_mutex_lock(&g_state_mu);
    for (size_t i = 0u; i < g_wl_frame_count; i++) {
        if (g_wl_frames[i].window_id == wid && (pid <= 0 || g_wl_frames[i].pid == pid)) {
            dracua_copy_cstr(out->bus_name, sizeof(out->bus_name), g_wl_frames[i].bus_name);
            dracua_copy_cstr(out->object_path, sizeof(out->object_path), g_wl_frames[i].object_path);
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_state_mu);
    return found;
}

static const char *dracua_normalize_toolkit_str(const char *tk, const char *version) {
    if (tk == NULL || tk[0] == '\0') {
        return NULL;
    }
    if (dracua_ascii_contains_ci_atspi(tk, "gtk4")) {
        return "gtk4";
    }
    if (dracua_ascii_contains_ci_atspi(tk, "gtk3")) {
        return "gtk3";
    }
    if (dracua_ascii_contains_ci_atspi(tk, "gtk")) {
        if (version != NULL && version[0] == '4' &&
            (version[1] == '.' || version[1] == '\0')) {
            return "gtk4";
        }
        return "gtk3";
    }
    if (dracua_ascii_contains_ci_atspi(tk, "qt")) {
        return "qt6";
    }
    if (dracua_ascii_contains_ci_atspi(tk, "chromium") ||
        dracua_ascii_contains_ci_atspi(tk, "chrome")) {
        return "chromium";
    }
    if (dracua_ascii_contains_ci_atspi(tk, "electron")) {
        return "electron";
    }
    return NULL;
}

DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_atspi_list_wayland_windows_json(
    uint8_t *json_buf, size_t json_cap, uint64_t *bytes_written) {
    if (!g_dbus.loaded) {
        const char *empty = "[]";
        return dracua_linux_copy_out((const uint8_t *)empty, 2u, json_buf, json_cap, bytes_written);
    }
    DBusConnection *a11y = dracua_atspi_open_bus();
    if (a11y == NULL) {
        const char *empty = "[]";
        return dracua_linux_copy_out((const uint8_t *)empty, 2u, json_buf, json_cap, bytes_written);
    }

    dracua_atspi_ref_t apps[64];
    size_t app_count = dracua_atspi_get_children(a11y, DRACUA_ATSPI_BUS_REGISTRY,
                                                 DRACUA_ATSPI_ROOT_PATH, apps, 64u,
                                                 DRACUA_ATSPI_DEFAULT_TIMEOUT_MS, NULL, NULL);

    dracua_strbuf_t sb;
    memset(&sb, 0, sizeof(sb));
    dracua_sb_append_char(&sb, '[');
    int first = 1;

    for (size_t i = 0u; i < app_count && !sb.oom; i++) {
        if (apps[i].bus_name[0] == '\0') {
            continue;
        }
        int32_t pid = dracua_atspi_get_pid(a11y, apps[i].bus_name, DRACUA_ATSPI_DEFAULT_TIMEOUT_MS);
        if (pid <= 0) {
            continue;
        }
        char app_name[192];
        char tk_raw[64];
        char tk_ver[32];
        dracua_atspi_get_str_prop(a11y, apps[i].bus_name, apps[i].object_path,
                                  DRACUA_ATSPI_IFACE_ACCESSIBLE, "Name", app_name, sizeof(app_name),
                                  DRACUA_ATSPI_DEFAULT_TIMEOUT_MS);
        dracua_atspi_get_str_prop(a11y, apps[i].bus_name, apps[i].object_path,
                                  DRACUA_ATSPI_IFACE_APPLICATION, "ToolkitName", tk_raw,
                                  sizeof(tk_raw), DRACUA_ATSPI_DEFAULT_TIMEOUT_MS);
        dracua_atspi_get_str_prop(a11y, apps[i].bus_name, apps[i].object_path,
                                  DRACUA_ATSPI_IFACE_APPLICATION, "Version", tk_ver,
                                  sizeof(tk_ver), DRACUA_ATSPI_DEFAULT_TIMEOUT_MS);
        const char *tk = dracua_normalize_toolkit_str(tk_raw, tk_ver);

        dracua_atspi_ref_t kids[32];
        size_t kid_count = dracua_atspi_get_children(a11y, apps[i].bus_name, apps[i].object_path,
                                                     kids, 32u, DRACUA_ATSPI_DEFAULT_TIMEOUT_MS,
                                                     NULL, NULL);
        for (size_t k = 0u; k < kid_count && !sb.oom; k++) {
            uint32_t role_id = 0u;
            if (!dracua_atspi_get_role(a11y, kids[k].bus_name, kids[k].object_path, &role_id,
                                       DRACUA_ATSPI_DEFAULT_TIMEOUT_MS)) {
                continue;
            }
            if (!dracua_atspi_is_frame_role(role_id)) {
                continue;
            }
            char title[256];
            dracua_atspi_get_str_prop(a11y, kids[k].bus_name, kids[k].object_path,
                                      DRACUA_ATSPI_IFACE_ACCESSIBLE, "Name", title, sizeof(title),
                                      DRACUA_ATSPI_DEFAULT_TIMEOUT_MS);
            int32_t x = 0, y = 0, w = 0, h = 0;
            (void)dracua_atspi_get_extents(a11y, kids[k].bus_name, kids[k].object_path, &x, &y, &w,
                                           &h, DRACUA_ATSPI_DEFAULT_TIMEOUT_MS);
            uint64_t wid =
                dracua_atspi_record_wl_frame(pid, kids[k].bus_name, kids[k].object_path);
            char head[256];
            int hn = snprintf(
                head, sizeof(head),
                "%s{\"window_id\":%llu,\"pid\":%d,\"layer\":0,\"display_id\":1,"
                "\"is_on_screen\":true,\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d,\"bundle_id\":",
                first ? "" : ",", (unsigned long long)wid, pid, x, y, w, h);
            if (hn <= 0 || (size_t)hn >= sizeof(head)) {
                continue;
            }
            dracua_sb_append_len(&sb, head, (size_t)hn);
            dracua_sb_append_json_str(&sb, app_name, strlen(app_name));
            dracua_sb_append(&sb, ",\"title\":");
            dracua_sb_append_json_str(&sb, title, strlen(title));
            if (tk != NULL) {
                dracua_sb_append(&sb, ",\"toolkit\":");
                dracua_sb_append_json_str(&sb, tk, strlen(tk));
            }
            dracua_sb_append_char(&sb, '}');
            first = 0;
        }
    }
    dracua_sb_append_char(&sb, ']');
    dracua_atspi_close_bus(a11y);

    if (sb.oom) {
        dracua_sb_free(&sb);
        return DRACUA_LINUX_ERR_INTERNAL;
    }
    int32_t rc =
        dracua_linux_copy_out((const uint8_t *)sb.data, sb.len, json_buf, json_cap, bytes_written);
    dracua_sb_free(&sb);
    return rc;
}

/* ---------------------------------------------------------------- node metadata interning */

static void dracua_atspi_retire_meta_locked(uint64_t element_id) {
    if (element_id == 0u || g_atspi_meta == NULL) {
        return;
    }
    for (size_t i = 0u; i < DRACUA_LINUX_ID_TABLE_CAP; i++) {
        if (g_atspi_meta[i].active && g_atspi_meta[i].element_id == element_id) {
            memset(&g_atspi_meta[i], 0, sizeof(g_atspi_meta[i]));
            return;
        }
    }
}

static uint64_t dracua_atspi_intern_node(const char *bus, const char *path, int32_t pid,
                                         uint64_t window_id, uint32_t role_id, uint64_t parent_id,
                                         const char *parent_path, int sensitive) {
    pthread_mutex_lock(&g_state_mu);
    dracua_atspi_ensure_meta_locked();
    uint64_t evicted_id = 0u;
    uint64_t eid = dracua_linux_id_table_intern_lru(
        &g_id_table, bus, path, g_atspi_generation, role_id, parent_id, &evicted_id);
    if (evicted_id != 0u) {
        dracua_atspi_retire_meta_locked(evicted_id);
    }
    if (eid != 0u && g_atspi_meta != NULL) {
        size_t slot = DRACUA_LINUX_ID_TABLE_CAP;
        size_t empty = DRACUA_LINUX_ID_TABLE_CAP;
        for (size_t i = 0u; i < DRACUA_LINUX_ID_TABLE_CAP; i++) {
            if (g_atspi_meta[i].active && g_atspi_meta[i].element_id == eid) {
                slot = i;
                break;
            }
            if (!g_atspi_meta[i].active && empty == DRACUA_LINUX_ID_TABLE_CAP) {
                empty = i;
            }
        }
        if (slot == DRACUA_LINUX_ID_TABLE_CAP) {
            slot = (empty < DRACUA_LINUX_ID_TABLE_CAP)
                       ? empty
                       : (size_t)(eid % DRACUA_LINUX_ID_TABLE_CAP);
        }
        dracua_atspi_meta_t *m = &g_atspi_meta[slot];
        m->active = 1;
        m->element_id = eid;
        m->parent_id = parent_id;
        m->window_id = window_id;
        m->pid = pid;
        m->role_id = role_id;
        m->sensitive = (sensitive != 0) ? 1 : 0;
        dracua_copy_cstr(m->bus_name, sizeof(m->bus_name), bus);
        dracua_copy_cstr(m->object_path, sizeof(m->object_path), path);
        dracua_copy_cstr(m->parent_path, sizeof(m->parent_path), parent_path);
    }
    pthread_mutex_unlock(&g_state_mu);
    return eid;
}

static int dracua_atspi_find_meta(uint64_t element_id, int32_t pid, uint64_t window_id,
                                  dracua_atspi_meta_t *out) {
    int found = 0;
    pthread_mutex_lock(&g_state_mu);
    if (g_atspi_meta != NULL) {
        for (size_t i = 0u; i < DRACUA_LINUX_ID_TABLE_CAP; i++) {
            if (g_atspi_meta[i].active && g_atspi_meta[i].element_id == element_id &&
                g_atspi_meta[i].pid == pid && g_atspi_meta[i].window_id == window_id) {
                *out = g_atspi_meta[i];
                found = 1;
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_state_mu);
    return found;
}

/* ---------------------------------------------------------------- Cache.GetItems parser */

static void dracua_free_cache_items(dracua_atspi_cache_item_t *items, size_t count) {
    if (items == NULL) {
        return;
    }
    for (size_t i = 0u; i < count; i++) {
        free(items[i].children);
    }
    free(items);
}

static size_t dracua_atspi_fetch_cache(DBusConnection *conn, const char *target_bus,
                                       dracua_atspi_cache_item_t **out_items,
                                       size_t *out_cache_omitted, int timeout_ms) {
    *out_items = NULL;
    if (out_cache_omitted != NULL) {
        *out_cache_omitted = 0u;
    }
    DBusMessage *reply = dracua_dbus_call(conn, target_bus, DRACUA_ATSPI_CACHE_PATH,
                                          DRACUA_ATSPI_IFACE_CACHE, "GetItems", timeout_ms);
    if (reply == NULL) {
        return 0u;
    }
    dracua_atspi_cache_item_t *items = NULL;
    size_t count = 0u;
    size_t cap = 0u;
    size_t cache_omitted = 0u;

    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) &&
        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_ARRAY) {
        DBusMessageIter elem;
        g_dbus.message_iter_recurse(&it, &elem);
        while (g_dbus.message_iter_get_arg_type(&elem) == DRACUA_DBUS_TYPE_STRUCT) {
            if (count >= DRACUA_ATSPI_CACHE_CAP) {
                cache_omitted++;
                if (!g_dbus.message_iter_next(&elem)) {
                    break;
                }
                continue;
            }
            dracua_atspi_cache_item_t cur;
            memset(&cur, 0, sizeof(cur));

            DBusMessageIter f;
            g_dbus.message_iter_recurse(&elem, &f);
            /* Field 0: self (so) */
            if (!dracua_read_ref_from_iter(&f, &cur.self) || !g_dbus.message_iter_next(&f)) {
                goto next_item;
            }
            /* Field 1: app (so) */
            if (!g_dbus.message_iter_next(&f)) {
                goto next_item;
            }
            /* Field 2: parent (so) */
            (void)dracua_read_ref_from_iter(&f, &cur.parent);
            if (!g_dbus.message_iter_next(&f)) {
                goto next_item;
            }
            /* Field 3: either ii (current GNOME/ATK index_in_parent, child_count) OR
             * a(so) children (legacy layout still used by Qt). */
            int f3_type = g_dbus.message_iter_get_arg_type(&f);
            if (f3_type == DRACUA_DBUS_TYPE_ARRAY) {
                cur.children_mode = DRACUA_ATSPI_CHILDREN_EXPLICIT_LIST;
                DBusMessageIter cit;
                g_dbus.message_iter_recurse(&f, &cit);
                size_t ccap = 0u;
                int child_oom = 0;
                while (g_dbus.message_iter_get_arg_type(&cit) == DRACUA_DBUS_TYPE_STRUCT) {
                    if (child_oom || cur.child_count >= DRACUA_ATSPI_MAX_CHILDREN) {
                        cur.child_omitted++;
                    } else {
                        dracua_atspi_ref_t cref;
                        if (dracua_read_ref_from_iter(&cit, &cref)) {
                            if (cur.child_count == ccap) {
                                size_t ncap = (ccap == 0u) ? 8u : ccap * 2u;
                                dracua_atspi_ref_t *nc = (dracua_atspi_ref_t *)realloc(
                                    cur.children, ncap * sizeof(dracua_atspi_ref_t));
                                if (nc == NULL) {
                                    child_oom = 1;
                                    cur.child_omitted++;
                                } else {
                                    cur.children = nc;
                                    ccap = ncap;
                                    cur.children[cur.child_count++] = cref;
                                }
                            } else {
                                cur.children[cur.child_count++] = cref;
                            }
                        } else {
                            cur.child_omitted++;
                        }
                    }
                    if (!g_dbus.message_iter_next(&cit)) {
                        break;
                    }
                }
                if (!g_dbus.message_iter_next(&f)) {
                    goto next_item;
                }
            } else if (f3_type == DRACUA_DBUS_TYPE_INT32) {
                if (!g_dbus.message_iter_next(&f)) {
                    goto next_item;
                }
                if (g_dbus.message_iter_get_arg_type(&f) != DRACUA_DBUS_TYPE_INT32) {
                    goto next_item;
                }
                int32_t expected_cc = 0;
                g_dbus.message_iter_get_basic(&f, &expected_cc);
                cur.children_mode = (expected_cc < 0)
                                        ? DRACUA_ATSPI_CHILDREN_UNCACHED_LIVE
                                        : DRACUA_ATSPI_CHILDREN_COUNTED_BY_PARENT;
                cur.expected_child_count = expected_cc;
                if (!g_dbus.message_iter_next(&f)) {
                    goto next_item;
                }
            } else {
                goto next_item;
            }
            /* Field 4: interfaces as */
            if (g_dbus.message_iter_get_arg_type(&f) == DRACUA_DBUS_TYPE_ARRAY) {
                cur.ifaces = dracua_parse_iface_mask(&f);
            }
            if (!g_dbus.message_iter_next(&f)) {
                goto next_item;
            }
            /* Field 5: name s */
            if (g_dbus.message_iter_get_arg_type(&f) == DRACUA_DBUS_TYPE_STRING) {
                const char *s = NULL;
                g_dbus.message_iter_get_basic(&f, &s);
                dracua_copy_cstr(cur.name, sizeof(cur.name), s);
            }
            if (!g_dbus.message_iter_next(&f)) {
                goto next_item;
            }
            /* Field 6: role u */
            if (g_dbus.message_iter_get_arg_type(&f) == DRACUA_DBUS_TYPE_UINT32) {
                g_dbus.message_iter_get_basic(&f, &cur.role_id);
            }
            if (!g_dbus.message_iter_next(&f)) {
                goto next_item;
            }
            /* Field 7: description s */
            if (g_dbus.message_iter_get_arg_type(&f) == DRACUA_DBUS_TYPE_STRING) {
                const char *d = NULL;
                g_dbus.message_iter_get_basic(&f, &d);
                dracua_copy_cstr(cur.description, sizeof(cur.description), d);
            }
            if (g_dbus.message_iter_next(&f) &&
                g_dbus.message_iter_get_arg_type(&f) == DRACUA_DBUS_TYPE_ARRAY) {
                /* Field 8: state au */
                DBusMessageIter sit;
                g_dbus.message_iter_recurse(&f, &sit);
                int idx = 0;
                while (g_dbus.message_iter_get_arg_type(&sit) == DRACUA_DBUS_TYPE_UINT32) {
                    uint32_t w = 0u;
                    g_dbus.message_iter_get_basic(&sit, &w);
                    if (idx == 0) {
                        cur.state0 = w;
                    } else if (idx == 1) {
                        cur.state1 = w;
                    }
                    idx++;
                    if (!g_dbus.message_iter_next(&sit)) {
                        break;
                    }
                }
            }

            if (cur.self.bus_name[0] == '\0') {
                dracua_copy_cstr(cur.self.bus_name, sizeof(cur.self.bus_name), target_bus);
            }
            if (count == cap) {
                size_t ncap = (cap == 0u) ? 32u : cap * 2u;
                dracua_atspi_cache_item_t *ni = (dracua_atspi_cache_item_t *)realloc(
                    items, ncap * sizeof(dracua_atspi_cache_item_t));
                if (ni == NULL) {
                    free(cur.children);
                    cache_omitted++;
                    while (g_dbus.message_iter_next(&elem)) {
                        if (g_dbus.message_iter_get_arg_type(&elem) == DRACUA_DBUS_TYPE_STRUCT) {
                            cache_omitted++;
                        }
                    }
                    break;
                }
                items = ni;
                cap = ncap;
            }
            items[count++] = cur;
            goto advance_elem;
        next_item:
            free(cur.children);
        advance_elem:
            if (!g_dbus.message_iter_next(&elem)) {
                break;
            }
        }
    }
    g_dbus.message_unref(reply);
    if (out_cache_omitted != NULL) {
        *out_cache_omitted = cache_omitted;
    }
    *out_items = items;
    return count;
}

static const dracua_atspi_cache_item_t *dracua_cache_find(const dracua_atspi_cache_item_t *items,
                                                          size_t count, const char *path) {
    for (size_t i = 0u; i < count; i++) {
        if (strcmp(items[i].self.object_path, path) == 0) {
            return &items[i];
        }
    }
    return NULL;
}

/* ---------------------------------------------------------------- snapshot JSON emission */

static void dracua_emit_node_json(dracua_strbuf_t *sb, int *first, uint64_t index,
                                  int has_parent, uint64_t parent_idx, uint64_t element_id,
                                  uint32_t depth, uint32_t role_id, const char *name,
                                  const char *description, uint32_t state0, uint32_t state1,
                                  int has_extents, int32_t ex, int32_t ey, int32_t ew, int32_t eh,
                                  int sensitive, const char *value_text,
                                  char actions[DRACUA_ATSPI_MAX_ACTIONS][48], size_t action_count) {
    char head[256];
    const char *role_str = dracua_atspi_role_name(role_id);
    int hn;
    if (has_parent) {
        hn = snprintf(head, sizeof(head),
                      "%s{\"index\":%llu,\"parent\":%llu,\"element_id\":%llu,\"depth\":%u,\"role\":",
                      (*first) ? "" : ",", (unsigned long long)index,
                      (unsigned long long)parent_idx, (unsigned long long)element_id, depth);
    } else {
        hn = snprintf(head, sizeof(head),
                      "%s{\"index\":%llu,\"parent\":null,\"element_id\":%llu,\"depth\":%u,\"role\":",
                      (*first) ? "" : ",", (unsigned long long)index,
                      (unsigned long long)element_id, depth);
    }
    if (hn <= 0 || (size_t)hn >= sizeof(head)) {
        sb->oom = 1;
        return;
    }
    dracua_sb_append_len(sb, head, (size_t)hn);
    dracua_sb_append_json_str(sb, role_str, strlen(role_str));

    if (name != NULL && name[0] != '\0') {
        dracua_sb_append(sb, ",\"title\":");
        if (sensitive) {
            dracua_sb_append(sb, "\"[redacted]\"");
        } else {
            dracua_sb_append_json_str(sb, name, strlen(name));
        }
    }
    if (!sensitive && description != NULL && description[0] != '\0') {
        dracua_sb_append(sb, ",\"description\":");
        dracua_sb_append_json_str(sb, description, strlen(description));
    }
    dracua_sb_append(sb, (state0 & DRACUA_ATSPI_STATE_ENABLED) ? ",\"enabled\":true"
                                                               : ",\"enabled\":false");
    if (state0 & DRACUA_ATSPI_STATE_FOCUSED) {
        dracua_sb_append(sb, ",\"focused\":true");
    }
    if (state0 & DRACUA_ATSPI_STATE_SELECTED) {
        dracua_sb_append(sb, ",\"selected\":true");
    }
    if (state1 & DRACUA_ATSPI_STATE1_INDETERMINATE) {
        dracua_sb_append(sb, ",\"checked\":\"mixed\"");
    } else if ((state0 & DRACUA_ATSPI_STATE_CHECKED) ||
               (role_id == 62u && (state0 & DRACUA_ATSPI_STATE_PRESSED))) {
        dracua_sb_append(sb, ",\"checked\":\"checked\"");
    } else if (role_id == 7u || role_id == 8u || role_id == 44u || role_id == 45u ||
               role_id == 62u || role_id == 130u) {
        dracua_sb_append(sb, ",\"checked\":\"unchecked\"");
    }
    if (state0 & DRACUA_ATSPI_STATE_EXPANDED) {
        dracua_sb_append(sb, ",\"expanded\":true");
    }
    if (has_extents) {
        char rect[128];
        int rn = snprintf(rect, sizeof(rect), ",\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d", ex,
                          ey, ew, eh);
        if (rn > 0 && (size_t)rn < sizeof(rect)) {
            dracua_sb_append_len(sb, rect, (size_t)rn);
        }
    }
    if (sensitive) {
        dracua_sb_append(sb, ",\"value\":\"[redacted]\",\"value_redacted\":true");
    } else if (value_text != NULL && value_text[0] != '\0') {
        dracua_sb_append(sb, ",\"value\":");
        dracua_sb_append_json_str(sb, value_text, strlen(value_text));
    }
    dracua_sb_append(sb, ",\"actions\":[");
    for (size_t a = 0u; a < action_count; a++) {
        if (a > 0u) {
            dracua_sb_append_char(sb, ',');
        }
        dracua_sb_append_json_str(sb, actions[a], strlen(actions[a]));
    }
    dracua_sb_append(sb, "]}");
    *first = 0;
}

typedef struct dracua_bfs_entry {
    dracua_atspi_ref_t ref;
    char parent_path[DRACUA_ATSPI_PATH_LEN];
    int has_parent;
    uint64_t parent_idx;
    uint64_t parent_eid;
    uint32_t depth;
    int within_sensitive;
} dracua_bfs_entry_t;

static void dracua_atspi_enqueue_ref(dracua_bfs_entry_t *queue, size_t qcap, size_t *qtail,
                                     dracua_linux_budget_t *budget, const dracua_atspi_ref_t *child,
                                     const dracua_bfs_entry_t *parent, uint64_t parent_idx,
                                     uint64_t parent_eid, int sensitive) {
    if (*qtail >= qcap) {
        budget->nodes_pending++;
        budget->truncated = 1u;
        if (budget->truncation_reason == DRACUA_LINUX_TRUNCATED_NONE) {
            budget->truncation_reason = DRACUA_LINUX_TRUNCATED_NODES;
        }
        return;
    }
    dracua_bfs_entry_t *slot = &queue[*qtail];
    slot->ref = *child;
    if (slot->ref.bus_name[0] == '\0') {
        dracua_copy_cstr(slot->ref.bus_name, sizeof(slot->ref.bus_name), parent->ref.bus_name);
    }
    dracua_copy_cstr(slot->parent_path, sizeof(slot->parent_path), parent->ref.object_path);
    slot->has_parent = 1;
    slot->parent_idx = parent_idx;
    slot->parent_eid = parent_eid;
    slot->depth = parent->depth + 1u;
    slot->within_sensitive = sensitive;
    (*qtail)++;
}

static void dracua_atspi_enqueue_children(DBusConnection *a11y, const dracua_atspi_cache_item_t *ci,
                                          const dracua_atspi_cache_item_t *cache_items,
                                          size_t cache_count, const dracua_bfs_entry_t *cur,
                                          uint64_t my_idx, uint64_t eid, int sensitive,
                                          int64_t deadline_ms, dracua_bfs_entry_t *queue,
                                          size_t qcap, size_t *qtail,
                                          dracua_linux_budget_t *budget) {
    if (ci == NULL || ci->children_mode == DRACUA_ATSPI_CHILDREN_UNCACHED_LIVE) {
        int tmo = dracua_remaining_timeout_ms(deadline_ms);
        if (tmo <= 0) {
            budget->nodes_pending += 1u;
            budget->truncated = 1u;
            if (budget->truncation_reason == DRACUA_LINUX_TRUNCATED_NONE) {
                budget->truncation_reason = DRACUA_LINUX_TRUNCATED_TIME;
            }
            return;
        }
        dracua_atspi_ref_t kids[DRACUA_ATSPI_MAX_CHILDREN];
        int children_ok = 0;
        size_t children_omitted = 0u;
        size_t kc = dracua_atspi_get_children(a11y, cur->ref.bus_name, cur->ref.object_path, kids,
                                              DRACUA_ATSPI_MAX_CHILDREN, tmo, &children_ok,
                                              &children_omitted);
        if (!children_ok) {
            budget->nodes_pending += 1u;
            budget->truncated = 1u;
            if (budget->truncation_reason == DRACUA_LINUX_TRUNCATED_NONE) {
                budget->truncation_reason = (dracua_remaining_timeout_ms(deadline_ms) <= 0)
                                                ? DRACUA_LINUX_TRUNCATED_TIME
                                                : DRACUA_LINUX_TRUNCATED_UNRESPONSIVE;
            }
            return;
        }
        if (children_omitted > 0u) {
            budget->nodes_pending += (uint32_t)children_omitted;
            budget->truncated = 1u;
            if (budget->truncation_reason == DRACUA_LINUX_TRUNCATED_NONE) {
                budget->truncation_reason = DRACUA_LINUX_TRUNCATED_NODES;
            }
        }
        size_t offset = 0u;
        while (offset < kc) {
            uint32_t take =
                dracua_linux_gtk3_chunk_count((uint32_t)(kc - offset), budget->chunk_size);
            for (uint32_t j = 0u; j < take; j++) {
                dracua_atspi_enqueue_ref(queue, qcap, qtail, budget, &kids[offset + j], cur, my_idx,
                                         eid, sensitive);
            }
            offset += take;
        }
        return;
    }

    if (ci->children_mode == DRACUA_ATSPI_CHILDREN_EXPLICIT_LIST) {
        if (ci->child_omitted > 0u) {
            budget->nodes_pending += (uint32_t)ci->child_omitted;
            budget->truncated = 1u;
            if (budget->truncation_reason == DRACUA_LINUX_TRUNCATED_NONE) {
                budget->truncation_reason = DRACUA_LINUX_TRUNCATED_NODES;
            }
        }
        for (size_t c = 0u; c < ci->child_count; c++) {
            dracua_atspi_enqueue_ref(queue, qcap, qtail, budget, &ci->children[c], cur, my_idx, eid,
                                     sensitive);
        }
        return;
    }

    /* DRACUA_ATSPI_CHILDREN_COUNTED_BY_PARENT: current GTK/ATK ii layout with child_count >= 0. */
    size_t found_children = 0u;
    for (size_t c = 0u; c < cache_count; c++) {
        if (strcmp(cache_items[c].parent.object_path, cur->ref.object_path) == 0 &&
            strcmp(cache_items[c].self.object_path, cur->ref.object_path) != 0) {
            found_children++;
            dracua_atspi_enqueue_ref(queue, qcap, qtail, budget, &cache_items[c].self, cur, my_idx,
                                     eid, sensitive);
        }
    }
    if (ci->expected_child_count > 0 && (size_t)ci->expected_child_count > found_children) {
        size_t missing = (size_t)ci->expected_child_count - found_children;
        budget->nodes_pending += (uint32_t)missing;
        budget->truncated = 1u;
        if (budget->truncation_reason == DRACUA_LINUX_TRUNCATED_NONE) {
            budget->truncation_reason = DRACUA_LINUX_TRUNCATED_NODES;
        }
    }
}

static int dracua_i32_abs_diff_le2(int32_t a, int b) {
    int64_t diff = (int64_t)a - (int64_t)b;
    return (diff >= -2 && diff <= 2);
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_ax_snapshot_json(const dracua_linux_ax_req_t *req,
                                                          dracua_linux_ax_stats_t *stats,
                                                          uint8_t *json_buf, size_t json_cap) {
    dracua_ensure_runtime_init();
    if (stats == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    memset(stats, 0, sizeof(*stats));
    int32_t vrc = dracua_linux_validate_ax_req(req);
    if (vrc != DRACUA_LINUX_OK) {
        return vrc;
    }
    if (json_buf == NULL && json_cap > 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (!g_dbus.loaded) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }

    int64_t start_ms = dracua_mono_ms();
    dracua_linux_budget_t budget;
    dracua_linux_budget_init(&budget, req, DRACUA_LINUX_GTK3_CHUNK_MAX);
    int64_t deadline_ms =
        (start_ms >= 0) ? (start_ms + (int64_t)budget.time_budget_ms) : 0;

    DBusConnection *a11y = dracua_atspi_open_bus();
    if (a11y == NULL) {
        return DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE;
    }

    int32_t session_kind = dracua_detect_session_kind();
    int is_wayland = (session_kind == DRACUA_LINUX_SESSION_WAYLAND ||
                      session_kind == DRACUA_LINUX_SESSION_HEADLESS_WAYLAND);

    /* Locate target application bus_name and root object path without unsafe kids[0] fallback. */
    dracua_atspi_ref_t root_ref;
    memset(&root_ref, 0, sizeof(root_ref));

    if (is_wayland && req->window_id != 0u) {
        if (!dracua_atspi_lookup_wl_frame(req->window_id, req->pid, &root_ref)) {
            dracua_atspi_close_bus(a11y);
            return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
        }
    } else {
        dracua_atspi_ref_t apps[64];
        size_t app_count = dracua_atspi_get_children(a11y, DRACUA_ATSPI_BUS_REGISTRY,
                                                     DRACUA_ATSPI_ROOT_PATH, apps, 64u,
                                                     dracua_remaining_timeout_ms(deadline_ms),
                                                     NULL, NULL);
        dracua_atspi_ref_t app_ref;
        memset(&app_ref, 0, sizeof(app_ref));
        for (size_t i = 0u; i < app_count; i++) {
            int32_t apid =
                dracua_atspi_get_pid(a11y, apps[i].bus_name, dracua_remaining_timeout_ms(deadline_ms));
            if (apid == req->pid) {
                app_ref = apps[i];
                break;
            }
        }
        if (app_ref.bus_name[0] == '\0' || app_ref.object_path[0] == '\0') {
            dracua_atspi_close_bus(a11y);
            return DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE;
        }
        if (req->window_id == 0u) {
            root_ref = app_ref;
        } else {
            long x_pid = 0;
            int xx = 0, xy = 0, xw = 0, xh = 0;
            int gtk_ext[4] = {0, 0, 0, 0};
            int has_gtk_ext = 0;
            char x_title[1024];
            if (!dracua_x11_window_info(req->window_id, &x_pid, &xx, &xy, &xw, &xh, gtk_ext,
                                        &has_gtk_ext, x_title, sizeof(x_title)) ||
                x_pid != (long)req->pid) {
                dracua_atspi_close_bus(a11y);
                return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
            }
            int has_csd_content = 0;
            int cx = xx, cy = xy, cw = xw, ch = xh;
            if (has_gtk_ext && gtk_ext[0] >= 0 && gtk_ext[1] >= 0 && gtk_ext[2] >= 0 &&
                gtk_ext[3] >= 0) {
                int64_t hpad = (int64_t)gtk_ext[0] + (int64_t)gtk_ext[1];
                int64_t vpad = (int64_t)gtk_ext[2] + (int64_t)gtk_ext[3];
                if (hpad < (int64_t)xw && vpad < (int64_t)xh) {
                    cx = xx + gtk_ext[0];
                    cy = xy + gtk_ext[2];
                    cw = (int)((int64_t)xw - hpad);
                    ch = (int)((int64_t)xh - vpad);
                    has_csd_content = 1;
                }
            }
            char app_tk[64];
            char app_ver[32];
            app_tk[0] = '\0';
            app_ver[0] = '\0';
            (void)dracua_atspi_get_str_prop(a11y, app_ref.bus_name, app_ref.object_path,
                                            DRACUA_ATSPI_IFACE_APPLICATION, "ToolkitName", app_tk,
                                            sizeof(app_tk),
                                            dracua_remaining_timeout_ms(deadline_ms));
            (void)dracua_atspi_get_str_prop(a11y, app_ref.bus_name, app_ref.object_path,
                                            DRACUA_ATSPI_IFACE_APPLICATION, "Version", app_ver,
                                            sizeof(app_ver),
                                            dracua_remaining_timeout_ms(deadline_ms));
            const char *norm_tk = dracua_normalize_toolkit_str(app_tk, app_ver);
            int is_gtk4 = (norm_tk != NULL && strcmp(norm_tk, "gtk4") == 0);

            dracua_atspi_ref_t kids[64];
            size_t kids_omitted = 0u;
            size_t kc = dracua_atspi_get_children(a11y, app_ref.bus_name, app_ref.object_path,
                                                  kids, 64u,
                                                  dracua_remaining_timeout_ms(deadline_ms), NULL,
                                                  &kids_omitted);
            if (kc == 0u || kids_omitted > 0u) {
                dracua_atspi_close_bus(a11y);
                return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
            }

            size_t both_count = 0u, both_idx = 0u;
            size_t frame_count = 0u, frame_idx = 0u;
            size_t title_count = 0u, title_idx = 0u;
            int k0_contradicts = 0;

            for (size_t k = 0u; k < kc; k++) {
                char k_title[256];
                k_title[0] = '\0';
                (void)dracua_atspi_get_str_prop(a11y, kids[k].bus_name, kids[k].object_path,
                                                DRACUA_ATSPI_IFACE_ACCESSIBLE, "Name", k_title,
                                                sizeof(k_title),
                                                dracua_remaining_timeout_ms(deadline_ms));
                int32_t kx = 0, ky = 0, kw = 0, kh = 0;
                int has_k_ext = dracua_atspi_get_extents(
                    a11y, kids[k].bus_name, kids[k].object_path, &kx, &ky, &kw, &kh,
                    dracua_remaining_timeout_ms(deadline_ms));

                int have_both_geom = (has_k_ext && kw > 0 && kh > 0 && xw > 0 && xh > 0);
                int raw_geom_match = dracua_i32_abs_diff_le2(kx, xx) &&
                                     dracua_i32_abs_diff_le2(ky, xy) &&
                                     dracua_i32_abs_diff_le2(kw, xw) &&
                                     dracua_i32_abs_diff_le2(kh, xh);
                int csd_inset_match = has_csd_content && dracua_i32_abs_diff_le2(kx, cx) &&
                                      dracua_i32_abs_diff_le2(ky, cy) &&
                                      dracua_i32_abs_diff_le2(kw, cw) &&
                                      dracua_i32_abs_diff_le2(kh, ch);
                /* GTK 4 AT-SPI2 reports origin (0, 0) even for SCREEN coordinates, with CSD content size. */
                int gtk4_zero_origin_match =
                    is_gtk4 && kx == 0 && ky == 0 &&
                    ((has_csd_content && dracua_i32_abs_diff_le2(kw, cw) &&
                      dracua_i32_abs_diff_le2(kh, ch)) ||
                     (dracua_i32_abs_diff_le2(kw, xw) && dracua_i32_abs_diff_le2(kh, xh)));
                int geom_match =
                    have_both_geom && (raw_geom_match || csd_inset_match || gtk4_zero_origin_match);
                int geom_contradicts = have_both_geom && !geom_match;

                int have_both_title = (x_title[0] != '\0' && k_title[0] != '\0');
                int title_match = have_both_title && (strcmp(x_title, k_title) == 0);
                int title_contradicts = have_both_title && !title_match;

                if (geom_match && title_match) {
                    both_count++;
                    both_idx = k;
                }
                if (geom_match && !title_contradicts) {
                    frame_count++;
                    frame_idx = k;
                }
                if (title_match && !geom_contradicts) {
                    title_count++;
                    title_idx = k;
                }
                if (k == 0u && (title_contradicts || geom_contradicts)) {
                    k0_contradicts = 1;
                }
            }

            if (both_count == 1u) {
                root_ref = kids[both_idx];
            } else if (both_count > 1u) {
                dracua_atspi_close_bus(a11y);
                return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
            } else if (frame_count == 1u) {
                root_ref = kids[frame_idx];
            } else if (frame_count > 1u) {
                dracua_atspi_close_bus(a11y);
                return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
            } else if (title_count == 1u) {
                root_ref = kids[title_idx];
            } else if (title_count > 1u) {
                dracua_atspi_close_bus(a11y);
                return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
            } else if (kc == 1u && !k0_contradicts) {
                root_ref = kids[0];
            } else {
                dracua_atspi_close_bus(a11y);
                return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
            }
        }
    }
    if (root_ref.bus_name[0] == '\0' || root_ref.object_path[0] == '\0') {
        dracua_atspi_close_bus(a11y);
        return DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE;
    }

    /* Check toolkit: skip Cache.GetItems() for Chromium/Electron. */
    char tk_raw[64];
    tk_raw[0] = '\0';
    dracua_atspi_get_str_prop(a11y, root_ref.bus_name, "/org/a11y/atspi/accessible/root",
                              DRACUA_ATSPI_IFACE_APPLICATION, "ToolkitName", tk_raw, sizeof(tk_raw),
                              dracua_remaining_timeout_ms(deadline_ms));
    int skip_cache = dracua_ascii_contains_ci_atspi(tk_raw, "chromium") ||
                     dracua_ascii_contains_ci_atspi(tk_raw, "chrome") ||
                     dracua_ascii_contains_ci_atspi(tk_raw, "electron");

    dracua_atspi_cache_item_t *cache_items = NULL;
    size_t cache_count = 0u;
    size_t cache_omitted = 0u;
    if (!skip_cache) {
        cache_count = dracua_atspi_fetch_cache(a11y, root_ref.bus_name, &cache_items,
                                               &cache_omitted,
                                               dracua_remaining_timeout_ms(deadline_ms));
    }

    size_t qcap = budget.node_budget + 128u;
    if (qcap > DRACUA_LINUX_ID_TABLE_CAP) {
        qcap = DRACUA_LINUX_ID_TABLE_CAP;
    }
    dracua_bfs_entry_t *queue = (dracua_bfs_entry_t *)calloc(qcap, sizeof(dracua_bfs_entry_t));
    if (queue == NULL) {
        dracua_free_cache_items(cache_items, cache_count);
        dracua_atspi_close_bus(a11y);
        return DRACUA_LINUX_ERR_INTERNAL;
    }

    dracua_strbuf_t sb;
    memset(&sb, 0, sizeof(sb));
    dracua_sb_append_char(&sb, '[');
    int first = 1;

    size_t qhead = 0u;
    size_t qtail = 0u;
    queue[qtail].ref = root_ref;
    queue[qtail].depth = 0u;
    qtail++;

    int use_cache = (cache_count > 0u &&
                     dracua_cache_find(cache_items, cache_count, root_ref.object_path) != NULL);
    if (use_cache && cache_omitted > 0u) {
        budget.nodes_pending += (uint32_t)cache_omitted;
        budget.truncated = 1u;
        if (budget.truncation_reason == DRACUA_LINUX_TRUNCATED_NONE) {
            budget.truncation_reason = DRACUA_LINUX_TRUNCATED_NODES;
        }
    }

    while (qhead < qtail && !sb.oom) {
        dracua_bfs_entry_t cur = queue[qhead++];
        int64_t now = dracua_mono_ms();
        uint32_t elapsed = (start_ms >= 0 && now >= start_ms) ? (uint32_t)(now - start_ms) : 0u;
        if (!dracua_linux_budget_try_visit(&budget, cur.depth, elapsed)) {
            /* dracua_linux_budget_try_visit already counted cur in budget.nodes_pending. */
            budget.nodes_pending += (uint32_t)(qtail - qhead);
            break;
        }

        char name[192];
        char desc[192];
        char val_buf[DRACUA_ATSPI_TEXT_CAP + 1];
        char actions[DRACUA_ATSPI_MAX_ACTIONS][48];
        name[0] = '\0';
        desc[0] = '\0';
        val_buf[0] = '\0';
        size_t action_count = 0u;
        uint32_t role_id = 0u;
        uint32_t state0 = 0u;
        uint32_t state1 = 0u;
        uint32_t ifaces = 0u;
        int has_extents = 0;
        int32_t ex = 0, ey = 0, ew = 0, eh = 0;
        int role_ok = 1;

        const dracua_atspi_cache_item_t *ci =
            use_cache ? dracua_cache_find(cache_items, cache_count, cur.ref.object_path) : NULL;
        if (ci != NULL) {
            dracua_copy_cstr(name, sizeof(name), ci->name);
            dracua_copy_cstr(desc, sizeof(desc), ci->description);
            role_id = ci->role_id;
            state0 = ci->state0;
            state1 = ci->state1;
            ifaces = ci->ifaces;
        } else {
            (void)dracua_atspi_get_str_prop(a11y, cur.ref.bus_name, cur.ref.object_path,
                                            DRACUA_ATSPI_IFACE_ACCESSIBLE, "Name", name,
                                            sizeof(name),
                                            dracua_remaining_timeout_ms(deadline_ms));
            (void)dracua_atspi_get_str_prop(a11y, cur.ref.bus_name, cur.ref.object_path,
                                            DRACUA_ATSPI_IFACE_ACCESSIBLE, "Description", desc,
                                            sizeof(desc),
                                            dracua_remaining_timeout_ms(deadline_ms));
            role_ok = dracua_atspi_get_role(a11y, cur.ref.bus_name, cur.ref.object_path, &role_id,
                                            dracua_remaining_timeout_ms(deadline_ms));
            (void)dracua_atspi_get_state(a11y, cur.ref.bus_name, cur.ref.object_path, &state0,
                                         &state1, dracua_remaining_timeout_ms(deadline_ms));
            ifaces = dracua_atspi_get_interfaces(a11y, cur.ref.bus_name, cur.ref.object_path,
                                                 dracua_remaining_timeout_ms(deadline_ms));
        }

        /* Redact strictly from role 40, GetAttributes, name heuristic, sensitive ancestor,
         * or fail closed on GetRole / GetAttributes D-Bus errors.
         * Never trigger redaction from ATSPI_STATE_SENSITIVE (bit 24) or raw state0 flags. */
        int sensitive = (!role_ok)
                            ? 1
                            : dracua_linux_should_redact_node(role_id, 0u, name,
                                                              cur.within_sensitive);
        if (!sensitive) {
            int attr_rc = dracua_atspi_has_sensitive_attr(
                a11y, cur.ref.bus_name, cur.ref.object_path,
                dracua_remaining_timeout_ms(deadline_ms));
            if (attr_rc != 0) {
                sensitive = 1;
            }
        }

        if (ifaces == 0u || (ifaces & DRACUA_IFACE_COMPONENT)) {
            has_extents = dracua_atspi_get_extents(a11y, cur.ref.bus_name, cur.ref.object_path, &ex,
                                                   &ey, &ew, &eh,
                                                   dracua_remaining_timeout_ms(deadline_ms));
        }
        if (ifaces == 0u || (ifaces & DRACUA_IFACE_ACTION)) {
            action_count = dracua_atspi_get_actions(a11y, cur.ref.bus_name, cur.ref.object_path,
                                                    actions,
                                                    dracua_remaining_timeout_ms(deadline_ms));
        }
        if (!sensitive && ((ifaces & DRACUA_IFACE_TEXT) != 0u)) {
            (void)dracua_atspi_get_text(a11y, cur.ref.bus_name, cur.ref.object_path, val_buf,
                                        sizeof(val_buf),
                                        dracua_remaining_timeout_ms(deadline_ms));
        }

        /* Record real AT-SPI2 parent_path for the root node so ax_perform revalidates cleanly. */
        char stored_parent_path[DRACUA_ATSPI_PATH_LEN];
        stored_parent_path[0] = '\0';
        if (cur.has_parent) {
            dracua_copy_cstr(stored_parent_path, sizeof(stored_parent_path), cur.parent_path);
        } else if (ci != NULL && ci->parent.object_path[0] != '\0') {
            dracua_copy_cstr(stored_parent_path, sizeof(stored_parent_path),
                             ci->parent.object_path);
        } else {
            dracua_atspi_ref_t rp;
            if (dracua_atspi_get_parent(a11y, cur.ref.bus_name, cur.ref.object_path, &rp,
                                        dracua_remaining_timeout_ms(deadline_ms))) {
                dracua_copy_cstr(stored_parent_path, sizeof(stored_parent_path), rp.object_path);
            }
        }

        uint64_t eid = dracua_atspi_intern_node(
            cur.ref.bus_name, cur.ref.object_path, req->pid, req->window_id, role_id,
            cur.has_parent ? cur.parent_eid : 0u, stored_parent_path, sensitive);
        if (eid == 0u) {
            dracua_secure_zero(val_buf, sizeof(val_buf));
            if (budget.nodes_visited > 0u) {
                budget.nodes_visited--;
            }
            budget.nodes_pending += (uint32_t)(qtail - qhead + 1u);
            budget.truncated = 1u;
            if (budget.truncation_reason == DRACUA_LINUX_TRUNCATED_NONE) {
                budget.truncation_reason = DRACUA_LINUX_TRUNCATED_NODES;
            }
            break;
        }

        uint64_t my_idx = (uint64_t)(budget.nodes_visited - 1u);
        dracua_emit_node_json(&sb, &first, my_idx, cur.has_parent, cur.parent_idx, eid, cur.depth,
                              role_id, name, desc, state0, state1, has_extents, ex, ey, ew, eh,
                              sensitive, val_buf, actions, action_count);
        dracua_secure_zero(val_buf, sizeof(val_buf));

        /* Enqueue children through the unified mode-dispatched helper. */
        dracua_atspi_enqueue_children(a11y, ci, cache_items, cache_count, &cur, my_idx, eid,
                                      sensitive, deadline_ms, queue, qcap, &qtail, &budget);
    }

    if (budget.nodes_pending > 0u) {
        budget.truncated = 1u;
        if (budget.truncation_reason == DRACUA_LINUX_TRUNCATED_NONE) {
            budget.truncation_reason = DRACUA_LINUX_TRUNCATED_NODES;
        }
    }

    dracua_sb_append_char(&sb, ']');
    free(queue);
    dracua_free_cache_items(cache_items, cache_count);
    dracua_atspi_close_bus(a11y);

    if (sb.oom) {
        dracua_sb_free(&sb);
        return DRACUA_LINUX_ERR_INTERNAL;
    }

    int64_t end_ms = dracua_mono_ms();
    stats->nodes_visited = budget.nodes_visited;
    stats->nodes_pending = budget.nodes_pending;
    stats->truncated = budget.truncated;
    stats->truncation_reason = budget.truncation_reason;
    stats->elapsed_ms = (start_ms >= 0 && end_ms >= start_ms) ? (uint32_t)(end_ms - start_ms) : 0u;

    uint64_t copied = 0u;
    int32_t crc =
        dracua_linux_copy_out((const uint8_t *)sb.data, sb.len, json_buf, json_cap, &copied);
    stats->bytes_written = (uint32_t)sb.len;
    dracua_sb_free(&sb);
    return crc;
}

/* ---------------------------------------------------------------- AT-SPI2 action dispatch */

static int dracua_action_matches(const char *wanted, const char *offered) {
    if (dracua_atspi_eq_ci(wanted, offered)) {
        return 1;
    }
    if (dracua_atspi_eq_ci(wanted, "press") || dracua_atspi_eq_ci(wanted, "click") ||
        dracua_atspi_eq_ci(wanted, "activate") || dracua_atspi_eq_ci(wanted, "toggle")) {
        return dracua_atspi_eq_ci(offered, "click") || dracua_atspi_eq_ci(offered, "press") ||
               dracua_atspi_eq_ci(offered, "activate") || dracua_atspi_eq_ci(offered, "toggle") ||
               dracua_atspi_eq_ci(offered, "push");
    }
    if (dracua_atspi_eq_ci(wanted, "select")) {
        return dracua_atspi_eq_ci(offered, "select") || dracua_atspi_eq_ci(offered, "activate") ||
               dracua_atspi_eq_ci(offered, "click");
    }
    return 0;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_ax_perform(int32_t pid, uint64_t window_id,
                                                    const uint8_t *action_utf8, size_t action_len,
                                                    const uint8_t *value_utf8, size_t value_len,
                                                    uint64_t element_id, int32_t *out_ax_error) {
    dracua_ensure_runtime_init();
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
    if (!g_dbus.loaded) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }

    dracua_atspi_meta_t meta;
    if (!dracua_atspi_find_meta(element_id, pid, window_id, &meta)) {
        return DRACUA_LINUX_ERR_ELEMENT_STALE;
    }
    if (!dracua_dbus_valid_bus_name(meta.bus_name) ||
        !dracua_dbus_valid_object_path(meta.object_path)) {
        return DRACUA_LINUX_ERR_ELEMENT_STALE;
    }

    char action[64];
    if (action_len >= sizeof(action)) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    memcpy(action, action_utf8, action_len);
    action[action_len] = '\0';

    DBusConnection *a11y = dracua_atspi_open_bus();
    if (a11y == NULL) {
        return DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE;
    }

    /* Live role + parent revalidation before any mutating call. */
    uint32_t live_role = 0u;
    int got_role = dracua_atspi_get_role(a11y, meta.bus_name, meta.object_path, &live_role,
                                         DRACUA_ATSPI_DEFAULT_TIMEOUT_MS);
    dracua_atspi_ref_t live_parent;
    int got_parent = dracua_atspi_get_parent(a11y, meta.bus_name, meta.object_path, &live_parent,
                                             DRACUA_ATSPI_DEFAULT_TIMEOUT_MS);
    /* Fail closed if parent could not be read at snapshot time OR at action time. */
    int parent_ok = (meta.parent_path[0] != '\0' && got_parent &&
                     strcmp(live_parent.object_path, meta.parent_path) == 0);
    if (!got_role || !parent_ok) {
        pthread_mutex_lock(&g_state_mu);
        dracua_linux_id_table_retire(&g_id_table, element_id);
        dracua_atspi_retire_meta_locked(element_id);
        pthread_mutex_unlock(&g_state_mu);
        dracua_atspi_close_bus(a11y);
        return DRACUA_LINUX_ERR_ELEMENT_STALE;
    }

    pthread_mutex_lock(&g_state_mu);
    int32_t stale =
        dracua_linux_id_table_revalidate(&g_id_table, element_id, live_role, meta.parent_id);
    if (stale != DRACUA_LINUX_OK) {
        dracua_linux_id_table_retire(&g_id_table, element_id);
        dracua_atspi_retire_meta_locked(element_id);
    }
    pthread_mutex_unlock(&g_state_mu);
    if (stale != DRACUA_LINUX_OK) {
        dracua_atspi_close_bus(a11y);
        return DRACUA_LINUX_ERR_ELEMENT_STALE;
    }

    int32_t rc = DRACUA_LINUX_ERR_UNSUPPORTED;
    if (dracua_atspi_eq_ci(action, "set_value")) {
        /* Refuse set_value on password and sensitive nodes (and their descendants) fail-closed. */
        int target_sensitive = (meta.sensitive != 0);
        if (!target_sensitive) {
            char live_name[192];
            live_name[0] = '\0';
            (void)dracua_atspi_get_str_prop(a11y, meta.bus_name, meta.object_path,
                                            DRACUA_ATSPI_IFACE_ACCESSIBLE, "Name", live_name,
                                            sizeof(live_name), DRACUA_ATSPI_DEFAULT_TIMEOUT_MS);
            if (dracua_linux_should_redact_node(live_role, 0u, live_name, 0) != 0 ||
                dracua_atspi_has_sensitive_attr(a11y, meta.bus_name, meta.object_path,
                                                DRACUA_ATSPI_DEFAULT_TIMEOUT_MS) != 0) {
                target_sensitive = 1;
            }
        }
        if (target_sensitive) {
            dracua_atspi_close_bus(a11y);
            return DRACUA_LINUX_ERR_UNSUPPORTED;
        }
        char *val_cstr = (char *)malloc(value_len + 1u);
        if (val_cstr == NULL) {
            dracua_atspi_close_bus(a11y);
            return DRACUA_LINUX_ERR_INTERNAL;
        }
        if (value_len > 0u) {
            memcpy(val_cstr, value_utf8, value_len);
        }
        val_cstr[value_len] = '\0';

        DBusMessage *msg = g_dbus.message_new_method_call(
            meta.bus_name, meta.object_path, DRACUA_ATSPI_IFACE_EDITABLE_TEXT, "SetTextContents");
        if (msg == NULL) {
            dracua_secure_zero(val_cstr, value_len + 1u);
            free(val_cstr);
            dracua_atspi_close_bus(a11y);
            return DRACUA_LINUX_ERR_INTERNAL;
        }
        g_dbus.message_set_auto_start(msg, 0);
        const char *arg_ptr = val_cstr;
        if (!g_dbus.message_append_args(msg, DRACUA_DBUS_TYPE_STRING, &arg_ptr,
                                        DRACUA_DBUS_TYPE_INVALID)) {
            g_dbus.message_unref(msg);
            dracua_secure_zero(val_cstr, value_len + 1u);
            free(val_cstr);
            dracua_atspi_close_bus(a11y);
            return DRACUA_LINUX_ERR_INTERNAL;
        }
        DBusError err;
        g_dbus.error_init(&err);
        DBusMessage *reply = g_dbus.connection_send_with_reply_and_block(
            a11y, msg, DRACUA_ATSPI_DEFAULT_TIMEOUT_MS, &err);
        g_dbus.message_unref(msg);
        dracua_secure_zero(val_cstr, value_len + 1u);
        free(val_cstr);
        if (reply == NULL || g_dbus.error_is_set(&err)) {
            g_dbus.error_free(&err);
            if (reply != NULL) {
                g_dbus.message_unref(reply);
            }
            dracua_atspi_close_bus(a11y);
            return DRACUA_LINUX_ERR_ACTION_FAILED;
        }
        uint32_t ok = 0u;
        DBusMessageIter it;
        if (g_dbus.message_iter_init(reply, &it) &&
            g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_BOOLEAN) {
            g_dbus.message_iter_get_basic(&it, &ok);
        } else {
            ok = 1u;
        }
        g_dbus.message_unref(reply);
        rc = (ok != 0u) ? DRACUA_LINUX_OK : DRACUA_LINUX_ERR_ACTION_FAILED;
    } else {
        char offered[DRACUA_ATSPI_MAX_ACTIONS][48];
        size_t nact = dracua_atspi_get_actions(a11y, meta.bus_name, meta.object_path, offered,
                                               DRACUA_ATSPI_DEFAULT_TIMEOUT_MS);
        int32_t match_idx = -1;
        for (size_t i = 0u; i < nact; i++) {
            if (dracua_action_matches(action, offered[i])) {
                match_idx = (int32_t)i;
                break;
            }
        }
        if (match_idx < 0) {
            dracua_atspi_close_bus(a11y);
            return DRACUA_LINUX_ERR_UNSUPPORTED;
        }
        DBusMessage *msg = g_dbus.message_new_method_call(
            meta.bus_name, meta.object_path, DRACUA_ATSPI_IFACE_ACTION, "DoAction");
        if (msg == NULL) {
            dracua_atspi_close_bus(a11y);
            return DRACUA_LINUX_ERR_INTERNAL;
        }
        g_dbus.message_set_auto_start(msg, 0);
        if (!g_dbus.message_append_args(msg, DRACUA_DBUS_TYPE_INT32, &match_idx,
                                        DRACUA_DBUS_TYPE_INVALID)) {
            g_dbus.message_unref(msg);
            dracua_atspi_close_bus(a11y);
            return DRACUA_LINUX_ERR_INTERNAL;
        }
        DBusError err;
        g_dbus.error_init(&err);
        DBusMessage *reply = g_dbus.connection_send_with_reply_and_block(
            a11y, msg, DRACUA_ATSPI_DEFAULT_TIMEOUT_MS, &err);
        g_dbus.message_unref(msg);
        if (reply == NULL || g_dbus.error_is_set(&err)) {
            g_dbus.error_free(&err);
            if (reply != NULL) {
                g_dbus.message_unref(reply);
            }
            dracua_atspi_close_bus(a11y);
            return DRACUA_LINUX_ERR_ACTION_FAILED;
        }
        uint32_t ok = 0u;
        DBusMessageIter it;
        if (g_dbus.message_iter_init(reply, &it) &&
            g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_BOOLEAN) {
            g_dbus.message_iter_get_basic(&it, &ok);
        } else {
            ok = 1u;
        }
        g_dbus.message_unref(reply);
        rc = (ok != 0u) ? DRACUA_LINUX_OK : DRACUA_LINUX_ERR_ACTION_FAILED;
    }

    dracua_atspi_close_bus(a11y);
    return rc;
}

#else
typedef int dracua_linux_atspi_nonlinux_unused_t;
#endif /* __linux__ || DRACUA_LINUX_TEST_POSIX_MOCK */
