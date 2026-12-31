/*
 * Tier 1 POSIX runtime mock tests for ffi/linux/dracua_linux_posix.c.
 *
 * Compiles the real Linux body of dracua_linux_posix.c on macOS and Linux against
 * in-memory fake dlopen/dlsym handles for libdbus-1.so.3, libX11.so.6, libXtst.so.6,
 * and libXi.so.6 under ASan + UBSan.
 * Touches no real display server, D-Bus service, or desktop window.
 */
/* glibc hides clock_gettime and nanosleep under strict -std=c11 unless POSIX is asked for first. */
#if defined(__linux__) && !defined(_GNU_SOURCE) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#define DRACUA_LINUX_TEST_POSIX_MOCK 1

#include "dracua_linux_core.c"
#include "dracua_linux_posix.c"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- test harness */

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

/* ---------------------------------------------------------------- mock D-Bus types */

struct DBusConnection {
    int is_session;
    int closed;
    char address[128];
};

typedef enum mock_dbus_reply_kind {
    MOCK_DBUS_REPLY_NONE = 0,
    MOCK_DBUS_REPLY_BOOL = 1,
    MOCK_DBUS_REPLY_VARIANT_U32 = 2
} mock_dbus_reply_kind_t;

struct DBusMessage {
    char destination[128];
    char path[128];
    char iface[128];
    char method[128];
    char arg0[128];
    char arg1[128];
    int arg_count;
    int auto_start; /* libdbus defaults to 1: the bus may start the destination service. */

    mock_dbus_reply_kind_t reply_kind;
    uint32_t bool_val;
    uint32_t u32_val;
};

/* ---------------------------------------------------------------- mock state */

typedef enum mock_ev_kind {
    MOCK_EV_MOTION = 1,
    MOCK_EV_BUTTON = 2,
    MOCK_EV_KEY = 3
} mock_ev_kind_t;

typedef struct mock_ev {
    mock_ev_kind_t kind;
    int a;
    int b;
} mock_ev_t;

typedef struct mock_posix_state {
    const char *env_wayland;
    const char *env_display;
    const char *env_xdg_session;
    const char *env_xvfb;
    const char *env_atspi;

    int have_dbus;
    int have_x11;
    int have_xtst;
    int have_xi;

    /* D-Bus mock configuration. */
    int dbus_bus_get_fail;
    int dbus_own_a11y_bus;
    int dbus_own_portal_desktop;
    uint32_t dbus_ver_remote_desktop;
    uint32_t dbus_ver_screencast;
    uint32_t dbus_ver_input_capture;
    const char *dbus_error_on_portal_iface;

    /* D-Bus mock call counters. */
    int dbus_bus_get_calls;
    int dbus_open_private_calls;
    int dbus_conn_set_exit_calls;
    int dbus_conn_close_calls;
    int dbus_conn_unref_calls;
    int dbus_error_free_calls;
    int dbus_send_calls;
    int dbus_name_has_owner_calls;
    int dbus_name_has_owner_a11y_calls;
    int dbus_name_has_owner_portal_calls;
    int dbus_portal_get_version_calls;
    int dbus_portal_get_rd_calls;
    int dbus_portal_get_sc_calls;
    int dbus_portal_get_ic_calls;
    int dbus_activating_method_calls;
    int dbus_set_auto_start_calls;
    int dbus_portal_auto_start_sends;
    int dbus_live_messages;
    int dbus_live_connections;

    /* X11 / XTest / Xi mock configuration and counters. */
    X11Window root_win;
    X11Window target_win;
    X11Window active_win;
    int active_fmt;

    long target_pid;
    int target_pid_fmt;

    int attr_x;
    int attr_y;
    int attr_w;
    int attr_h;

    int root_x;
    int root_y;
    int translate_fail;

    int move_resize_calls;
    int move_resize_x11_error;
    int move_resize_ignored;     /* the window manager keeps the old frame */
    int move_resize_lag_reads;   /* reads that still see the old frame after a move */
    int move_resize_pending;
    int fail_attrs_after_move;
    int has_frame_extents;
    int frame_extents_fmt;
    unsigned long frame_extents_nitems;
    long frame_ext_left;
    long frame_ext_right;
    long frame_ext_top;
    long frame_ext_bottom;
    int move_resize_extra_offset_x;
    int move_resize_extra_offset_y;
    X11Window last_mr_win;
    int last_mr_x;
    int last_mr_y;
    unsigned int last_mr_w;
    unsigned int last_mr_h;

    const char *unmappable_keysym;
    int x11_error_on_event_index; /* -1 = none */

    X11ErrorHandler error_handler;

    mock_ev_t events[64];
    int event_count;
} mock_posix_state_t;

static mock_posix_state_t g_mock;

/* Fake opaque handles returned by mock dlopen. */
static int g_handle_dbus_tag = 10;
static int g_handle_x11_tag = 1;
static int g_handle_xtst_tag = 2;
static int g_handle_xi_tag = 3;
static int g_fake_display_obj = 99;

/* Fake atoms. */
#define ATOM_CLIENT_LIST 101ul
#define ATOM_WM_PID 102ul
#define ATOM_ACTIVE_WINDOW 103ul
#define ATOM_FRAME_EXTENTS 104ul

/* Fake keysyms / keycodes. */
#define KS_SUPER 0xFFEBul
#define KS_SHIFT 0xFFE1ul
#define KS_ALT 0xFFE9ul
#define KS_CTRL 0xFFE3ul
#define KS_C 0x0063ul
#define KS_Z 0x007Aul

#define KC_SUPER 133u
#define KC_SHIFT 50u
#define KC_ALT 64u
#define KC_CTRL 37u
#define KC_C 54u
#define KC_Z 52u

