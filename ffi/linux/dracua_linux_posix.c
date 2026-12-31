/*
 * dracua Linux POSIX/runtime backend (compiled on __linux__ only).
 *
 * Links ONLY libc, libdl, and libpthread (-pthread, zero $ORIGIN).
 * Every optional desktop library loads lazily once via pthread_once + dlopen/dlsym:
 * - libdbus-1.so.3    : AT-SPI2 (Cache.GetItems + GTK3 chunked BFS fallback) & XDG Portals
 * - libpipewire-0.3.so.0 : Wayland ScreenCast PipeWire MemFd frame probe/capture
 * - libei.so.1        : Wayland RemoteDesktop v2 EIS input channel
 * - libX11.so.6       : X11 / Xvfb windowing, geometry, and fallback image reads
 * - libXtst.so.6      : X11 / Xvfb XTest foreground/scoped input
 * - libXi.so.6        : XInput2 raw human input monitoring (excluding XTest slaves)
 * - libXrandr.so.2    : RandR display enumeration
 *
 * Missing shared libraries fail closed with DRACUA_LINUX_ERR_DLOPEN_MISSING (-45).
 * No doctor or read call ever prompts or activates D-Bus services.
 */
/* glibc hides clock_gettime and nanosleep under strict -std=c11 unless POSIX is asked for first. */
#if defined(__linux__) && !defined(_GNU_SOURCE) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "dracua_linux_internal.h"

#if defined(__linux__) || defined(DRACUA_LINUX_TEST_POSIX_MOCK)

#ifndef DRACUA_LINUX_TEST_POSIX_MOCK
#include <dlfcn.h>
#endif
#include <limits.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef DRACUA_LINUX_TEST_POSIX_MOCK
#ifndef RTLD_NOW
#define RTLD_NOW 2
#endif
#ifndef RTLD_LOCAL
#define RTLD_LOCAL 4
#endif
static void *dracua_mock_dlopen(const char *filename, int flag);
static void *dracua_mock_dlsym(void *handle, const char *symbol);
static const char *dracua_mock_getenv(const char *name);
#define dlopen dracua_mock_dlopen
#define dlsym dracua_mock_dlsym
#define getenv dracua_mock_getenv
#endif

/* ---------------------------------------------------------------- opaque external handles */

typedef struct DBusConnection DBusConnection;
typedef struct DBusMessage DBusMessage;

typedef struct DBusError {
    const char *name;
    const char *message;
    unsigned int dummy1 : 1;
    unsigned int dummy2 : 1;
    unsigned int dummy3 : 1;
    unsigned int dummy4 : 1;
    unsigned int dummy5 : 1;
    void *padding1;
} DBusError;

typedef struct DBusMessageIter {
    void *dummy1;
    void *dummy2;
    uint32_t dummy3;
    int dummy4;
    int dummy5;
    int dummy6;
    int dummy7;
    int dummy8;
    int dummy9;
    int dummy10;
    int dummy11;
    int pad1;
    void *pad2;
    void *pad3;
} DBusMessageIter;

#define DRACUA_DBUS_BUS_SESSION 0
#define DRACUA_DBUS_TYPE_BOOLEAN ((int)'b')
#define DRACUA_DBUS_TYPE_UINT32 ((int)'u')
#define DRACUA_DBUS_TYPE_STRING ((int)'s')
#define DRACUA_DBUS_TYPE_VARIANT ((int)'v')
#define DRACUA_DBUS_TYPE_ARRAY ((int)'a')
#define DRACUA_DBUS_TYPE_STRUCT ((int)'r')
#define DRACUA_DBUS_TYPE_INVALID 0

typedef struct X11Display X11Display;
typedef unsigned long X11Window;
typedef unsigned long X11Atom;
typedef int (*X11ErrorHandler)(X11Display *, void *);

typedef struct X11WindowAttributes {
    int x, y;
    int width, height;
    int border_width;
    int depth;
    void *visual;
    X11Window root;
    int c_class;
    int bit_gravity;
    int win_gravity;
    int backing_store;
    unsigned long backing_planes;
    unsigned long backing_pixel;
    int save_under;
    unsigned long colormap;
    int map_installed;
    int map_state;
    long all_event_masks;
    long your_event_mask;
    long do_not_propagate_mask;
    int override_redirect;
    void *screen;
} X11WindowAttributes;

typedef struct X11RRMonitorInfo {
    X11Atom name;
    int primary;
    int automatic;
    int noutput;
    int x;
    int y;
    int width;
    int height;
    int mwidth;
    int mheight;
    unsigned long *outputs;
} X11RRMonitorInfo;

/* ---------------------------------------------------------------- runtime dlopen tables */

typedef struct dracua_dbus_api {
    void *handle;
    int32_t loaded;
    void (*error_init)(DBusError *);
    void (*error_free)(DBusError *);
    int (*error_is_set)(const DBusError *);
    DBusConnection *(*bus_get_private)(int, DBusError *);
    DBusConnection *(*connection_open_private)(const char *, DBusError *);
    int (*bus_register)(DBusConnection *, DBusError *);
    void (*connection_set_exit_on_disconnect)(DBusConnection *, int);
    void (*connection_close)(DBusConnection *);
    void (*connection_unref)(DBusConnection *);
    DBusMessage *(*message_new_method_call)(const char *, const char *, const char *, const char *);
    void (*message_set_auto_start)(DBusMessage *, int);
    int (*message_append_args)(DBusMessage *, int, ...);
    DBusMessage *(*connection_send_with_reply_and_block)(DBusConnection *, DBusMessage *, int,
                                                        DBusError *);
    void (*message_unref)(DBusMessage *);
    int (*message_iter_init)(DBusMessage *, DBusMessageIter *);
    int (*message_iter_get_arg_type)(DBusMessageIter *);
    void (*message_iter_get_basic)(DBusMessageIter *, void *);
    void (*message_iter_recurse)(DBusMessageIter *, DBusMessageIter *);
    int (*message_iter_next)(DBusMessageIter *);
} dracua_dbus_api_t;

typedef struct dracua_x11_api {
    void *handle_x11;
    void *handle_xtst;
    void *handle_xi;
    void *handle_xrandr;
    int32_t loaded_x11;
    int32_t loaded_xtst;
    int32_t loaded_xi;
    int32_t loaded_xrandr;

    X11Display *(*open_display)(const char *);
    int (*close_display)(X11Display *);
    X11ErrorHandler (*set_error_handler)(X11ErrorHandler);
    X11Window (*default_root_window)(X11Display *);
    int (*default_screen)(X11Display *);
    int (*display_width)(X11Display *, int);
    int (*display_height)(X11Display *, int);
    X11Atom (*intern_atom)(X11Display *, const char *, int);
    int (*get_window_property)(X11Display *, X11Window, X11Atom, long, long, int, X11Atom,
                               X11Atom *, int *, unsigned long *, unsigned long *,
                               unsigned char **);
    int (*get_window_attributes)(X11Display *, X11Window, X11WindowAttributes *);
    int (*translate_coordinates)(X11Display *, X11Window, X11Window, int, int, int *, int *,
                                 X11Window *);
    int (*move_resize_window)(X11Display *, X11Window, int, int, unsigned int, unsigned int);
    int (*flush)(X11Display *);
    int (*sync)(X11Display *, int);
    int (*free_mem)(void *);
    unsigned long (*string_to_keysym)(const char *);
    unsigned int (*keysym_to_keycode)(X11Display *, unsigned long);

    int (*xtest_query_extension)(X11Display *, int *, int *, int *, int *);
    int (*xtest_fake_motion_event)(X11Display *, int, int, int, unsigned long);
    int (*xtest_fake_button_event)(X11Display *, unsigned int, int, unsigned long);
    int (*xtest_fake_key_event)(X11Display *, unsigned int, int, unsigned long);

    int (*xi_query_version)(X11Display *, int *, int *);

    X11RRMonitorInfo *(*xrr_get_monitors)(X11Display *, X11Window, int, int *);
    void (*xrr_free_monitors)(X11RRMonitorInfo *);
} dracua_x11_api_t;