static void mock_copy_str(char *dst, size_t cap, const char *src) {
    if (cap == 0u) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= cap) {
        len = cap - 1u;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void mock_reset(void) {
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.env_display = ":0";
    g_mock.env_xdg_session = "x11";
    g_mock.have_dbus = 1;
    g_mock.have_x11 = 1;
    g_mock.have_xtst = 1;
    g_mock.have_xi = 1;

    g_mock.dbus_own_a11y_bus = 1;
    g_mock.dbus_own_portal_desktop = 1;
    g_mock.dbus_ver_remote_desktop = 2u;
    g_mock.dbus_ver_screencast = 5u;
    g_mock.dbus_ver_input_capture = 1u;

    g_mock.root_win = 0x100ul;
    g_mock.target_win = 0x2001ul;
    g_mock.active_win = 0x2001ul;
    g_mock.active_fmt = 32;

    g_mock.target_pid = 4242;
    g_mock.target_pid_fmt = 32;
    g_mock.frame_extents_fmt = 32;
    g_mock.frame_extents_nitems = 4ul;

    g_mock.attr_x = 5;
    g_mock.attr_y = 25;
    g_mock.attr_w = 800;
    g_mock.attr_h = 600;

    g_mock.root_x = 300;
    g_mock.root_y = 400;
    g_mock.translate_fail = 0;

    g_mock.unmappable_keysym = NULL;
    g_mock.x11_error_on_event_index = -1;
    g_mock.error_handler = NULL;
    g_mock.event_count = 0;

    dracua_posix_test_reset();
}

static void mock_record_ev(mock_ev_kind_t kind, int a, int b) {
    if (g_mock.event_count < 64) {
        g_mock.events[g_mock.event_count].kind = kind;
        g_mock.events[g_mock.event_count].a = a;
        g_mock.events[g_mock.event_count].b = b;
        g_mock.event_count++;
    }
    if (g_mock.x11_error_on_event_index >= 0 &&
        g_mock.event_count - 1 == g_mock.x11_error_on_event_index &&
        g_mock.error_handler != NULL) {
        g_mock.error_handler((X11Display *)&g_fake_display_obj, NULL);
    }
}

/* ---------------------------------------------------------------- mock libdbus-1.so.3 */

static void mock_dbus_error_init(DBusError *err) {
    if (err != NULL) {
        memset(err, 0, sizeof(*err));
    }
}

static void mock_dbus_error_free(DBusError *err) {
    g_mock.dbus_error_free_calls++;
    if (err != NULL) {
        memset(err, 0, sizeof(*err));
    }
}

static int mock_dbus_error_is_set(const DBusError *err) {
    return (err != NULL && err->name != NULL) ? 1 : 0;
}

static DBusConnection *mock_dbus_bus_get_private(int bus_type, DBusError *err) {
    g_mock.dbus_bus_get_calls++;
    if (bus_type != DRACUA_DBUS_BUS_SESSION || g_mock.dbus_bus_get_fail != 0) {
        if (err != NULL) {
            err->name = "org.freedesktop.DBus.Error.NoServer";
            err->message = "mock session bus unavailable";
        }
        return NULL;
    }
    DBusConnection *conn = (DBusConnection *)calloc(1u, sizeof(DBusConnection));
    if (conn == NULL) {
        return NULL;
    }
    conn->is_session = 1;
    g_mock.dbus_live_connections++;
    return conn;
}

static DBusConnection *mock_dbus_connection_open_private(const char *address, DBusError *err) {
    g_mock.dbus_open_private_calls++;
    if (address == NULL || address[0] == '\0') {
        if (err != NULL) {
            err->name = "org.freedesktop.DBus.Error.BadAddress";
            err->message = "empty address";
        }
        return NULL;
    }
    DBusConnection *conn = (DBusConnection *)calloc(1u, sizeof(DBusConnection));
    if (conn == NULL) {
        return NULL;
    }
    conn->is_session = 0;
    mock_copy_str(conn->address, sizeof(conn->address), address);
    g_mock.dbus_live_connections++;
    return conn;
}

static int mock_dbus_bus_register(DBusConnection *conn, DBusError *err) {
    (void)err;
    return (conn != NULL) ? 1 : 0;
}

static void mock_dbus_connection_set_exit_on_disconnect(DBusConnection *conn, int exit_on_disc) {
    (void)conn;
    (void)exit_on_disc;
    g_mock.dbus_conn_set_exit_calls++;
}

static void mock_dbus_connection_close(DBusConnection *conn) {
    g_mock.dbus_conn_close_calls++;
    if (conn != NULL) {
        conn->closed = 1;
    }
}

static void mock_dbus_connection_unref(DBusConnection *conn) {
    g_mock.dbus_conn_unref_calls++;
    if (conn != NULL) {
        g_mock.dbus_live_connections--;
        free(conn);
    }
}

static DBusMessage *mock_dbus_message_new_method_call(const char *dest, const char *path,
                                                      const char *iface, const char *method) {
    DBusMessage *msg = (DBusMessage *)calloc(1u, sizeof(DBusMessage));
    if (msg == NULL) {
        return NULL;
    }
    mock_copy_str(msg->destination, sizeof(msg->destination), dest);
    mock_copy_str(msg->path, sizeof(msg->path), path);
    mock_copy_str(msg->iface, sizeof(msg->iface), iface);
    mock_copy_str(msg->method, sizeof(msg->method), method);
    msg->auto_start = 1;
    g_mock.dbus_live_messages++;

    /* Track any service-activating or consent-prompting portal method calls. */
    if (method != NULL &&
        (strcmp(method, "StartServiceByName") == 0 || strcmp(method, "CreateSession") == 0 ||
         strcmp(method, "Start") == 0 || strcmp(method, "SelectDevices") == 0 ||
         strcmp(method, "SelectSources") == 0)) {
        g_mock.dbus_activating_method_calls++;
    }
    return msg;
}

static void mock_dbus_message_set_auto_start(DBusMessage *msg, int auto_start) {
    g_mock.dbus_set_auto_start_calls++;
    if (msg != NULL) {
        msg->auto_start = auto_start;
    }
}

static int mock_dbus_message_append_args(DBusMessage *msg, int first_arg_type, ...) {
    if (msg == NULL) {
        return 0;
    }
    va_list ap;
    va_start(ap, first_arg_type);
    int arg_type = first_arg_type;
    while (arg_type != DRACUA_DBUS_TYPE_INVALID) {
        if (arg_type == DRACUA_DBUS_TYPE_STRING) {
            const char **str_ptr = va_arg(ap, const char **);
            const char *val = (str_ptr != NULL && *str_ptr != NULL) ? *str_ptr : "";
            if (msg->arg_count == 0) {
                mock_copy_str(msg->arg0, sizeof(msg->arg0), val);
            } else if (msg->arg_count == 1) {
                mock_copy_str(msg->arg1, sizeof(msg->arg1), val);
            }
            msg->arg_count++;
        } else {
            va_end(ap);
            return 0;
        }
        arg_type = va_arg(ap, int);
    }
    va_end(ap);
    return 1;
}

static DBusMessage *mock_dbus_connection_send_with_reply_and_block(DBusConnection *conn,
                                                                   DBusMessage *msg, int timeout_ms,
                                                                   DBusError *err) {
    (void)timeout_ms;
    g_mock.dbus_send_calls++;
    if (conn == NULL || msg == NULL) {
        if (err != NULL) {
            err->name = "org.freedesktop.DBus.Error.InvalidArgs";
            err->message = "null connection or message";
        }
        return NULL;
    }

    if (strcmp(msg->destination, "org.freedesktop.DBus") == 0 &&
        strcmp(msg->path, "/org/freedesktop/DBus") == 0 &&
        strcmp(msg->iface, "org.freedesktop.DBus") == 0 &&
        strcmp(msg->method, "NameHasOwner") == 0) {
        g_mock.dbus_name_has_owner_calls++;
        uint32_t owned = 0u;
        if (strcmp(msg->arg0, "org.a11y.Bus") == 0) {
            g_mock.dbus_name_has_owner_a11y_calls++;
            owned = (g_mock.dbus_own_a11y_bus != 0) ? 1u : 0u;
        } else if (strcmp(msg->arg0, "org.freedesktop.portal.Desktop") == 0) {
            g_mock.dbus_name_has_owner_portal_calls++;
            owned = (g_mock.dbus_own_portal_desktop != 0) ? 1u : 0u;
        }
        DBusMessage *reply = (DBusMessage *)calloc(1u, sizeof(DBusMessage));
        if (reply == NULL) {
            return NULL;
        }
        reply->reply_kind = MOCK_DBUS_REPLY_BOOL;
        reply->bool_val = owned;
        g_mock.dbus_live_messages++;
        return reply;
    }

    if (strcmp(msg->destination, "org.freedesktop.portal.Desktop") == 0 &&
        strcmp(msg->path, "/org/freedesktop/portal/desktop") == 0 &&
        strcmp(msg->iface, "org.freedesktop.DBus.Properties") == 0 &&
        strcmp(msg->method, "Get") == 0 && strcmp(msg->arg1, "version") == 0) {
        g_mock.dbus_portal_get_version_calls++;
        if (msg->auto_start != 0) {
            g_mock.dbus_portal_auto_start_sends++;
        }
        if (g_mock.dbus_error_on_portal_iface != NULL &&
            strcmp(msg->arg0, g_mock.dbus_error_on_portal_iface) == 0) {
            if (err != NULL) {
                err->name = "org.freedesktop.DBus.Error.UnknownProperty";
                err->message = "mock portal property error";
            }
            return NULL;
        }
        uint32_t ver = 0u;
        if (strcmp(msg->arg0, "org.freedesktop.portal.RemoteDesktop") == 0) {
            g_mock.dbus_portal_get_rd_calls++;
            ver = g_mock.dbus_ver_remote_desktop;
        } else if (strcmp(msg->arg0, "org.freedesktop.portal.ScreenCast") == 0) {
            g_mock.dbus_portal_get_sc_calls++;
            ver = g_mock.dbus_ver_screencast;
        } else if (strcmp(msg->arg0, "org.freedesktop.portal.InputCapture") == 0) {
            g_mock.dbus_portal_get_ic_calls++;
            ver = g_mock.dbus_ver_input_capture;
        }
        DBusMessage *reply = (DBusMessage *)calloc(1u, sizeof(DBusMessage));
        if (reply == NULL) {
            return NULL;
        }
        reply->reply_kind = MOCK_DBUS_REPLY_VARIANT_U32;
        reply->u32_val = ver;
        g_mock.dbus_live_messages++;
        return reply;
    }

    if (err != NULL) {
        err->name = "org.freedesktop.DBus.Error.UnknownMethod";
        err->message = "unexpected mock D-Bus method";
    }
    return NULL;
}

static void mock_dbus_message_unref(DBusMessage *msg) {
    if (msg != NULL) {
        g_mock.dbus_live_messages--;
        free(msg);
    }
}

static int mock_dbus_message_iter_init(DBusMessage *msg, DBusMessageIter *iter) {
    if (msg == NULL || iter == NULL) {
        return 0;
    }
    memset(iter, 0, sizeof(*iter));
    iter->dummy1 = msg;
    iter->dummy4 = 0; /* top-level argument */
    return (msg->reply_kind != MOCK_DBUS_REPLY_NONE) ? 1 : 0;
}

static int mock_dbus_message_iter_get_arg_type(DBusMessageIter *iter) {
    if (iter == NULL || iter->dummy1 == NULL) {
        return DRACUA_DBUS_TYPE_INVALID;
    }
    const DBusMessage *msg = (const DBusMessage *)iter->dummy1;
    if (msg->reply_kind == MOCK_DBUS_REPLY_BOOL && iter->dummy4 == 0) {
        return DRACUA_DBUS_TYPE_BOOLEAN;
    }
    if (msg->reply_kind == MOCK_DBUS_REPLY_VARIANT_U32) {
        if (iter->dummy4 == 0) {
            return DRACUA_DBUS_TYPE_VARIANT;
        }
        if (iter->dummy4 == 1) {
            return DRACUA_DBUS_TYPE_UINT32;
        }
    }
    return DRACUA_DBUS_TYPE_INVALID;
}

static void mock_dbus_message_iter_get_basic(DBusMessageIter *iter, void *value) {
    if (iter == NULL || iter->dummy1 == NULL || value == NULL) {
        return;
    }
    const DBusMessage *msg = (const DBusMessage *)iter->dummy1;
    if (msg->reply_kind == MOCK_DBUS_REPLY_BOOL && iter->dummy4 == 0) {
        *(uint32_t *)value = msg->bool_val;
    } else if (msg->reply_kind == MOCK_DBUS_REPLY_VARIANT_U32 && iter->dummy4 == 1) {
        *(uint32_t *)value = msg->u32_val;
    }
}

static void mock_dbus_message_iter_recurse(DBusMessageIter *iter, DBusMessageIter *sub) {
    if (iter == NULL || sub == NULL) {
        return;
    }
    memset(sub, 0, sizeof(*sub));
    sub->dummy1 = iter->dummy1;
    sub->dummy4 = iter->dummy4 + 1;
}

static int mock_dbus_message_iter_next(DBusMessageIter *iter) {
    (void)iter;
    return 0;
}

/* ---------------------------------------------------------------- mock X11 / XTest / Xi */

static X11Display *mock_XOpenDisplay(const char *name) {
    (void)name;
    if (g_mock.env_display == NULL || g_mock.env_display[0] == '\0') {
        return NULL;
    }
    return (X11Display *)&g_fake_display_obj;
}

static int mock_XCloseDisplay(X11Display *dpy) {
    (void)dpy;
    return 0;
}

static X11ErrorHandler mock_XSetErrorHandler(X11ErrorHandler h) {
    X11ErrorHandler prev = g_mock.error_handler;
    g_mock.error_handler = h;
    return prev;
}

static X11Window mock_XDefaultRootWindow(X11Display *dpy) {
    (void)dpy;
    return g_mock.root_win;
}

static int mock_XDefaultScreen(X11Display *dpy) {
    (void)dpy;
    return 0;
}

static int mock_XDisplayWidth(X11Display *dpy, int scr) {
    (void)dpy;
    (void)scr;
    return 1920;
}

static int mock_XDisplayHeight(X11Display *dpy, int scr) {
    (void)dpy;
    (void)scr;
    return 1080;
}

static X11Atom mock_XInternAtom(X11Display *dpy, const char *name, int only_if_exists) {
    (void)dpy;
    (void)only_if_exists;
    if (strcmp(name, "_NET_CLIENT_LIST_STACKING") == 0) {
        return ATOM_CLIENT_LIST;
    }
    if (strcmp(name, "_NET_WM_PID") == 0) {
        return ATOM_WM_PID;
    }
    if (strcmp(name, "_NET_ACTIVE_WINDOW") == 0) {
        return ATOM_ACTIVE_WINDOW;
    }
    if (strcmp(name, "_NET_FRAME_EXTENTS") == 0) {
        return ATOM_FRAME_EXTENTS;
    }
    return 0ul;
}

static int mock_XGetWindowProperty(X11Display *dpy, X11Window w, X11Atom prop, long offset,
                                   long length, int del, X11Atom req_type, X11Atom *actual_type,
                                   int *actual_fmt, unsigned long *nitems,
                                   unsigned long *bytes_after, unsigned char **data) {
    (void)dpy;
    (void)offset;
    (void)length;
    (void)del;
    (void)req_type;
    *actual_type = 0ul;
    *actual_fmt = 0;
    *nitems = 0ul;
    *bytes_after = 0ul;
    *data = NULL;

    if (w == g_mock.root_win && prop == ATOM_CLIENT_LIST) {
        unsigned long *buf = (unsigned long *)malloc(sizeof(unsigned long));
        if (buf == NULL) {
            return 1;
        }
        buf[0] = g_mock.target_win;
        *actual_type = 33ul;
        *actual_fmt = 32;
        *nitems = 1ul;
        *data = (unsigned char *)buf;
        return 0;
    }
    if (w == g_mock.root_win && prop == ATOM_ACTIVE_WINDOW) {
        if (g_mock.active_fmt == 32) {
            unsigned long *buf = (unsigned long *)malloc(sizeof(unsigned long));
            if (buf == NULL) {
                return 1;
            }
            buf[0] = g_mock.active_win;
            *actual_type = 33ul;
            *actual_fmt = 32;
            *nitems = 1ul;
            *data = (unsigned char *)buf;
            return 0;
        }
        /* Allocate only 1 byte (fmt 8) or 2 bytes (fmt 16) so ASan catches any unsafe 8-byte read. */
        size_t sz = (g_mock.active_fmt == 16) ? 2u : 1u;
        uint8_t *small = (uint8_t *)malloc(sz);
        if (small == NULL) {
            return 1;
        }
        small[0] = 0x42u;
        if (sz > 1u) {
            small[1] = 0x20u;
        }
        *actual_type = 33ul;
        *actual_fmt = g_mock.active_fmt;
        *nitems = 1ul;
        *data = small;
        return 0;
    }
    if (w == g_mock.target_win && prop == ATOM_WM_PID) {
        if (g_mock.target_pid_fmt == 32) {
            long *buf = (long *)malloc(sizeof(long));
            if (buf == NULL) {
                return 1;
            }
            buf[0] = g_mock.target_pid;
            *actual_type = 6ul;
            *actual_fmt = 32;
            *nitems = 1ul;
            *data = (unsigned char *)buf;
            return 0;
        }
        /* Allocate only 2 bytes for format 8/16 so ASan catches any unsafe 8-byte long read! */
        uint8_t *small = (uint8_t *)malloc(2u);
        if (small == NULL) {
            return 1;
        }
        small[0] = 1u;
        small[1] = 2u;
        *actual_type = 6ul;
        *actual_fmt = g_mock.target_pid_fmt;
        *nitems = 1ul;
        *data = small;
        return 0;
    }
    if (w == g_mock.target_win && prop == ATOM_FRAME_EXTENTS && g_mock.has_frame_extents != 0) {
        if (g_mock.frame_extents_fmt == 32) {
            unsigned long count = g_mock.frame_extents_nitems;
            size_t alloc_count = (count > 0ul) ? (size_t)count : 1u;
            long *buf = (long *)calloc(alloc_count, sizeof(long));
            if (buf == NULL) {
                return 1;
            }
            if (count > 0ul) buf[0] = g_mock.frame_ext_left;
            if (count > 1ul) buf[1] = g_mock.frame_ext_right;
            if (count > 2ul) buf[2] = g_mock.frame_ext_top;
            if (count > 3ul) buf[3] = g_mock.frame_ext_bottom;
            *actual_type = 6ul;
            *actual_fmt = 32;
            *nitems = count;
            *data = (unsigned char *)buf;
            return 0;
        }
        /* Small allocation for format 8/16 so ASan traps any unsafe 4*sizeof(long) read. */
        size_t sz = (g_mock.frame_extents_fmt == 16) ? 2u : 1u;
        uint8_t *small = (uint8_t *)malloc(sz);
        if (small == NULL) {
            return 1;
        }
        small[0] = 4u;
        if (sz > 1u) {
            small[1] = 28u;
        }
        *actual_type = 6ul;
        *actual_fmt = g_mock.frame_extents_fmt;
        *nitems = g_mock.frame_extents_nitems;
        *data = small;
        return 0;
    }
    return 1;
}

static void mock_apply_pending_move(void) {
    if (g_mock.move_resize_pending == 0) {
        return;
    }
    if (g_mock.move_resize_lag_reads > 0) {
        g_mock.move_resize_lag_reads--;
        return;
    }
    g_mock.move_resize_pending = 0;
    g_mock.root_x = g_mock.last_mr_x + g_mock.move_resize_extra_offset_x;
    g_mock.root_y = g_mock.last_mr_y + g_mock.move_resize_extra_offset_y;
    if (g_mock.has_frame_extents != 0 && g_mock.frame_extents_fmt == 32 &&
        g_mock.frame_extents_nitems >= 4ul && g_mock.frame_ext_left >= 0 &&
        g_mock.frame_ext_top >= 0) {
        g_mock.root_x += (int)g_mock.frame_ext_left;
        g_mock.root_y += (int)g_mock.frame_ext_top;
    }
    g_mock.attr_w = (int)g_mock.last_mr_w;
    g_mock.attr_h = (int)g_mock.last_mr_h;
}

static int mock_XGetWindowAttributes(X11Display *dpy, X11Window w, X11WindowAttributes *attrs) {
    (void)dpy;
    if (w != g_mock.target_win ||
        (g_mock.fail_attrs_after_move != 0 && g_mock.move_resize_calls > 0)) {
        return 0;
    }
    mock_apply_pending_move();
    memset(attrs, 0, sizeof(*attrs));
    attrs->x = g_mock.attr_x;
    attrs->y = g_mock.attr_y;
    attrs->width = g_mock.attr_w;
    attrs->height = g_mock.attr_h;
    attrs->root = g_mock.root_win;
    attrs->map_state = 2; /* IsViewable */
    return 1;
}

static int mock_XTranslateCoordinates(X11Display *dpy, X11Window src_w, X11Window dest_w,
                                      int src_x, int src_y, int *dest_x, int *dest_y,
                                      X11Window *child) {
    (void)dpy;
    (void)dest_w;
    if (src_w != g_mock.target_win || g_mock.translate_fail != 0) {
        return 0;
    }
    *dest_x = g_mock.root_x + src_x;
    *dest_y = g_mock.root_y + src_y;
    if (child != NULL) {
        *child = 0ul;
    }
    return 1;
}

static int mock_XMoveResizeWindow(X11Display *dpy, X11Window w, int x, int y, unsigned int width,
                                  unsigned int height) {
    g_mock.move_resize_calls++;
    g_mock.last_mr_win = w;
    g_mock.last_mr_x = x;
    g_mock.last_mr_y = y;
    g_mock.last_mr_w = width;
    g_mock.last_mr_h = height;
    if (g_mock.move_resize_x11_error != 0 && g_mock.error_handler != NULL) {
        g_mock.error_handler(dpy, NULL);
    } else if (g_mock.move_resize_ignored == 0) {
        g_mock.move_resize_pending = 1;
    }
    return 1;
}

static int mock_XFlush(X11Display *dpy) {
    (void)dpy;
    return 0;
}

static int mock_XSync(X11Display *dpy, int discard) {
    (void)dpy;
    (void)discard;
    return 0;
}

static int mock_XFree(void *ptr) {
    free(ptr);
    return 0;
}

static unsigned long mock_XStringToKeysym(const char *s) {
    if (s == NULL) {
        return 0ul;
    }
    if (g_mock.unmappable_keysym != NULL && strcmp(s, g_mock.unmappable_keysym) == 0) {
        return 0ul;
    }
    if (strcmp(s, "Super_L") == 0) {
        return KS_SUPER;
    }
    if (strcmp(s, "Shift_L") == 0) {
        return KS_SHIFT;
    }
    if (strcmp(s, "Alt_L") == 0) {
        return KS_ALT;
    }
    if (strcmp(s, "Control_L") == 0) {
        return KS_CTRL;
    }
    if (strcmp(s, "c") == 0) {
        return KS_C;
    }
    if (strcmp(s, "z") == 0) {
        return KS_Z;
    }
    return 0ul;
}

static unsigned int mock_XKeysymToKeycode(X11Display *dpy, unsigned long ks) {
    (void)dpy;
    if (ks == KS_SUPER) {
        return KC_SUPER;
    }
    if (ks == KS_SHIFT) {
        return KC_SHIFT;
    }
    if (ks == KS_ALT) {
        return KC_ALT;
    }
    if (ks == KS_CTRL) {
        return KC_CTRL;
    }
    if (ks == KS_C) {
        return KC_C;
    }
    if (ks == KS_Z) {
        return KC_Z;
    }
    return 0u;
}

static int mock_XTestQueryExtension(X11Display *dpy, int *ev, int *er, int *maj, int *min) {
    (void)dpy;
    *ev = 0;
    *er = 0;
    *maj = 2;
    *min = 2;
    return 1;
}

static int mock_XTestFakeMotionEvent(X11Display *dpy, int scr, int x, int y, unsigned long delay) {
    (void)dpy;
    (void)scr;
    (void)delay;
    mock_record_ev(MOCK_EV_MOTION, x, y);
    return 1;
}

static int mock_XTestFakeButtonEvent(X11Display *dpy, unsigned int btn, int is_press,
                                     unsigned long delay) {
    (void)dpy;
    (void)delay;
    mock_record_ev(MOCK_EV_BUTTON, (int)btn, is_press);
    return 1;
}

static int mock_XTestFakeKeyEvent(X11Display *dpy, unsigned int kc, int is_press,
                                  unsigned long delay) {
    (void)dpy;
    (void)delay;
    mock_record_ev(MOCK_EV_KEY, (int)kc, is_press);
    return 1;
}

static int mock_XIQueryVersion(X11Display *dpy, int *maj, int *min) {
    (void)dpy;
    *maj = 2;
    *min = 3;
    return 0;
}

/* ---------------------------------------------------------------- mock dlopen / dlsym / getenv */

static void *dracua_mock_dlopen(const char *filename, int flag) {
    (void)flag;
    if (filename == NULL) {
        return NULL;
    }
    if (strcmp(filename, "libdbus-1.so.3") == 0) {
        return g_mock.have_dbus ? &g_handle_dbus_tag : NULL;
    }
    if (strcmp(filename, "libX11.so.6") == 0) {
        return g_mock.have_x11 ? &g_handle_x11_tag : NULL;
    }
    if (strcmp(filename, "libXtst.so.6") == 0) {
        return g_mock.have_xtst ? &g_handle_xtst_tag : NULL;
    }
    if (strcmp(filename, "libXi.so.6") == 0) {
        return g_mock.have_xi ? &g_handle_xi_tag : NULL;
    }
    return NULL;
}

static void *dracua_mock_dlsym(void *handle, const char *symbol) {
    if (handle == NULL || symbol == NULL) {
        return NULL;
    }
    if (handle == &g_handle_dbus_tag) {
        if (strcmp(symbol, "dbus_error_init") == 0) return (void *)mock_dbus_error_init;
        if (strcmp(symbol, "dbus_error_free") == 0) return (void *)mock_dbus_error_free;
        if (strcmp(symbol, "dbus_error_is_set") == 0) return (void *)mock_dbus_error_is_set;
        if (strcmp(symbol, "dbus_bus_get_private") == 0) return (void *)mock_dbus_bus_get_private;
        if (strcmp(symbol, "dbus_connection_open_private") == 0)
            return (void *)mock_dbus_connection_open_private;
        if (strcmp(symbol, "dbus_bus_register") == 0) return (void *)mock_dbus_bus_register;
        if (strcmp(symbol, "dbus_connection_set_exit_on_disconnect") == 0)
            return (void *)mock_dbus_connection_set_exit_on_disconnect;
        if (strcmp(symbol, "dbus_connection_close") == 0) return (void *)mock_dbus_connection_close;
        if (strcmp(symbol, "dbus_connection_unref") == 0) return (void *)mock_dbus_connection_unref;
        if (strcmp(symbol, "dbus_message_new_method_call") == 0)
            return (void *)mock_dbus_message_new_method_call;
        if (strcmp(symbol, "dbus_message_set_auto_start") == 0)
            return (void *)mock_dbus_message_set_auto_start;
        if (strcmp(symbol, "dbus_message_append_args") == 0)
            return (void *)mock_dbus_message_append_args;
        if (strcmp(symbol, "dbus_connection_send_with_reply_and_block") == 0)
            return (void *)mock_dbus_connection_send_with_reply_and_block;
        if (strcmp(symbol, "dbus_message_unref") == 0) return (void *)mock_dbus_message_unref;
        if (strcmp(symbol, "dbus_message_iter_init") == 0)
            return (void *)mock_dbus_message_iter_init;
        if (strcmp(symbol, "dbus_message_iter_get_arg_type") == 0)
            return (void *)mock_dbus_message_iter_get_arg_type;
        if (strcmp(symbol, "dbus_message_iter_get_basic") == 0)
            return (void *)mock_dbus_message_iter_get_basic;
        if (strcmp(symbol, "dbus_message_iter_recurse") == 0)
            return (void *)mock_dbus_message_iter_recurse;
        if (strcmp(symbol, "dbus_message_iter_next") == 0)
            return (void *)mock_dbus_message_iter_next;
    } else if (handle == &g_handle_x11_tag) {
        if (strcmp(symbol, "XOpenDisplay") == 0) return (void *)mock_XOpenDisplay;
        if (strcmp(symbol, "XCloseDisplay") == 0) return (void *)mock_XCloseDisplay;
        if (strcmp(symbol, "XSetErrorHandler") == 0) return (void *)mock_XSetErrorHandler;
        if (strcmp(symbol, "XDefaultRootWindow") == 0) return (void *)mock_XDefaultRootWindow;
        if (strcmp(symbol, "XDefaultScreen") == 0) return (void *)mock_XDefaultScreen;
        if (strcmp(symbol, "XDisplayWidth") == 0) return (void *)mock_XDisplayWidth;
        if (strcmp(symbol, "XDisplayHeight") == 0) return (void *)mock_XDisplayHeight;
        if (strcmp(symbol, "XInternAtom") == 0) return (void *)mock_XInternAtom;
        if (strcmp(symbol, "XGetWindowProperty") == 0) return (void *)mock_XGetWindowProperty;
        if (strcmp(symbol, "XGetWindowAttributes") == 0) return (void *)mock_XGetWindowAttributes;
        if (strcmp(symbol, "XTranslateCoordinates") == 0) return (void *)mock_XTranslateCoordinates;
        if (strcmp(symbol, "XMoveResizeWindow") == 0) return (void *)mock_XMoveResizeWindow;
        if (strcmp(symbol, "XFlush") == 0) return (void *)mock_XFlush;
        if (strcmp(symbol, "XSync") == 0) return (void *)mock_XSync;
        if (strcmp(symbol, "XFree") == 0) return (void *)mock_XFree;
        if (strcmp(symbol, "XStringToKeysym") == 0) return (void *)mock_XStringToKeysym;
        if (strcmp(symbol, "XKeysymToKeycode") == 0) return (void *)mock_XKeysymToKeycode;
    } else if (handle == &g_handle_xtst_tag) {
        if (strcmp(symbol, "XTestQueryExtension") == 0) return (void *)mock_XTestQueryExtension;
        if (strcmp(symbol, "XTestFakeMotionEvent") == 0) return (void *)mock_XTestFakeMotionEvent;
        if (strcmp(symbol, "XTestFakeButtonEvent") == 0) return (void *)mock_XTestFakeButtonEvent;
        if (strcmp(symbol, "XTestFakeKeyEvent") == 0) return (void *)mock_XTestFakeKeyEvent;
    } else if (handle == &g_handle_xi_tag) {
        if (strcmp(symbol, "XIQueryVersion") == 0) return (void *)mock_XIQueryVersion;
    }
    return NULL;
}

static const char *dracua_mock_getenv(const char *name) {
    if (name == NULL) {
        return NULL;
    }
    if (strcmp(name, "WAYLAND_DISPLAY") == 0) return g_mock.env_wayland;
    if (strcmp(name, "DISPLAY") == 0) return g_mock.env_display;
    if (strcmp(name, "XDG_SESSION_TYPE") == 0) return g_mock.env_xdg_session;
    if (strcmp(name, "DRACUA_XVFB") == 0) return g_mock.env_xvfb;
    if (strcmp(name, "AT_SPI_BUS_ADDRESS") == 0) return g_mock.env_atspi;
    return NULL;
}

/* ---------------------------------------------------------------- tests */

static void test_b1_password_role_constant(void) {
    CHECK(DRACUA_LINUX_ATSPI_ROLE_PASSWORD_TEXT == 40u);
    CHECK(dracua_linux_should_redact_node(40u, 0u, "PIN", 0) == 1);
    CHECK(dracua_linux_should_redact_node(26u, 0u, "Home", 0) == 0);
}

static void test_dbus_non_activating_probes_and_doctor(void) {
    /* Present case: org.a11y.Bus and org.freedesktop.portal.Desktop are owned. */
    mock_reset();
    g_mock.env_atspi = NULL;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.dbus_own_portal_desktop = 1;
    g_mock.dbus_ver_remote_desktop = 2u;
    g_mock.dbus_ver_screencast = 5u;
    g_mock.dbus_ver_input_capture = 1u;

    dracua_linux_doctor_t doc;
    uint8_t facts[512];
    uint64_t flen = 0u;
    CHECK(dracua_linux_doctor_probe(&doc, facts, sizeof(facts) - 1u, &flen) == DRACUA_LINUX_OK);
    facts[flen] = '\0';
    CHECK(strstr((const char *)facts, "\"dbus_loaded\":true") != NULL);
    CHECK(doc.atspi_bus_reachable == 1);
    CHECK(doc.portal_desktop_owned == 1);
    CHECK(doc.remote_desktop_version == 2);
    CHECK(doc.screencast_version == 5);
    CHECK(doc.input_capture_version == 1);

    /* Call counters prove both probe helpers and doctor_probe's D-Bus branch executed. */
    CHECK(g_mock.dbus_bus_get_calls == 1);
    CHECK(g_mock.dbus_conn_set_exit_calls == 1);
    CHECK(g_mock.dbus_conn_close_calls == 1);
    CHECK(g_mock.dbus_conn_unref_calls == 1);
    CHECK(g_mock.dbus_name_has_owner_calls == 2);
    CHECK(g_mock.dbus_name_has_owner_a11y_calls == 1);
    CHECK(g_mock.dbus_name_has_owner_portal_calls == 1);
    CHECK(g_mock.dbus_portal_get_version_calls == 3);
    CHECK(g_mock.dbus_portal_get_rd_calls == 1);
    CHECK(g_mock.dbus_portal_get_sc_calls == 1);
    CHECK(g_mock.dbus_portal_get_ic_calls == 1);
    /* Every portal version read turns auto-start off, so an exiting portal is never restarted. */
    CHECK(g_mock.dbus_set_auto_start_calls == 3);
    CHECK(g_mock.dbus_portal_auto_start_sends == 0);
    CHECK(g_mock.dbus_activating_method_calls == 0);
    CHECK(g_mock.dbus_live_messages == 0);
    CHECK(g_mock.dbus_live_connections == 0);

    /* Absent case: neither org.a11y.Bus nor org.freedesktop.portal.Desktop is owned. */
    mock_reset();
    g_mock.env_atspi = NULL;
    g_mock.dbus_own_a11y_bus = 0;
    g_mock.dbus_own_portal_desktop = 0;
    g_mock.dbus_ver_remote_desktop = 9u;
    g_mock.dbus_ver_screencast = 9u;
    g_mock.dbus_ver_input_capture = 9u;

    flen = 0u;
    CHECK(dracua_linux_doctor_probe(&doc, facts, sizeof(facts) - 1u, &flen) == DRACUA_LINUX_OK);
    CHECK(doc.atspi_bus_reachable == 0);
    CHECK(doc.portal_desktop_owned == 0);
    CHECK(doc.remote_desktop_version == 0);
    CHECK(doc.screencast_version == 0);
    CHECK(doc.input_capture_version == 0);
    CHECK(g_mock.dbus_bus_get_calls == 1);
    CHECK(g_mock.dbus_name_has_owner_calls == 2);
    CHECK(g_mock.dbus_name_has_owner_a11y_calls == 1);
    CHECK(g_mock.dbus_name_has_owner_portal_calls == 1);
    /* Must NOT invoke Properties.Get when NameHasOwner returned false (prevents auto-activation). */
    CHECK(g_mock.dbus_portal_get_version_calls == 0);
    CHECK(g_mock.dbus_activating_method_calls == 0);
    CHECK(g_mock.dbus_live_messages == 0);
    CHECK(g_mock.dbus_live_connections == 0);

    /* Partial portal property error case: failed InputCapture version query returns 0 cleanly. */
    mock_reset();
    g_mock.dbus_own_portal_desktop = 1;
    g_mock.dbus_ver_remote_desktop = 2u;
    g_mock.dbus_ver_screencast = 4u;
    g_mock.dbus_error_on_portal_iface = "org.freedesktop.portal.InputCapture";

    flen = 0u;
    CHECK(dracua_linux_doctor_probe(&doc, facts, sizeof(facts) - 1u, &flen) == DRACUA_LINUX_OK);
    CHECK(doc.portal_desktop_owned == 1);
    CHECK(doc.remote_desktop_version == 2);
    CHECK(doc.screencast_version == 4);
    CHECK(doc.input_capture_version == 0);
    CHECK(g_mock.dbus_error_free_calls >= 1);
    CHECK(g_mock.dbus_activating_method_calls == 0);
    CHECK(g_mock.dbus_live_messages == 0);
    CHECK(g_mock.dbus_live_connections == 0);

    /* Session bus unavailable case: fails gracefully without calling close/unref on NULL. */
    mock_reset();
    g_mock.dbus_bus_get_fail = 1;
    flen = 0u;
    CHECK(dracua_linux_doctor_probe(&doc, facts, sizeof(facts) - 1u, &flen) == DRACUA_LINUX_OK);
    CHECK(doc.portal_desktop_owned == 0);
    CHECK(doc.remote_desktop_version == 0);
    CHECK(g_mock.dbus_bus_get_calls == 1);
    CHECK(g_mock.dbus_error_free_calls == 1);
    CHECK(g_mock.dbus_conn_close_calls == 0);
    CHECK(g_mock.dbus_live_connections == 0);

    /* Missing libdbus-1.so.3 case: reports dbus_loaded:false and fails closed in ax_snapshot_json. */
    mock_reset();
    g_mock.have_dbus = 0;
    flen = 0u;
    CHECK(dracua_linux_doctor_probe(&doc, facts, sizeof(facts) - 1u, &flen) == DRACUA_LINUX_OK);
    facts[flen] = '\0';
    CHECK(strstr((const char *)facts, "\"dbus_loaded\":false") != NULL);
    CHECK(g_mock.dbus_bus_get_calls == 0);

    dracua_linux_ax_req_t ax_req = {
        .pid = 4242,
        .node_budget = 64u,
        .depth_budget = 4u,
        .time_budget_ms = 500u,
        .window_id = g_mock.target_win,
    };
    dracua_linux_ax_stats_t ax_stats;
    uint8_t ax_buf[256];
    CHECK(dracua_linux_ax_snapshot_json(&ax_req, &ax_stats, ax_buf, sizeof(ax_buf)) ==
          DRACUA_LINUX_ERR_DLOPEN_MISSING);

    /* With libdbus-1.so.3 loaded, ax_snapshot_json probes org.a11y.Bus and fails closed honestly. */
    mock_reset();
    g_mock.env_atspi = "unix:path=/tmp/mock-atspi-bus";
    CHECK(dracua_linux_ax_snapshot_json(&ax_req, &ax_stats, ax_buf, sizeof(ax_buf)) ==
          DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE);
    CHECK(g_mock.dbus_name_has_owner_a11y_calls == 1);
    CHECK(g_mock.dbus_open_private_calls == 1);
    CHECK(g_mock.dbus_activating_method_calls == 0);
    CHECK(g_mock.dbus_live_messages == 0);
    CHECK(g_mock.dbus_live_connections == 0);
    /* Both private connections are closed before they are released, never only unreferenced. */
    CHECK(g_mock.dbus_conn_close_calls == 2);
    CHECK(g_mock.dbus_conn_unref_calls == 2);

    /* With no accessibility bus, the session bus is the only connection, and it is still closed. */
    mock_reset();
    g_mock.dbus_own_a11y_bus = 0;
    CHECK(dracua_linux_ax_snapshot_json(&ax_req, &ax_stats, ax_buf, sizeof(ax_buf)) ==
          DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE);
    CHECK(g_mock.dbus_open_private_calls == 0);
    CHECK(g_mock.dbus_conn_close_calls == 1);
    CHECK(g_mock.dbus_live_connections == 0);
}

static void test_b4_human_events_and_input_refusal_without_monitor(void) {
    /* Missing libXi fails closed with DRACUA_LINUX_ERR_DLOPEN_MISSING (-45). */
    mock_reset();
    g_mock.have_xi = 0;
    uint64_t count = 99u;
    CHECK(dracua_linux_human_events(g_mock.target_win, &count) == DRACUA_LINUX_ERR_DLOPEN_MISSING);
    CHECK(count == 0u);

    /* With libXi loaded but no live human-event monitor running, fail closed with -46. */
    mock_reset();
    count = 99u;
    CHECK(dracua_linux_human_events(g_mock.target_win, &count) ==
          DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(count == 0u);

    /* Foreground input MUST refuse cleanly with -46 when no live human-event monitor is active. */
    dracua_linux_event_t ev = {
        .pid = 4242,
        .kind = DRACUA_LINUX_EVENT_KEY_NAME,
        .window_id = g_mock.target_win,
        .local_x = 0.0,
        .local_y = 0.0,
        .button = 0u,
        .click_count = 1u,
        .modifiers = 0u,
        .flags = 0u,
    };
    const uint8_t key_c[] = "c";
    CHECK(dracua_linux_foreground_event(&ev, key_c, 1u) == DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(g_mock.event_count == 0);

    /* Scoped Xvfb bg_event MUST also refuse with -46 when no live human-event monitor is active. */
    mock_reset();
    g_mock.env_display = ":99";
    g_mock.env_xvfb = "1";
    CHECK(dracua_linux_bg_event(&ev, key_c, 1u) == DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(g_mock.event_count == 0);

    /* When a live monitor IS active (mocked), human_events returns OK and its monotonic count. */
    dracua_posix_test_set_human_monitor(1, 7u);
    CHECK(dracua_linux_human_events(g_mock.target_win, &count) == DRACUA_LINUX_OK);
    CHECK(count == 7u);
}

static void test_b2_modifiers_press_release_and_fail_closed(void) {
    /* Ctrl+C presses Control before 'c' and releases Control after 'c'. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    dracua_linux_event_t ctrl_c = {
        .pid = 4242,
        .kind = DRACUA_LINUX_EVENT_KEY_NAME,
        .window_id = g_mock.target_win,
        .local_x = 0.0,
        .local_y = 0.0,
        .button = 0u,
        .click_count = 1u,
        .modifiers = DRACUA_LINUX_MODIFIER_CONTROL,
        .flags = 0u,
    };
    const uint8_t key_c[] = "c";
    CHECK(dracua_linux_foreground_event(&ctrl_c, key_c, 1u) == DRACUA_LINUX_OK);
    CHECK(g_mock.event_count == 4);
    if (g_mock.event_count == 4) {
        CHECK(g_mock.events[0].kind == MOCK_EV_KEY && g_mock.events[0].a == (int)KC_CTRL &&
              g_mock.events[0].b == 1);
        CHECK(g_mock.events[1].kind == MOCK_EV_KEY && g_mock.events[1].a == (int)KC_C &&
              g_mock.events[1].b == 1);
        CHECK(g_mock.events[2].kind == MOCK_EV_KEY && g_mock.events[2].a == (int)KC_C &&
              g_mock.events[2].b == 0);
        CHECK(g_mock.events[3].kind == MOCK_EV_KEY && g_mock.events[3].a == (int)KC_CTRL &&
              g_mock.events[3].b == 0);
    }

    /* Multi-modifier click presses all requested modifiers and releases them in reverse order. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    dracua_linux_event_t mod_click = {
        .pid = 4242,
        .kind = DRACUA_LINUX_EVENT_MOUSE_CLICK,
        .window_id = g_mock.target_win,
        .local_x = 10.0,
        .local_y = 20.0,
        .button = 0u,
        .click_count = 1u,
        .modifiers = DRACUA_LINUX_MODIFIER_SHIFT | DRACUA_LINUX_MODIFIER_ALT,
        .flags = 0u,
    };
    CHECK(dracua_linux_foreground_event(&mod_click, NULL, 0u) == DRACUA_LINUX_OK);
    CHECK(g_mock.event_count == 7);
    if (g_mock.event_count == 7) {
        CHECK(g_mock.events[0].kind == MOCK_EV_KEY && g_mock.events[0].a == (int)KC_SHIFT &&
              g_mock.events[0].b == 1);
        CHECK(g_mock.events[1].kind == MOCK_EV_KEY && g_mock.events[1].a == (int)KC_ALT &&
              g_mock.events[1].b == 1);
        CHECK(g_mock.events[2].kind == MOCK_EV_MOTION && g_mock.events[2].a == 310 &&
              g_mock.events[2].b == 420);
        CHECK(g_mock.events[3].kind == MOCK_EV_BUTTON && g_mock.events[3].a == 1 &&
              g_mock.events[3].b == 1);
        CHECK(g_mock.events[4].kind == MOCK_EV_BUTTON && g_mock.events[4].a == 1 &&
              g_mock.events[4].b == 0);
        CHECK(g_mock.events[5].kind == MOCK_EV_KEY && g_mock.events[5].a == (int)KC_ALT &&
              g_mock.events[5].b == 0);
        CHECK(g_mock.events[6].kind == MOCK_EV_KEY && g_mock.events[6].a == (int)KC_SHIFT &&
              g_mock.events[6].b == 0);
    }

    /* Unmappable modifier fails closed with DRACUA_LINUX_ERR_UNSUPPORTED and sends 0 events. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.unmappable_keysym = "Super_L";
    dracua_linux_event_t super_c = ctrl_c;
    super_c.modifiers = DRACUA_LINUX_MODIFIER_SUPER | DRACUA_LINUX_MODIFIER_CONTROL;
    CHECK(dracua_linux_foreground_event(&super_c, key_c, 1u) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(g_mock.event_count == 0);

    /* Unmappable target key with modifier requested fails closed without leaving modifier stuck. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.unmappable_keysym = "z";
    const uint8_t key_z[] = "z";
    CHECK(dracua_linux_foreground_event(&ctrl_c, key_z, 1u) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(g_mock.event_count == 0);

    /* Mid-dispatch X11 error reports ACTION_FAILED (partial input possible) and releases modifiers. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.x11_error_on_event_index = 1; /* error on 'c' key down while Control is held */
    CHECK(dracua_linux_foreground_event(&ctrl_c, key_c, 1u) == DRACUA_LINUX_ERR_ACTION_FAILED);
    int ctrl_down = 0;
    int ctrl_up = 0;
    for (int i = 0; i < g_mock.event_count; i++) {
        if (g_mock.events[i].kind == MOCK_EV_KEY && g_mock.events[i].a == (int)KC_CTRL) {
            if (g_mock.events[i].b == 1) ctrl_down++;
            if (g_mock.events[i].b == 0) ctrl_up++;
        }
    }
    CHECK(ctrl_down == 1 && ctrl_up == 1);
}

static void test_b3_focus_pid_format_and_root_coordinates(void) {
    /* list_windows_json uses root-screen coords from XTranslateCoordinates, not attrs.x/y. */
    mock_reset();
    uint8_t json_buf[512];
    uint64_t json_len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, json_buf, sizeof(json_buf) - 1u, &json_len) ==
          DRACUA_LINUX_OK);
    json_buf[json_len] = '\0';
    CHECK(strstr((const char *)json_buf, "\"x\":300,\"y\":400") != NULL);
    CHECK(strstr((const char *)json_buf, "\"x\":5,\"y\":25") == NULL);

    /* list_windows_json skips windows when XTranslateCoordinates fails. */
    mock_reset();
    g_mock.translate_fail = 1;
    json_len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, json_buf, sizeof(json_buf) - 1u, &json_len) ==
          DRACUA_LINUX_OK);
    json_buf[json_len] = '\0';
    CHECK(strcmp((const char *)json_buf, "[]") == 0);

    /* list_windows_json skips windows with non-32-bit _NET_WM_PID format (no ASan over-read). */
    mock_reset();
    g_mock.target_pid_fmt = 8;
    json_len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, json_buf, sizeof(json_buf) - 1u, &json_len) ==
          DRACUA_LINUX_OK);
    json_buf[json_len] = '\0';
    CHECK(strcmp((const char *)json_buf, "[]") == 0);

    /* Valid 32-bit _NET_ACTIVE_WINDOW and _NET_WM_PID returns frontmost PID. */
    mock_reset();
    int32_t front_pid = 0;
    CHECK(dracua_linux_frontmost_pid(&front_pid) == DRACUA_LINUX_OK);
    CHECK(front_pid == 4242);

    /* A _NET_WM_PID that is not 32-bit has a 2-byte buffer here; reading it as a long would trip ASan. */
    for (int fmt = 8; fmt <= 16; fmt += 8) {
        mock_reset();
        g_mock.target_pid_fmt = fmt;
        front_pid = 99;
        CHECK(dracua_linux_frontmost_pid(&front_pid) == DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
        CHECK(front_pid == 0);
    }

    /* Foreground click uses root-screen coords from XTranslateCoordinates. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    dracua_linux_event_t click = {
        .pid = 4242,
        .kind = DRACUA_LINUX_EVENT_MOUSE_CLICK,
        .window_id = g_mock.target_win,
        .local_x = 10.0,
        .local_y = 20.0,
        .button = 0u,
        .click_count = 1u,
        .modifiers = 0u,
        .flags = 0u,
    };
    CHECK(dracua_linux_foreground_event(&click, NULL, 0u) == DRACUA_LINUX_OK);
    CHECK(g_mock.event_count == 3);
    if (g_mock.event_count >= 1) {
        CHECK(g_mock.events[0].kind == MOCK_EV_MOTION && g_mock.events[0].a == 310 &&
              g_mock.events[0].b == 420);
    }

    /* Failing XTranslateCoordinates fails closed with zero events dispatched. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.translate_fail = 1;
    CHECK(dracua_linux_foreground_event(&click, NULL, 0u) == DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
    CHECK(g_mock.event_count == 0);

    /* Non-frontmost window MUST fail closed with DRACUA_LINUX_ERR_NOT_IN_FRONT (-15). */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.active_win = 0x9999ul;
    CHECK(dracua_linux_foreground_event(&click, NULL, 0u) == DRACUA_LINUX_ERR_NOT_IN_FRONT);
    CHECK(g_mock.event_count == 0);

    /* Wrong _NET_ACTIVE_WINDOW format (8-bit, 1-byte backing buffer) fails closed without ASan over-read. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.active_fmt = 8;
    CHECK(dracua_linux_foreground_event(&click, NULL, 0u) == DRACUA_LINUX_ERR_NOT_IN_FRONT);
    CHECK(g_mock.event_count == 0);
    front_pid = 99;
    CHECK(dracua_linux_frontmost_pid(&front_pid) == DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
    CHECK(front_pid == 0);

    /* Wrong _NET_ACTIVE_WINDOW format (16-bit, 2-byte backing buffer) fails closed without ASan over-read. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.active_fmt = 16;
    CHECK(dracua_linux_foreground_event(&click, NULL, 0u) == DRACUA_LINUX_ERR_NOT_IN_FRONT);
    CHECK(g_mock.event_count == 0);
    front_pid = 99;
    CHECK(dracua_linux_frontmost_pid(&front_pid) == DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
    CHECK(front_pid == 0);

    /* PID mismatch MUST fail closed with DRACUA_LINUX_ERR_WINDOW_NOT_FOUND (-6). */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.target_pid = 7777;
    CHECK(dracua_linux_foreground_event(&click, NULL, 0u) == DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
    CHECK(g_mock.event_count == 0);

    /* Wrong _NET_WM_PID property format (!= 32) fails closed without over-read. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.target_pid_fmt = 16;
    CHECK(dracua_linux_foreground_event(&click, NULL, 0u) == DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
    CHECK(g_mock.event_count == 0);
}

static void test_set_window_frame_x11_xvfb_and_wayland(void) {
    dracua_linux_frame_t frame = {
        .pid = 4242,
        .flags = 0u,
        .window_id = 0x2001ul,
        .x = 120.0,
        .y = 80.0,
        .width = 640.0,
        .height = 480.0,
    };

    /* X11 invokes XMoveResizeWindow with exact geometry. */
    mock_reset();
    g_mock.env_display = ":0";
    g_mock.env_xdg_session = "x11";
    dracua_posix_test_set_human_monitor(1, 0u);
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_OK);
    CHECK(g_mock.move_resize_calls == 1);
    CHECK(g_mock.last_mr_win == 0x2001ul);
    CHECK(g_mock.last_mr_x == 120 && g_mock.last_mr_y == 80);
    CHECK(g_mock.last_mr_w == 640u && g_mock.last_mr_h == 480u);

    /* Xvfb (non-:0) also invokes XMoveResizeWindow. */
    mock_reset();
    g_mock.env_display = ":99";
    g_mock.env_xdg_session = "x11";
    g_mock.env_xvfb = "1";
    dracua_posix_test_set_human_monitor(1, 0u);
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_OK);
    CHECK(g_mock.move_resize_calls == 1);
    CHECK(g_mock.last_mr_win == 0x2001ul);

    /* X11 error during XMoveResizeWindow reports DRACUA_LINUX_ERR_WINDOW_NOT_FOUND (-6). */
    mock_reset();
    g_mock.move_resize_x11_error = 1;
    dracua_posix_test_set_human_monitor(1, 0u);
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
    CHECK(g_mock.move_resize_calls == 1);

    /* Wayland refuses set_window_frame with DRACUA_LINUX_ERR_UNSUPPORTED (-14) and zero X11 calls. */
    mock_reset();
    g_mock.env_wayland = "wayland-0";
    g_mock.env_display = ":0";
    g_mock.env_xdg_session = "wayland";
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(g_mock.move_resize_calls == 0);

    /* Headless Wayland also refuses set_window_frame with -14 and zero X11 calls. */
    mock_reset();
    g_mock.env_wayland = "wayland-1";
    g_mock.env_display = NULL;
    g_mock.env_xdg_session = "wayland";
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(g_mock.move_resize_calls == 0);

    /* Missing libX11.so.6 on X11 fails closed with DRACUA_LINUX_ERR_DLOPEN_MISSING (-45). */
    mock_reset();
    g_mock.have_x11 = 0;
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_ERR_DLOPEN_MISSING);
    CHECK(g_mock.move_resize_calls == 0);
}

static void test_set_window_frame_owner_monitor_and_readback(void) {
    dracua_linux_frame_t frame = {
        .pid = 4242,
        .flags = 0u,
        .window_id = 0x2001ul,
        .x = 120.0,
        .y = 80.0,
        .width = 640.0,
        .height = 480.0,
    };

    /* No live human-event monitor: refuse with -46 before anything moves. */
    mock_reset();
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(g_mock.move_resize_calls == 0);

    /* The window now belongs to another process: refuse before anything moves. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.target_pid = 7777;
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
    CHECK(g_mock.move_resize_calls == 0);

    /* A _NET_WM_PID that is not 32-bit proves nothing about the owner. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.target_pid_fmt = 16;
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
    CHECK(g_mock.move_resize_calls == 0);

    /* The window manager keeps the old frame. The request went out, so this is never OK or a refusal. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.move_resize_ignored = 1;
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_ERR_ACTION_FAILED);
    CHECK(g_mock.move_resize_calls == 1);

    /* The window closes right after the move, so there is no geometry to confirm. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.fail_attrs_after_move = 1;
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_ERR_ACTION_FAILED);
    CHECK(g_mock.move_resize_calls == 1);

    /* A window manager that applies the move a few reads later is still confirmed. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.move_resize_lag_reads = 3;
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_OK);
    CHECK(g_mock.move_resize_calls == 1);
    CHECK(g_mock.move_resize_pending == 0);
    CHECK(g_mock.root_x == 120 && g_mock.root_y == 80);

    /* #121: Decorated window with _NET_FRAME_EXTENTS [4, 4, 28, 4] lands at client (x+4, y+28). */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.has_frame_extents = 1;
    g_mock.frame_ext_left = 4;
    g_mock.frame_ext_right = 4;
    g_mock.frame_ext_top = 28;
    g_mock.frame_ext_bottom = 4;
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_OK);
    CHECK(g_mock.move_resize_calls == 1);
    CHECK(g_mock.root_x == 124 && g_mock.root_y == 108);

    /* #121: Decorated window that lands off by extra drift is still rejected (ACTION_FAILED). */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.has_frame_extents = 1;
    g_mock.frame_ext_left = 4;
    g_mock.frame_ext_right = 4;
    g_mock.frame_ext_top = 28;
    g_mock.frame_ext_bottom = 4;
    g_mock.move_resize_extra_offset_x = 12;
    CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_ERR_ACTION_FAILED);
    CHECK(g_mock.move_resize_calls == 1);

    /* #121: Malformed 8-bit/16-bit _NET_FRAME_EXTENTS must not over-read under ASan. */
    for (int fmt = 8; fmt <= 16; fmt += 8) {
        mock_reset();
        dracua_posix_test_set_human_monitor(1, 0u);
        g_mock.has_frame_extents = 1;
        g_mock.frame_extents_fmt = fmt;
        g_mock.frame_extents_nitems = 4ul;
        CHECK(dracua_linux_set_window_frame(&frame) == DRACUA_LINUX_OK);
        CHECK(g_mock.root_x == 120 && g_mock.root_y == 80);
    }
}