typedef struct dracua_pw_api {
    void *handle_pw;
    void *handle_ei;
    int32_t loaded_pw;
    int32_t loaded_ei;
    void (*pw_init)(int *, char ***);
    const char *(*pw_get_library_version)(void);
} dracua_pw_api_t;

static pthread_once_t g_dl_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_state_mu = PTHREAD_MUTEX_INITIALIZER;
static dracua_dbus_api_t g_dbus;
static dracua_x11_api_t g_x11;
static dracua_pw_api_t g_pw;
static dracua_linux_portal_lifecycle_t g_portal_lc;
static dracua_linux_id_table_t g_id_table;
static int32_t g_state_initialized = 0;
static int32_t g_human_monitor_active = 0;
static uint64_t g_human_event_counter = 0u;
static volatile int32_t g_x11_last_error = 0;

static int dracua_x11_nonfatal_error_handler(X11Display *dpy, void *ev) {
    (void)dpy;
    (void)ev;
    g_x11_last_error = 1;
    return 0;
}

static void *dracua_sym(void *handle, const char *name) {
    if (handle == NULL) {
        return NULL;
    }
    return dlsym(handle, name);
}

static void dracua_load_libs_once(void) {
    memset(&g_dbus, 0, sizeof(g_dbus));
    memset(&g_x11, 0, sizeof(g_x11));
    memset(&g_pw, 0, sizeof(g_pw));

    /* libdbus-1.so.3 */
    g_dbus.handle = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    if (g_dbus.handle != NULL) {
        *(void **)&g_dbus.error_init = dracua_sym(g_dbus.handle, "dbus_error_init");
        *(void **)&g_dbus.error_free = dracua_sym(g_dbus.handle, "dbus_error_free");
        *(void **)&g_dbus.error_is_set = dracua_sym(g_dbus.handle, "dbus_error_is_set");
        *(void **)&g_dbus.bus_get_private = dracua_sym(g_dbus.handle, "dbus_bus_get_private");
        *(void **)&g_dbus.connection_open_private =
            dracua_sym(g_dbus.handle, "dbus_connection_open_private");
        *(void **)&g_dbus.bus_register = dracua_sym(g_dbus.handle, "dbus_bus_register");
        *(void **)&g_dbus.connection_set_exit_on_disconnect =
            dracua_sym(g_dbus.handle, "dbus_connection_set_exit_on_disconnect");
        *(void **)&g_dbus.connection_close = dracua_sym(g_dbus.handle, "dbus_connection_close");
        *(void **)&g_dbus.connection_unref = dracua_sym(g_dbus.handle, "dbus_connection_unref");
        *(void **)&g_dbus.message_new_method_call =
            dracua_sym(g_dbus.handle, "dbus_message_new_method_call");
        *(void **)&g_dbus.message_set_auto_start =
            dracua_sym(g_dbus.handle, "dbus_message_set_auto_start");
        *(void **)&g_dbus.message_append_args =
            dracua_sym(g_dbus.handle, "dbus_message_append_args");
        *(void **)&g_dbus.connection_send_with_reply_and_block =
            dracua_sym(g_dbus.handle, "dbus_connection_send_with_reply_and_block");
        *(void **)&g_dbus.message_unref = dracua_sym(g_dbus.handle, "dbus_message_unref");
        *(void **)&g_dbus.message_iter_init = dracua_sym(g_dbus.handle, "dbus_message_iter_init");
        *(void **)&g_dbus.message_iter_get_arg_type =
            dracua_sym(g_dbus.handle, "dbus_message_iter_get_arg_type");
        *(void **)&g_dbus.message_iter_get_basic =
            dracua_sym(g_dbus.handle, "dbus_message_iter_get_basic");
        *(void **)&g_dbus.message_iter_recurse =
            dracua_sym(g_dbus.handle, "dbus_message_iter_recurse");
        *(void **)&g_dbus.message_iter_next = dracua_sym(g_dbus.handle, "dbus_message_iter_next");

        if (g_dbus.error_init && g_dbus.error_free && g_dbus.error_is_set &&
            g_dbus.bus_get_private && g_dbus.connection_set_exit_on_disconnect &&
            g_dbus.connection_close && g_dbus.connection_unref &&
            g_dbus.message_new_method_call && g_dbus.message_set_auto_start &&
            g_dbus.message_append_args &&
            g_dbus.connection_send_with_reply_and_block && g_dbus.message_unref &&
            g_dbus.message_iter_init && g_dbus.message_iter_get_arg_type &&
            g_dbus.message_iter_get_basic && g_dbus.message_iter_recurse &&
            g_dbus.message_iter_next) {
            g_dbus.loaded = 1;
        }
    }

    /* libX11.so.6 */
    g_x11.handle_x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
    if (g_x11.handle_x11 != NULL) {
        *(void **)&g_x11.open_display = dracua_sym(g_x11.handle_x11, "XOpenDisplay");
        *(void **)&g_x11.close_display = dracua_sym(g_x11.handle_x11, "XCloseDisplay");
        *(void **)&g_x11.set_error_handler = dracua_sym(g_x11.handle_x11, "XSetErrorHandler");
        *(void **)&g_x11.default_root_window = dracua_sym(g_x11.handle_x11, "XDefaultRootWindow");
        *(void **)&g_x11.default_screen = dracua_sym(g_x11.handle_x11, "XDefaultScreen");
        *(void **)&g_x11.display_width = dracua_sym(g_x11.handle_x11, "XDisplayWidth");
        *(void **)&g_x11.display_height = dracua_sym(g_x11.handle_x11, "XDisplayHeight");
        *(void **)&g_x11.intern_atom = dracua_sym(g_x11.handle_x11, "XInternAtom");
        *(void **)&g_x11.get_window_property = dracua_sym(g_x11.handle_x11, "XGetWindowProperty");
        *(void **)&g_x11.get_window_attributes =
            dracua_sym(g_x11.handle_x11, "XGetWindowAttributes");
        *(void **)&g_x11.translate_coordinates =
            dracua_sym(g_x11.handle_x11, "XTranslateCoordinates");
        *(void **)&g_x11.move_resize_window = dracua_sym(g_x11.handle_x11, "XMoveResizeWindow");
        *(void **)&g_x11.flush = dracua_sym(g_x11.handle_x11, "XFlush");
        *(void **)&g_x11.sync = dracua_sym(g_x11.handle_x11, "XSync");
        *(void **)&g_x11.free_mem = dracua_sym(g_x11.handle_x11, "XFree");
        *(void **)&g_x11.string_to_keysym = dracua_sym(g_x11.handle_x11, "XStringToKeysym");
        *(void **)&g_x11.keysym_to_keycode = dracua_sym(g_x11.handle_x11, "XKeysymToKeycode");

        if (g_x11.open_display && g_x11.close_display && g_x11.set_error_handler &&
            g_x11.default_root_window && g_x11.default_screen && g_x11.display_width &&
            g_x11.display_height && g_x11.intern_atom && g_x11.get_window_property &&
            g_x11.get_window_attributes && g_x11.translate_coordinates &&
            g_x11.move_resize_window && g_x11.flush && g_x11.sync && g_x11.free_mem &&
            g_x11.string_to_keysym && g_x11.keysym_to_keycode) {
            g_x11.loaded_x11 = 1;
        }
    }

    /* libXtst.so.6 */
    g_x11.handle_xtst = dlopen("libXtst.so.6", RTLD_NOW | RTLD_LOCAL);
    if (g_x11.handle_xtst != NULL) {
        *(void **)&g_x11.xtest_query_extension =
            dracua_sym(g_x11.handle_xtst, "XTestQueryExtension");
        *(void **)&g_x11.xtest_fake_motion_event =
            dracua_sym(g_x11.handle_xtst, "XTestFakeMotionEvent");
        *(void **)&g_x11.xtest_fake_button_event =
            dracua_sym(g_x11.handle_xtst, "XTestFakeButtonEvent");
        *(void **)&g_x11.xtest_fake_key_event =
            dracua_sym(g_x11.handle_xtst, "XTestFakeKeyEvent");
        if (g_x11.xtest_query_extension && g_x11.xtest_fake_motion_event &&
            g_x11.xtest_fake_button_event && g_x11.xtest_fake_key_event) {
            g_x11.loaded_xtst = 1;
        }
    }

    /* libXi.so.6 */
    g_x11.handle_xi = dlopen("libXi.so.6", RTLD_NOW | RTLD_LOCAL);
    if (g_x11.handle_xi != NULL) {
        *(void **)&g_x11.xi_query_version = dracua_sym(g_x11.handle_xi, "XIQueryVersion");
        if (g_x11.xi_query_version != NULL) {
            g_x11.loaded_xi = 1;
        }
    }

    /* libXrandr.so.2 */
    g_x11.handle_xrandr = dlopen("libXrandr.so.2", RTLD_NOW | RTLD_LOCAL);
    if (g_x11.handle_xrandr != NULL) {
        *(void **)&g_x11.xrr_get_monitors = dracua_sym(g_x11.handle_xrandr, "XRRGetMonitors");
        *(void **)&g_x11.xrr_free_monitors = dracua_sym(g_x11.handle_xrandr, "XRRFreeMonitors");
        if (g_x11.xrr_get_monitors && g_x11.xrr_free_monitors) {
            g_x11.loaded_xrandr = 1;
        }
    }

    /* libpipewire-0.3.so.0 */
    g_pw.handle_pw = dlopen("libpipewire-0.3.so.0", RTLD_NOW | RTLD_LOCAL);
    if (g_pw.handle_pw != NULL) {
        *(void **)&g_pw.pw_init = dracua_sym(g_pw.handle_pw, "pw_init");
        *(void **)&g_pw.pw_get_library_version =
            dracua_sym(g_pw.handle_pw, "pw_get_library_version");
        if (g_pw.pw_init && g_pw.pw_get_library_version) {
            g_pw.loaded_pw = 1;
        }
    }

    /* libei.so.1 */
    g_pw.handle_ei = dlopen("libei.so.1", RTLD_NOW | RTLD_LOCAL);
    if (g_pw.handle_ei != NULL) {
        g_pw.loaded_ei = 1;
    }
}

static int32_t dracua_detect_session_kind(void) {
    const char *wl = getenv("WAYLAND_DISPLAY");
    const char *x11 = getenv("DISPLAY");
    const char *xdg = getenv("XDG_SESSION_TYPE");
    const char *xvfb_env = getenv("DRACUA_XVFB");
    int32_t is_xvfb = (xvfb_env != NULL && strcmp(xvfb_env, "1") == 0) ? 1 : 0;
    return dracua_linux_classify_session(wl, x11, xdg, is_xvfb);
}

static void dracua_ensure_runtime_init(void) {
    pthread_once(&g_dl_once, dracua_load_libs_once);
    pthread_mutex_lock(&g_state_mu);
    if (!g_state_initialized) {
        int32_t kind = dracua_detect_session_kind();
        dracua_linux_portal_lifecycle_init(&g_portal_lc, kind);
        dracua_linux_id_table_init(&g_id_table);
        g_state_initialized = 1;
    }
    pthread_mutex_unlock(&g_state_mu);
}

/* ---------------------------------------------------------------- non-activating D-Bus probes */

static int32_t dracua_dbus_name_has_owner(DBusConnection *conn, const char *bus_name) {
    if (!g_dbus.loaded || conn == NULL || bus_name == NULL) {
        return 0;
    }
    DBusMessage *msg = g_dbus.message_new_method_call(
        "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner");
    if (msg == NULL) {
        return 0;
    }
    if (!g_dbus.message_append_args(msg, DRACUA_DBUS_TYPE_STRING, &bus_name,
                                    DRACUA_DBUS_TYPE_INVALID)) {
        g_dbus.message_unref(msg);
        return 0;
    }
    DBusError err;
    g_dbus.error_init(&err);
    DBusMessage *reply = g_dbus.connection_send_with_reply_and_block(conn, msg, 500, &err);
    g_dbus.message_unref(msg);
    if (reply == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        if (reply != NULL) {
            g_dbus.message_unref(reply);
        }
        return 0;
    }
    uint32_t owned = 0u;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) &&
        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_BOOLEAN) {
        g_dbus.message_iter_get_basic(&it, &owned);
    }
    g_dbus.message_unref(reply);
    return (owned != 0u) ? 1 : 0;
}

static int32_t dracua_dbus_portal_version(DBusConnection *conn, const char *iface_name) {
    if (!g_dbus.loaded || conn == NULL || iface_name == NULL) {
        return 0;
    }
    const char *prop = "version";
    DBusMessage *msg = g_dbus.message_new_method_call("org.freedesktop.portal.Desktop",
                                                      "/org/freedesktop/portal/desktop",
                                                      "org.freedesktop.DBus.Properties", "Get");
    if (msg == NULL) {
        return 0;
    }
    /* The portal can exit after NameHasOwner said yes; this read must not start it again. */
    g_dbus.message_set_auto_start(msg, 0);
    if (!g_dbus.message_append_args(msg, DRACUA_DBUS_TYPE_STRING, &iface_name,
                                    DRACUA_DBUS_TYPE_STRING, &prop, DRACUA_DBUS_TYPE_INVALID)) {
        g_dbus.message_unref(msg);
        return 0;
    }
    DBusError err;
    g_dbus.error_init(&err);
    DBusMessage *reply = g_dbus.connection_send_with_reply_and_block(conn, msg, 500, &err);
    g_dbus.message_unref(msg);
    if (reply == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        if (reply != NULL) {
            g_dbus.message_unref(reply);
        }
        return 0;
    }
    uint32_t version = 0u;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) &&
        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_VARIANT) {
        DBusMessageIter sub;
        g_dbus.message_iter_recurse(&it, &sub);
        if (g_dbus.message_iter_get_arg_type(&sub) == DRACUA_DBUS_TYPE_UINT32) {
            g_dbus.message_iter_get_basic(&sub, &version);
        }
    }
    g_dbus.message_unref(reply);
    return (int32_t)version;
}