static void test_bonus_xvfb_display_zero_not_isolated(void) {
    /* DRACUA_XVFB=1 on DISPLAY=:0 must NOT be classified as isolated Xvfb. */
    mock_reset();
    g_mock.env_display = ":0";
    g_mock.env_xvfb = "1";
    dracua_posix_test_set_human_monitor(1, 0u);

    dracua_linux_doctor_t doc;
    uint8_t facts[512];
    uint64_t flen = 0u;
    CHECK(dracua_linux_doctor_probe(&doc, facts, sizeof(facts), &flen) == DRACUA_LINUX_OK);
    CHECK(doc.session_kind == DRACUA_LINUX_SESSION_X11);

    dracua_linux_event_t ev = {
        .pid = 4242,
        .kind = DRACUA_LINUX_EVENT_KEY_NAME,
        .window_id = g_mock.target_win,
        .local_x = 0.0,
        .local_y = 0.0,
        .button = 0u,
        .click_count = 1u,
        .modifiers = 0u,
        .flags = 0u,
    };
    const uint8_t key_c[] = "c";
    CHECK(dracua_linux_bg_event(&ev, key_c, 1u) == DRACUA_LINUX_ERR_BACKGROUND_UNAVAILABLE);
    CHECK(g_mock.event_count == 0);

    /* Non-zero DISPLAY=:99 with DRACUA_XVFB=1 IS classified as isolated Xvfb. */
    mock_reset();
    g_mock.env_display = ":99";
    g_mock.env_xvfb = "1";
    CHECK(dracua_linux_doctor_probe(&doc, facts, sizeof(facts), &flen) == DRACUA_LINUX_OK);
    CHECK(doc.session_kind == DRACUA_LINUX_SESSION_XVFB);
}

int main(void) {
    test_b1_password_role_constant();
    test_dbus_non_activating_probes_and_doctor();
    test_b4_human_events_and_input_refusal_without_monitor();
    test_b2_modifiers_press_release_and_fail_closed();
    test_b3_focus_pid_format_and_root_coordinates();
    test_set_window_frame_x11_xvfb_and_wayland();
    test_set_window_frame_owner_monitor_and_readback();
    test_bonus_xvfb_display_zero_not_isolated();

    printf("%d posix mock checks, %d failed\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