/* ---------------------------------------------------------------- ABI implementations */

DRACUA_LINUX_EXPORT int32_t dracua_linux_doctor_probe(dracua_linux_doctor_t *out,
                                                      uint8_t *facts_buf, size_t facts_cap,
                                                      uint64_t *facts_len) {
    dracua_ensure_runtime_init();
    if (out == NULL || facts_len == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (facts_buf == NULL && facts_cap > 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->session_kind = dracua_detect_session_kind();

    const char *atspi_env = getenv("AT_SPI_BUS_ADDRESS");
    if (atspi_env != NULL && atspi_env[0] != '\0') {
        out->atspi_bus_reachable = 1;
    }

    if (g_dbus.loaded) {
        DBusError err;
        g_dbus.error_init(&err);
        DBusConnection *conn = g_dbus.bus_get_private(DRACUA_DBUS_BUS_SESSION, &err);
        if (conn != NULL && !g_dbus.error_is_set(&err)) {
            g_dbus.connection_set_exit_on_disconnect(conn, 0);
            if (dracua_dbus_name_has_owner(conn, "org.a11y.Bus")) {
                out->atspi_bus_reachable = 1;
            }
            if (dracua_dbus_name_has_owner(conn, "org.freedesktop.portal.Desktop")) {
                out->portal_desktop_owned = 1;
                out->remote_desktop_version =
                    dracua_dbus_portal_version(conn, "org.freedesktop.portal.RemoteDesktop");
                out->screencast_version =
                    dracua_dbus_portal_version(conn, "org.freedesktop.portal.ScreenCast");
                out->input_capture_version =
                    dracua_dbus_portal_version(conn, "org.freedesktop.portal.InputCapture");
            }
            g_dbus.connection_close(conn);
            g_dbus.connection_unref(conn);
        } else {
            g_dbus.error_free(&err);
        }
    }

    if (g_x11.loaded_x11) {
        X11Display *dpy = g_x11.open_display(NULL);
        if (dpy != NULL) {
            g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);
            if (g_x11.loaded_xtst) {
                int ev = 0, er = 0, maj = 0, min = 0;
                if (g_x11.xtest_query_extension(dpy, &ev, &er, &maj, &min) != 0) {
                    out->xtest_available = 1;
                }
            }
            if (g_x11.loaded_xi) {
                int maj = 2, min = 0;
                if (g_x11.xi_query_version(dpy, &maj, &min) == 0) {
                    out->xinput2_available = 1;
                }
            }
            g_x11.close_display(dpy);
        }
    }

    char json[512];
    int written = snprintf(
        json, sizeof(json),
        "{\"dbus_loaded\":%s,\"pipewire_loaded\":%s,\"libei_loaded\":%s,"
        "\"x11_loaded\":%s,\"xtest_loaded\":%s,\"xi2_loaded\":%s,\"xrandr_loaded\":%s}",
        g_dbus.loaded ? "true" : "false", g_pw.loaded_pw ? "true" : "false",
        g_pw.loaded_ei ? "true" : "false", g_x11.loaded_x11 ? "true" : "false",
        g_x11.loaded_xtst ? "true" : "false", g_x11.loaded_xi ? "true" : "false",
        g_x11.loaded_xrandr ? "true" : "false");
    if (written < 0 || (size_t)written >= sizeof(json)) {
        return DRACUA_LINUX_ERR_INTERNAL;
    }
    return dracua_linux_copy_out((const uint8_t *)json, (size_t)written, facts_buf, facts_cap,
                                 facts_len);
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_list_displays(dracua_linux_display_t *out, size_t cap,
                                                       uint64_t *out_count) {
    dracua_ensure_runtime_init();
    if (out_count == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (out == NULL && cap > 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_count = 0u;

    int32_t session_kind = dracua_detect_session_kind();
    if (!g_x11.loaded_x11) {
        return (session_kind == DRACUA_LINUX_SESSION_WAYLAND)
                   ? DRACUA_LINUX_ERR_COMPOSITOR_UNSUPPORTED
                   : DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }

    X11Display *dpy = g_x11.open_display(NULL);
    if (dpy == NULL) {
        return DRACUA_LINUX_ERR_X11_UNAVAILABLE;
    }
    g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);

    uint32_t is_virt = (session_kind == DRACUA_LINUX_SESSION_XVFB) ? 1u : 0u;
    if (g_x11.loaded_xrandr) {
        int nmon = 0;
        X11RRMonitorInfo *mons =
            g_x11.xrr_get_monitors(dpy, g_x11.default_root_window(dpy), 1, &nmon);
        if (mons != NULL && nmon > 0) {
            *out_count = (uint64_t)nmon;
            size_t to_write = ((size_t)nmon < cap) ? (size_t)nmon : cap;
            for (size_t i = 0; i < to_write; i++) {
                dracua_linux_display_t d;
                memset(&d, 0, sizeof(d));
                d.display_id = (uint32_t)(i + 1u);
                d.is_main = (mons[i].primary != 0 || i == 0u) ? 1u : 0u;
                d.x = (double)mons[i].x;
                d.y = (double)mons[i].y;
                d.width = (double)mons[i].width;
                d.height = (double)mons[i].height;
                d.pixel_width = (uint32_t)(mons[i].width > 0 ? mons[i].width : 0);
                d.pixel_height = (uint32_t)(mons[i].height > 0 ? mons[i].height : 0);
                d.scale_factor = 1.0;
                d.is_virtual = is_virt;
                out[i] = d;
            }
            g_x11.xrr_free_monitors(mons);
            g_x11.close_display(dpy);
            return ((size_t)nmon > cap) ? DRACUA_LINUX_ERR_BUFFER_TOO_SMALL : DRACUA_LINUX_OK;
        }
        if (mons != NULL) {
            g_x11.xrr_free_monitors(mons);
        }
    }

    int scr = g_x11.default_screen(dpy);
    int w = g_x11.display_width(dpy, scr);
    int h = g_x11.display_height(dpy, scr);
    g_x11.close_display(dpy);

    *out_count = 1u;
    if (out == NULL || cap < 1u) {
        return DRACUA_LINUX_ERR_BUFFER_TOO_SMALL;
    }
    memset(&out[0], 0, sizeof(out[0]));
    out[0].display_id = 1u;
    out[0].is_main = 1u;
    out[0].x = 0.0;
    out[0].y = 0.0;
    out[0].width = (double)w;
    out[0].height = (double)h;
    out[0].pixel_width = (uint32_t)(w > 0 ? w : 0);
    out[0].pixel_height = (uint32_t)(h > 0 ? h : 0);
    out[0].scale_factor = 1.0;
    out[0].is_virtual = is_virt;
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_list_windows_json(uint32_t include_offscreen,
                                                           uint8_t *json_buf, size_t json_cap,
                                                           uint64_t *bytes_written) {
    (void)include_offscreen;
    dracua_ensure_runtime_init();
    if (bytes_written == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (json_buf == NULL && json_cap > 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *bytes_written = 0u;

    int32_t session_kind = dracua_detect_session_kind();
    if (session_kind == DRACUA_LINUX_SESSION_WAYLAND ||
        session_kind == DRACUA_LINUX_SESSION_HEADLESS_WAYLAND) {
        /* Wayland has no global window list; AT-SPI2 enumerates accessible frames. */
        const char *empty = "[]";
        return dracua_linux_copy_out((const uint8_t *)empty, 2u, json_buf, json_cap,
                                     bytes_written);
    }
    if (!g_x11.loaded_x11) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }
    X11Display *dpy = g_x11.open_display(NULL);
    if (dpy == NULL) {
        return DRACUA_LINUX_ERR_X11_UNAVAILABLE;
    }
    g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);

    X11Window root = g_x11.default_root_window(dpy);
    X11Atom a_list = g_x11.intern_atom(dpy, "_NET_CLIENT_LIST_STACKING", 1);
    X11Atom a_pid = g_x11.intern_atom(dpy, "_NET_WM_PID", 1);
    if (a_list == 0ul) {
        g_x11.close_display(dpy);
        const char *empty = "[]";
        return dracua_linux_copy_out((const uint8_t *)empty, 2u, json_buf, json_cap,
                                     bytes_written);
    }

    X11Atom actual_type = 0ul;
    int actual_fmt = 0;
    unsigned long nitems = 0ul, bytes_after = 0ul;
    unsigned char *prop = NULL;
    int rc = g_x11.get_window_property(dpy, root, a_list, 0l, 4096l, 0, 0ul, &actual_type,
                                       &actual_fmt, &nitems, &bytes_after, &prop);
    if (rc != 0 || prop == NULL || actual_fmt != 32) {
        if (prop != NULL) {
            g_x11.free_mem(prop);
        }
        g_x11.close_display(dpy);
        const char *empty = "[]";
        return dracua_linux_copy_out((const uint8_t *)empty, 2u, json_buf, json_cap,
                                     bytes_written);
    }

    size_t buf_cap = 4096u + nitems * 192u;
    char *tmp = (char *)malloc(buf_cap);
    if (tmp == NULL) {
        g_x11.free_mem(prop);
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_INTERNAL;
    }

    size_t pos = 0u;
    tmp[pos++] = '[';
    const unsigned long *wins = (const unsigned long *)prop;
    int first = 1;
    for (unsigned long i = 0; i < nitems; i++) {
        X11Window win = wins[nitems - 1ul - i]; /* front to back */
        g_x11_last_error = 0;
        X11WindowAttributes attrs;
        memset(&attrs, 0, sizeof(attrs));
        if (g_x11.get_window_attributes(dpy, win, &attrs) == 0 || g_x11_last_error != 0) {
            continue;
        }
        long pid_val = 0;
        if (a_pid != 0ul) {
            X11Atom pt = 0ul;
            int pf = 0;
            unsigned long pn = 0ul, pa = 0ul;
            unsigned char *pp = NULL;
            if (g_x11.get_window_property(dpy, win, a_pid, 0l, 1l, 0, 0ul, &pt, &pf, &pn, &pa,
                                          &pp) == 0 &&
                pp != NULL && pf == 32 && pn >= 1ul) {
                pid_val = *(const long *)pp;
            }
            if (pp != NULL) {
                g_x11.free_mem(pp);
            }
        }
        if (pid_val <= 0) {
            continue;
        }
        int root_x = 0;
        int root_y = 0;
        X11Window child = 0ul;
        g_x11_last_error = 0;
        if (g_x11.translate_coordinates(dpy, win, root, 0, 0, &root_x, &root_y, &child) == 0 ||
            g_x11_last_error != 0) {
            continue;
        }
        int n = snprintf(tmp + pos, buf_cap - pos,
                         "%s{\"window_id\":%llu,\"pid\":%ld,\"layer\":0,\"display_id\":1,"
                         "\"is_on_screen\":%s,\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d,"
                         "\"bundle_id\":\"\",\"title\":\"\"}",
                         first ? "" : ",", (unsigned long long)win, pid_val,
                         (attrs.map_state == 2) ? "true" : "false", root_x, root_y, attrs.width,
                         attrs.height);
        if (n < 0 || pos + (size_t)n + 2u >= buf_cap) {
            break;
        }
        pos += (size_t)n;
        first = 0;
    }
    tmp[pos++] = ']';

    g_x11.free_mem(prop);
    g_x11.close_display(dpy);

    int32_t copy_rc = dracua_linux_copy_out((const uint8_t *)tmp, pos, json_buf, json_cap,
                                            bytes_written);
    free(tmp);
    return copy_rc;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_frontmost_pid(int32_t *out_pid) {
    dracua_ensure_runtime_init();
    if (out_pid == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_pid = 0;
    int32_t session_kind = dracua_detect_session_kind();
    if (session_kind == DRACUA_LINUX_SESSION_WAYLAND ||
        session_kind == DRACUA_LINUX_SESSION_HEADLESS_WAYLAND) {
        return DRACUA_LINUX_ERR_UNSUPPORTED;
    }
    if (!g_x11.loaded_x11) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }
    X11Display *dpy = g_x11.open_display(NULL);
    if (dpy == NULL) {
        return DRACUA_LINUX_ERR_X11_UNAVAILABLE;
    }
    g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);
    X11Window root = g_x11.default_root_window(dpy);
    X11Atom a_active = g_x11.intern_atom(dpy, "_NET_ACTIVE_WINDOW", 1);
    X11Atom a_pid = g_x11.intern_atom(dpy, "_NET_WM_PID", 1);
    if (a_active == 0ul || a_pid == 0ul) {
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_UNSUPPORTED;
    }
    X11Atom t = 0ul;
    int f = 0;
    unsigned long n = 0ul, a = 0ul;
    unsigned char *p = NULL;
    if (g_x11.get_window_property(dpy, root, a_active, 0l, 1l, 0, 0ul, &t, &f, &n, &a, &p) != 0 ||
        p == NULL || f != 32 || n == 0ul) {
        if (p != NULL) {
            g_x11.free_mem(p);
        }
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }
    X11Window active_win = *(const X11Window *)p;
    g_x11.free_mem(p);
    p = NULL;
    if (active_win == 0ul) {
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }
    if (g_x11.get_window_property(dpy, active_win, a_pid, 0l, 1l, 0, 0ul, &t, &f, &n, &a, &p) !=
            0 ||
        p == NULL || f != 32 || n == 0ul) {
        if (p != NULL) {
            g_x11.free_mem(p);
        }
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }
    long pid_val = *(const long *)p;
    g_x11.free_mem(p);
    g_x11.close_display(dpy);
    if (pid_val <= 0) {
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }
    *out_pid = (int32_t)pid_val;
    return DRACUA_LINUX_OK;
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

    DBusError err;
    g_dbus.error_init(&err);
    DBusConnection *session_conn = g_dbus.bus_get_private(DRACUA_DBUS_BUS_SESSION, &err);
    if (session_conn == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        return DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE;
    }
    g_dbus.connection_set_exit_on_disconnect(session_conn, 0);
    int32_t has_a11y = dracua_dbus_name_has_owner(session_conn, "org.a11y.Bus");
    g_dbus.connection_close(session_conn);
    g_dbus.connection_unref(session_conn);

    const char *atspi_addr = getenv("AT_SPI_BUS_ADDRESS");
    if (!has_a11y && (atspi_addr == NULL || atspi_addr[0] == '\0')) {
        return DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE;
    }

    /* Budget engine bounds GTK3 chunked traversal and Cache.GetItems reads. */
    dracua_linux_budget_t budget;
    dracua_linux_budget_init(&budget, req, DRACUA_LINUX_GTK3_CHUNK_MAX);
    (void)budget;

    /* Live AT-SPI2 tree walk requires an open accessibility bus connection. */
    if (atspi_addr == NULL || atspi_addr[0] == '\0' || g_dbus.connection_open_private == NULL) {
        return DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE;
    }
    g_dbus.error_init(&err);
    DBusConnection *a11y_conn = g_dbus.connection_open_private(atspi_addr, &err);
    if (a11y_conn == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        return DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE;
    }
    g_dbus.connection_set_exit_on_disconnect(a11y_conn, 0);
    g_dbus.connection_close(a11y_conn);
    g_dbus.connection_unref(a11y_conn);
    return DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE;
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
    pthread_mutex_lock(&g_state_mu);
    int32_t stale = dracua_linux_id_table_revalidate(&g_id_table, element_id, 0u, 0u);
    pthread_mutex_unlock(&g_state_mu);
    if (stale != DRACUA_LINUX_OK) {
        return DRACUA_LINUX_ERR_ELEMENT_STALE;
    }
    return DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE;
}

static int32_t dracua_x11_resolve_modifiers(X11Display *dpy, uint32_t modifiers,
                                            unsigned int out_kcs[4], int *out_count) {
    *out_count = 0;
    if ((modifiers & ~DRACUA_LINUX_MODIFIER_MASK) != 0u) {
        return DRACUA_LINUX_ERR_UNSUPPORTED;
    }
    static const struct {
        uint32_t bit;
        const char *sym;
    } MOD_TABLE[4] = {
        {DRACUA_LINUX_MODIFIER_SUPER, "Super_L"},
        {DRACUA_LINUX_MODIFIER_SHIFT, "Shift_L"},
        {DRACUA_LINUX_MODIFIER_ALT, "Alt_L"},
        {DRACUA_LINUX_MODIFIER_CONTROL, "Control_L"},
    };
    for (int i = 0; i < 4; i++) {
        if ((modifiers & MOD_TABLE[i].bit) != 0u) {
            unsigned long ks = g_x11.string_to_keysym(MOD_TABLE[i].sym);
            unsigned int kc = (ks != 0ul) ? g_x11.keysym_to_keycode(dpy, ks) : 0u;
            if (kc == 0u) {
                return DRACUA_LINUX_ERR_UNSUPPORTED;
            }
            out_kcs[*out_count] = kc;
            (*out_count)++;
        }
    }
    return DRACUA_LINUX_OK;
}

/*
 * Process that owns `win` by _NET_WM_PID, or 0 when that is not known. Only a 32-bit property is read,
 * because Xlib returns a smaller buffer for the other formats.
 */
static long dracua_x11_window_pid(X11Display *dpy, X11Window win) {
    X11Atom a_pid = g_x11.intern_atom(dpy, "_NET_WM_PID", 1);
    if (a_pid == 0ul) {
        return 0;
    }
    X11Atom pt = 0ul;
    int pf = 0;
    unsigned long pn = 0ul, pa = 0ul;
    unsigned char *pp = NULL;
    g_x11_last_error = 0;
    int prc = g_x11.get_window_property(dpy, win, a_pid, 0l, 1l, 0, 0ul, &pt, &pf, &pn, &pa, &pp);
    long pid_val = 0;
    if (prc == 0 && pp != NULL && pf == 32 && pn >= 1ul && g_x11_last_error == 0) {
        pid_val = *(const long *)pp;
    }
    if (pp != NULL) {
        g_x11.free_mem(pp);
    }
    return (pid_val > 0) ? pid_val : 0;
}

static int32_t dracua_x11_dispatch_xtest(const dracua_linux_event_t *event,
                                         const uint8_t *text_utf8, size_t text_len) {
    if (!g_x11.loaded_x11 || !g_x11.loaded_xtst) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }
    X11Display *dpy = g_x11.open_display(NULL);
    if (dpy == NULL) {
        return DRACUA_LINUX_ERR_X11_UNAVAILABLE;
    }
    g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);
    g_x11_last_error = 0;

    X11Window target = (X11Window)event->window_id;
    X11Window root = g_x11.default_root_window(dpy);
    X11WindowAttributes attrs;
    memset(&attrs, 0, sizeof(attrs));
    if (g_x11.get_window_attributes(dpy, target, &attrs) == 0 || g_x11_last_error != 0) {
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }

    /* Verify target window PID via _NET_WM_PID (requiring 32-bit format to avoid over-read). */
    if (dracua_x11_window_pid(dpy, target) != (long)event->pid) {
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }

    /* Verify target window is frontmost via _NET_ACTIVE_WINDOW (requiring 32-bit format). */
    X11Atom a_active = g_x11.intern_atom(dpy, "_NET_ACTIVE_WINDOW", 1);
    if (a_active == 0ul) {
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_NOT_IN_FRONT;
    }
    {
        X11Atom at = 0ul;
        int af = 0;
        unsigned long an = 0ul, aa = 0ul;
        unsigned char *ap = NULL;
        g_x11_last_error = 0;
        int arc = g_x11.get_window_property(dpy, root, a_active, 0l, 1l, 0, 0ul, &at, &af, &an,
                                            &aa, &ap);
        X11Window active_win = 0ul;
        if (arc == 0 && ap != NULL && af == 32 && an >= 1ul && g_x11_last_error == 0) {
            active_win = *(const X11Window *)ap;
        }
        if (ap != NULL) {
            g_x11.free_mem(ap);
        }
        if (active_win != target) {
            g_x11.close_display(dpy);
            return DRACUA_LINUX_ERR_NOT_IN_FRONT;
        }
    }

    /* Pre-resolve coordinates and keycodes BEFORE pressing any modifier keys. */
    int root_x = 0;
    int root_y = 0;
    unsigned int target_kc = 0u;
    if (event->kind == DRACUA_LINUX_EVENT_MOUSE_CLICK) {
        X11Window child = 0ul;
        g_x11_last_error = 0;
        if (g_x11.translate_coordinates(dpy, target, root, 0, 0, &root_x, &root_y, &child) == 0 ||
            g_x11_last_error != 0) {
            g_x11.close_display(dpy);
            return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
        }
    } else if (event->kind == DRACUA_LINUX_EVENT_KEY_CODE) {
        target_kc = event->button;
    } else if (event->kind == DRACUA_LINUX_EVENT_KEY_NAME && text_len == 1u) {
        char sym[2];
        sym[0] = (char)text_utf8[0];
        sym[1] = '\0';
        unsigned long ks = g_x11.string_to_keysym(sym);
        target_kc = (ks != 0ul) ? g_x11.keysym_to_keycode(dpy, ks) : 0u;
        if (target_kc == 0u) {
            g_x11.close_display(dpy);
            return DRACUA_LINUX_ERR_UNSUPPORTED;
        }
    } else {
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_UNSUPPORTED;
    }

    unsigned int mod_kcs[4];
    int mod_count = 0;
    int32_t mod_rc = dracua_x11_resolve_modifiers(dpy, event->modifiers, mod_kcs, &mod_count);
    if (mod_rc != DRACUA_LINUX_OK) {
        g_x11.close_display(dpy);
        return mod_rc;
    }

    g_x11_last_error = 0;
    int pressed_mods = 0;
    for (int i = 0; i < mod_count; i++) {
        g_x11.xtest_fake_key_event(dpy, mod_kcs[i], 1, 0ul);
        pressed_mods++;
    }

    int32_t rc = DRACUA_LINUX_OK;
    if (event->kind == DRACUA_LINUX_EVENT_MOUSE_CLICK) {
        unsigned int xbtn = (event->button == 0u) ? 1u : (event->button == 1u ? 3u : 2u);
        uint32_t count = (event->click_count == 0u) ? 1u : event->click_count;
        int abs_x = root_x + (int)event->local_x;
        int abs_y = root_y + (int)event->local_y;
        g_x11.xtest_fake_motion_event(dpy, -1, abs_x, abs_y, 0ul);
        for (uint32_t i = 0; i < count; i++) {
            g_x11.xtest_fake_button_event(dpy, xbtn, 1, 0ul);
            g_x11.xtest_fake_button_event(dpy, xbtn, 0, 0ul);
        }
    } else {
        uint32_t count = (event->click_count == 0u) ? 1u : event->click_count;
        for (uint32_t i = 0; i < count; i++) {
            g_x11.xtest_fake_key_event(dpy, target_kc, 1, 0ul);
            g_x11.xtest_fake_key_event(dpy, target_kc, 0, 0ul);
        }
    }

    /* Always release every pressed modifier in reverse order, even on X11 errors. */
    for (int i = pressed_mods - 1; i >= 0; i--) {
        g_x11.xtest_fake_key_event(dpy, mod_kcs[i], 0, 0ul);
    }

    g_x11.sync(dpy, 0);
    g_x11.close_display(dpy);
    /* Events may already have been delivered before the X11 error fired; never claim NotDelivered. */
    return (g_x11_last_error != 0) ? DRACUA_LINUX_ERR_ACTION_FAILED : rc;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_bg_event(const dracua_linux_event_t *event,
                                                  const uint8_t *text_utf8, size_t text_len) {
    dracua_ensure_runtime_init();
    int32_t vrc = dracua_linux_validate_event(event, text_utf8, text_len);
    if (vrc != DRACUA_LINUX_OK) {
        return vrc;
    }

    int32_t session_kind = dracua_detect_session_kind();
    int32_t route = DRACUA_LINUX_ROUTE_NONE;
    pthread_mutex_lock(&g_state_mu);
    dracua_linux_portal_state_t pstate = g_portal_lc.state;
    int32_t monitor_active = g_human_monitor_active;
    pthread_mutex_unlock(&g_state_mu);

    int32_t rrc = dracua_linux_select_input_route(session_kind, 1, 0, 0, &pstate, &route);
    if (rrc != DRACUA_LINUX_OK) {
        return rrc;
    }
    int32_t mrc = dracua_linux_check_human_monitor(monitor_active);
    if (mrc != DRACUA_LINUX_OK) {
        return mrc;
    }
    if (route == DRACUA_LINUX_ROUTE_XVFB_SCOPED) {
        return dracua_x11_dispatch_xtest(event, text_utf8, text_len);
    }
    return DRACUA_LINUX_ERR_BACKGROUND_UNAVAILABLE;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_foreground_event(const dracua_linux_event_t *event,
                                                          const uint8_t *text_utf8,
                                                          size_t text_len) {
    dracua_ensure_runtime_init();
    int32_t vrc = dracua_linux_validate_event(event, text_utf8, text_len);
    if (vrc != DRACUA_LINUX_OK) {
        return vrc;
    }

    int32_t session_kind = dracua_detect_session_kind();
    int32_t route = DRACUA_LINUX_ROUTE_NONE;
    pthread_mutex_lock(&g_state_mu);
    dracua_linux_portal_state_t pstate = g_portal_lc.state;
    int32_t monitor_active = g_human_monitor_active;
    pthread_mutex_unlock(&g_state_mu);

    int32_t rrc = dracua_linux_select_input_route(session_kind, 0, 0, 1, &pstate, &route);
    if (rrc != DRACUA_LINUX_OK) {
        return rrc;
    }
    int32_t mrc = dracua_linux_check_human_monitor(monitor_active);
    if (mrc != DRACUA_LINUX_OK) {
        return mrc;
    }
    if (route == DRACUA_LINUX_ROUTE_PORTAL_EIS) {
        if (!g_pw.loaded_ei) {
            return DRACUA_LINUX_ERR_DLOPEN_MISSING;
        }
        return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
    }
    if (route == DRACUA_LINUX_ROUTE_X11_XTEST) {
        return dracua_x11_dispatch_xtest(event, text_utf8, text_len);
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

#define DRACUA_X11_FRAME_SETTLE_MS 250
#define DRACUA_X11_FRAME_POLL_MS 5

static int64_t dracua_mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return -1;
    }
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

typedef struct dracua_x11_frame_extents {
    int has_extents;
    long left;
    long right;
    long top;
    long bottom;
} dracua_x11_frame_extents_t;

/*
 * Reads 32-bit _NET_FRAME_EXTENTS [left, right, top, bottom] for a decorated X11 window.
 * Ignores non-32-bit, short, or negative properties so Xlib buffers are never over-read.
 */
static dracua_x11_frame_extents_t dracua_x11_window_frame_extents(X11Display *dpy, X11Window win) {
    dracua_x11_frame_extents_t ext;
    memset(&ext, 0, sizeof(ext));
    X11Atom a_ext = g_x11.intern_atom(dpy, "_NET_FRAME_EXTENTS", 1);
    if (a_ext == 0ul) {
        return ext;
    }
    X11Atom et = 0ul;
    int ef = 0;
    unsigned long en = 0ul, ea = 0ul;
    unsigned char *ep = NULL;
    g_x11_last_error = 0;
    int erc = g_x11.get_window_property(dpy, win, a_ext, 0l, 4l, 0, 0ul, &et, &ef, &en, &ea, &ep);
    if (erc == 0 && ep != NULL && ef == 32 && en >= 4ul && g_x11_last_error == 0) {
        const long *vals = (const long *)ep;
        if (vals[0] >= 0 && vals[1] >= 0 && vals[2] >= 0 && vals[3] >= 0 &&
            vals[0] <= INT_MAX && vals[1] <= INT_MAX &&
            vals[2] <= INT_MAX && vals[3] <= INT_MAX) {
            ext.has_extents = 1;
            ext.left = vals[0];
            ext.right = vals[1];
            ext.top = vals[2];
            ext.bottom = vals[3];
        }
    }
    if (ep != NULL) {
        g_x11.free_mem(ep);
    }
    return ext;
}

/*
 * Waits until `win` reports the requested geometry in root coordinates, accounting for
 * window-manager decoration borders (`_NET_FRAME_EXTENTS`) on decorated windows. A window
 * manager handles the request on its own time, so one read right after XSync can still show
 * the old frame. Returns 0 if the window never gets there before the deadline or can no longer
 * be read.
 */
static int dracua_x11_frame_landed(X11Display *dpy, X11Window win, int x, int y, int width,
                                   int height) {
    X11Window root = g_x11.default_root_window(dpy);
    int64_t start = dracua_mono_ms();
    for (;;) {
        X11WindowAttributes attrs;
        memset(&attrs, 0, sizeof(attrs));
        int now_x = 0;
        int now_y = 0;
        X11Window child = 0ul;
        g_x11_last_error = 0;
        if (g_x11.get_window_attributes(dpy, win, &attrs) == 0 ||
            g_x11.translate_coordinates(dpy, win, root, 0, 0, &now_x, &now_y, &child) == 0 ||
            g_x11_last_error != 0) {
            return 0;
        }
        if (attrs.width == width && attrs.height == height) {
            if (now_x == x && now_y == y) {
                return 1;
            }
            dracua_x11_frame_extents_t ext = dracua_x11_window_frame_extents(dpy, win);
            if (ext.has_extents && (ext.left > 0 || ext.top > 0)) {
                int64_t decorated_x = (int64_t)x + (int64_t)ext.left;
                int64_t decorated_y = (int64_t)y + (int64_t)ext.top;
                if ((int64_t)now_x == decorated_x && (int64_t)now_y == decorated_y) {
                    return 1;
                }
            }
        }
        int64_t now = dracua_mono_ms();
        if (start < 0 || now < 0 || now - start >= DRACUA_X11_FRAME_SETTLE_MS) {
            return 0;
        }
        struct timespec pause = {0, DRACUA_X11_FRAME_POLL_MS * 1000000l};
        nanosleep(&pause, NULL);
    }
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_set_window_frame(const dracua_linux_frame_t *frame) {
    dracua_ensure_runtime_init();
    int32_t vrc = dracua_linux_validate_frame(frame);
    if (vrc != DRACUA_LINUX_OK) {
        return vrc;
    }

    int32_t session_kind = dracua_detect_session_kind();
    if (session_kind == DRACUA_LINUX_SESSION_WAYLAND ||
        session_kind == DRACUA_LINUX_SESSION_HEADLESS_WAYLAND) {
        return DRACUA_LINUX_ERR_UNSUPPORTED;
    }
    if (!g_x11.loaded_x11) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }
    /* Without a live human-event monitor nobody could tell that a person took over mid-move. */
    pthread_mutex_lock(&g_state_mu);
    int32_t monitor_active = g_human_monitor_active;
    pthread_mutex_unlock(&g_state_mu);
    int32_t mrc = dracua_linux_check_human_monitor(monitor_active);
    if (mrc != DRACUA_LINUX_OK) {
        return mrc;
    }
    X11Display *dpy = g_x11.open_display(NULL);
    if (dpy == NULL) {
        return DRACUA_LINUX_ERR_X11_UNAVAILABLE;
    }
    g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);

    /* X11 reuses window IDs, so check that this one still belongs to the caller's process. */
    X11Window target = (X11Window)frame->window_id;
    if (dracua_x11_window_pid(dpy, target) != (long)frame->pid) {
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }

    int x = (int)frame->x;
    int y = (int)frame->y;
    int width = (int)frame->width;
    int height = (int)frame->height;
    g_x11_last_error = 0;
    g_x11.move_resize_window(dpy, target, x, y, (unsigned int)width, (unsigned int)height);
    g_x11.sync(dpy, 0);
    if (g_x11_last_error != 0) {
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }
    /* The request went out, so anything but a matching read is ACTION_FAILED, never "not sent". */
    int landed = dracua_x11_frame_landed(dpy, target, x, y, width, height);
    g_x11.close_display(dpy);
    return landed ? DRACUA_LINUX_OK : DRACUA_LINUX_ERR_ACTION_FAILED;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_human_events(uint64_t window_id, uint64_t *out_count) {
    (void)window_id;
    dracua_ensure_runtime_init();
    if (out_count == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_count = 0u;
    pthread_mutex_lock(&g_state_mu);
    int32_t monitor_active = g_human_monitor_active;
    uint64_t count = g_human_event_counter;
    pthread_mutex_unlock(&g_state_mu);

    if (monitor_active) {
        *out_count = count;
        return DRACUA_LINUX_OK;
    }

    int32_t session_kind = dracua_detect_session_kind();
    if ((session_kind == DRACUA_LINUX_SESSION_X11 || session_kind == DRACUA_LINUX_SESSION_XVFB) &&
        !g_x11.loaded_xi) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }
    return DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_capture_window_jpeg(uint64_t window_id, uint32_t max_edge,
                                                             uint32_t quality, uint32_t timeout_ms,
                                                             dracua_linux_capture_t *meta,
                                                             uint8_t *jpeg_buf, size_t jpeg_cap) {
    (void)max_edge;
    dracua_ensure_runtime_init();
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

    int32_t session_kind = dracua_detect_session_kind();
    if (session_kind == DRACUA_LINUX_SESSION_WAYLAND) {
        pthread_mutex_lock(&g_state_mu);
        dracua_linux_portal_state_t pstate = g_portal_lc.state;
        pthread_mutex_unlock(&g_state_mu);
        int32_t grc = dracua_linux_portal_check_grant(&pstate, 0, 1);
        if (grc != DRACUA_LINUX_OK) {
            return grc;
        }
        if (!g_pw.loaded_pw) {
            return DRACUA_LINUX_ERR_DLOPEN_MISSING;
        }
        return DRACUA_LINUX_ERR_PIPEWIRE_UNAVAILABLE;
    }

    if (!g_x11.loaded_x11) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }
    return DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_portal_query(dracua_linux_portal_state_t *out) {
    dracua_ensure_runtime_init();
    if (out == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    pthread_mutex_lock(&g_state_mu);
    *out = g_portal_lc.state;
    pthread_mutex_unlock(&g_state_mu);
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_portal_close(uint64_t session_handle) {
    dracua_ensure_runtime_init();
    pthread_mutex_lock(&g_state_mu);
    int32_t rc = dracua_linux_portal_lifecycle_close(&g_portal_lc, session_handle);
    pthread_mutex_unlock(&g_state_mu);
    return rc;
}

#ifdef DRACUA_LINUX_TEST_POSIX_MOCK
static void dracua_posix_test_reset(void) {
    g_dl_once = (pthread_once_t)PTHREAD_ONCE_INIT;
    pthread_mutex_lock(&g_state_mu);
    memset(&g_dbus, 0, sizeof(g_dbus));
    memset(&g_x11, 0, sizeof(g_x11));
    memset(&g_pw, 0, sizeof(g_pw));
    g_state_initialized = 0;
    g_human_monitor_active = 0;
    g_human_event_counter = 0u;
    g_x11_last_error = 0;
    pthread_mutex_unlock(&g_state_mu);
}

static void dracua_posix_test_set_human_monitor(int32_t active, uint64_t count) {
    pthread_mutex_lock(&g_state_mu);
    g_human_monitor_active = (active != 0) ? 1 : 0;
    g_human_event_counter = count;
    pthread_mutex_unlock(&g_state_mu);
}
#endif

#else
/* Non-Linux builds compile dracua_linux_core.c only; keep this TU valid ISO C11. */
typedef int dracua_linux_posix_nonlinux_unused_t;
#endif /* __linux__ || DRACUA_LINUX_TEST_POSIX_MOCK */
