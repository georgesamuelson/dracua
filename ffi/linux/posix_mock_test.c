/*
 * Tier 1 POSIX runtime mock tests for ffi/linux/dracua_linux_posix.c.
 *
 * Compiles the real Linux body of dracua_linux_posix.c on macOS and Linux against
 * in-memory fake dlopen/dlsym handles for libdbus-1.so.3, libX11.so.6, libXtst.so.6,
 * and libXi.so.6 under ASan + UBSan.
 * Touches no real display server, D-Bus service, or desktop window.
 */
/* glibc hides clock_gettime, nanosleep, memfd_create, and F_SEAL_* under strict -std=c11. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#define DRACUA_LINUX_TEST_POSIX_MOCK 1

#include "dracua_linux_core.c"
#include "dracua_linux_posix.c"
#include "dracua_linux_atspi.c"
#include "dracua_linux_capture.c"
#include "dracua_linux_portal.c"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#include <sys/mman.h>
#endif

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
    MOCK_DBUS_REPLY_VARIANT_U32 = 2,
    MOCK_DBUS_REPLY_TREE = 3
} mock_dbus_reply_kind_t;

typedef struct mock_dbus_node {
    int type;
    uint32_t uval;
    int32_t ival;
    uint32_t bval;
    char sval[192];
    int first_child;
    int next_sibling;
} mock_dbus_node_t;

struct DBusMessage {
    char destination[128];
    char path[128];
    char iface[128];
    char method[128];
    char arg0[128];
    char arg1[128];
    int32_t iarg0;
    int32_t iarg1;
    int arg_count;
    int auto_start; /* libdbus defaults to 1: the bus may start the destination service. */

    mock_dbus_reply_kind_t reply_kind;
    uint32_t bool_val;
    uint32_t u32_val;
    int msg_type;
    mock_dbus_node_t *nodes;
    int node_count;
    int node_cap;
    int has_append_root;
    int append_root;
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
    int have_xrandr;
    int have_xext;
    int have_xcomp;
    int have_pw;
    int have_ei;
    const char *env_xdg_state;
    const char *env_home;
    int env_xauthority_set;
    char env_xauthority_buf[512];
    char last_opened_display[64];
    char last_opened_xauthority[512];
    int x11_open_display_calls;

    /* Portal / EIS mock configuration. */
    int portal_mode; /* 0=off, 1=allow, 2=cancel(1), 3=wlroots sc-only */
    int portal_match_subscribed;
    int portal_create_calls;
    int portal_match_before_create;
    int portal_start_calls;
    int portal_create_has_handle_token;
    int portal_create_has_session_handle_token;
    int portal_start_has_parent_window;
    int portal_eis_has_session_and_opts;
    int portal_pop_step;
    int portal_last_resp_status;
    char portal_last_req_path[128];
    const char *portal_reply_token;
    int ei_attach_calls;
    int ei_send_calls;
    int ei_close_calls;
    int32_t ei_next_event;

    /* AT-SPI2 mock configuration. */
    int atspi_mode; /* 0=off, 1=cache a(so), 2=BFS fallback, 3=cache ii */
    int atspi_scenario; /* 0=default, 1=B1, 2=B2, 3=B3, 4=B4, 5=B5, 6=R2 ii negative child_count */
    int atspi_b2_subcase; /* 0=two-win, 1=ambiguous, 2=single-contradict */
    int atspi_b3_batch;
    int atspi_b3_count;
    int atspi_b4_fail_role;
    int atspi_b4_fail_attrs;
    int atspi_b4_text_calls;
    int atspi_b5_subcase; /* 1=GetChildren fail, 2=BFS >256, 3=cache a(so) >256, 4=ii missing, 5=cache >4096, 6=queue overflow */
    int atspi_r2_subcase; /* 1=ii -1 live 5 rows, 2=ii -1 fail, 3=ii -1 >256, 4=ii -1 0 kids, 5=ii 0 no live call, 6=ii 5 control */
    int atspi_r2_target_get_children_calls;
    int atspi_s7_subcase; /* 1=#310 root+badref, 2=#311 tmo+badchild, 3=#311 bad-ii+fullq, 4=#312 pressed, 5=#312 geom+65wins */
    int atspi_s7_tmo_role;
    int atspi_s7_tmo_children;
    int atspi_skip_cache_expected;
    const char *atspi_toolkit;
    const char *atspi_toolkit_version;
    int atspi_fail_parent_prop;
    int atspi_custom_extents;
    int32_t atspi_ext_x;
    int32_t atspi_ext_y;
    int32_t atspi_ext_w;
    int32_t atspi_ext_h;
    int atspi_cache_calls;
    int atspi_text_calls_on_secret;
    int atspi_text_calls_on_normal;
    uint32_t atspi_live_role_override;
    const char *atspi_live_parent_override;
    int atspi_do_action_calls;
    int32_t atspi_last_do_action_idx;
    int atspi_set_text_calls;
    char atspi_last_text_value[128];

    /* Optional multi-window X11 mock table (used when x11_win_count > 0). */
    struct {
        X11Window win;
        long pid;
        int x, y, w, h;
        const char *title;
    } x11_wins[8];
    int x11_win_count;

    /* Optional _GTK_FRAME_EXTENTS [left, right, top, bottom] for target_win. */
    int has_gtk_frame_extents;
    long gtk_frame_ext[4];

    /* X11 capture & PipeWire mock configuration. */
    int x11_fail_xshm;
    int x11_fail_xcomp;
    int x11_xshm_calls;
    int x11_xgetimage_calls;
    int x11_xcomp_redirect_calls;
    int x11_xcomp_unredirect_calls;
    int x11_destroy_image_calls;
    int pw_grab_mode; /* 0=none, 1=memfd-sealed, 2=dmabuf-only, 3=timeout, 4=short-file, 5=wrong-win, 6=unsealed-memfd */
    int x11_de_keymap;

    /* XInput2 monitor mock configuration and pipe-backed raw event queue. */
    int xi_req_major;
    int xi_req_minor;
    int xi_server_minor;
    int xi_select_fail;
    int xi_select_x11_error;
    int xi_select_delay_ms;
    int xi_query_device_null;
    int xi_ext_missing;
    int xi_opcode;
    int xi_xtest_slave_id;
    int xi_extra_xtest_slave_id;
    int xi_query_device_calls;
    int xi_pipe[2];
    pthread_mutex_t xi_queue_mu;
    X11IRawEvent xi_queue[32];
    int xi_evtype_queue[32];
    int xi_q_head;
    int xi_q_tail;

    /* Metadata & RandR mock configuration. */
    const char *win_net_wm_name;
    unsigned long win_net_wm_name_bytes_after;
    const char *win_wm_name;
    const char *win_gtk_app_id;
    const char *win_wm_class;
    size_t win_wm_class_len;
    int monitor_count;
    X11RRMonitorInfo monitors[2];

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
    int dbus_invalid_name_or_path_calls;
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
static int g_handle_xrandr_tag = 4;
static int g_handle_xext_tag = 5;
static int g_handle_xcomp_tag = 6;
static int g_handle_pw_tag = 7;
static int g_handle_ei_tag = 8;
static int g_fake_display_obj = 99;

/* Fake atoms. */
#define ATOM_CLIENT_LIST 101ul
#define ATOM_WM_PID 102ul
#define ATOM_ACTIVE_WINDOW 103ul
#define ATOM_FRAME_EXTENTS 104ul
#define ATOM_NET_WM_NAME 105ul
#define ATOM_WM_NAME 106ul
#define ATOM_GTK_APP_ID 107ul
#define ATOM_WM_CLASS 108ul
#define ATOM_GTK_FRAME_EXTENTS 109ul

/* Fake keysyms / keycodes. */
#define KS_SUPER 0xFFEBul
#define KS_SHIFT 0xFFE1ul
#define KS_ALT 0xFFE9ul
#define KS_CTRL 0xFFE3ul
#define KS_C 0x0063ul
#define KS_Z 0x007Aul
#define KS_LEVEL3 0xFE03ul
#define KS_MODESW 0xFF7Eul

#define KC_SUPER 133u
#define KC_SHIFT 50u
#define KC_ALT 64u
#define KC_CTRL 37u
#define KC_C 54u
#define KC_Z 52u
#define KC_LEVEL3 108u
#define KC_MODESW 203u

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
    /* Stop any running monitor thread BEFORE tearing down mock xi_pipe. */
    dracua_stop_human_monitor();
    if (g_mock.xi_pipe[0] > 0) {
        close(g_mock.xi_pipe[0]);
    }
    if (g_mock.xi_pipe[1] > 0) {
        close(g_mock.xi_pipe[1]);
    }
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.xi_pipe[0] = -1;
    g_mock.xi_pipe[1] = -1;
    pthread_mutex_init(&g_mock.xi_queue_mu, NULL);
    g_mock.env_display = ":0";
    g_mock.env_xdg_session = "x11";
    g_mock.have_dbus = 1;
    g_mock.have_x11 = 1;
    g_mock.have_xtst = 1;
    g_mock.have_xi = 1;
    g_mock.have_xrandr = 1;
    g_mock.xi_opcode = 131;
    g_mock.xi_server_minor = 3;
    g_mock.xi_xtest_slave_id = 4;
    g_mock.xi_extra_xtest_slave_id = 0;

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
    if (dest == NULL || dest[0] == '\0' || strchr(dest, ' ') != NULL ||
        strchr(dest, '!') != NULL || path == NULL || path[0] != '/' ||
        strstr(path, "//") != NULL ||
        (strlen(path) > 1u && path[strlen(path) - 1u] == '/')) {
        g_mock.dbus_invalid_name_or_path_calls++;
    }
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

static int mock_msg_add_node(DBusMessage *msg, int parent, int type, const char *sval,
                             uint32_t uval, int32_t ival, uint32_t bval) {
    if (msg->node_count == msg->node_cap) {
        int ncap = (msg->node_cap == 0) ? 16 : msg->node_cap * 2;
        mock_dbus_node_t *grown = (mock_dbus_node_t *)realloc(
            msg->nodes, (size_t)ncap * sizeof(mock_dbus_node_t));
        if (grown == NULL) {
            return -1;
        }
        msg->nodes = grown;
        msg->node_cap = ncap;
    }
    int id = msg->node_count++;
    mock_dbus_node_t *n = &msg->nodes[id];
    memset(n, 0, sizeof(*n));
    n->type = type;
    n->uval = uval;
    n->ival = ival;
    n->bval = bval;
    n->first_child = -1;
    n->next_sibling = -1;
    if (sval != NULL) {
        mock_copy_str(n->sval, sizeof(n->sval), sval);
    }
    if (parent >= 0) {
        int *link = &msg->nodes[parent].first_child;
        while (*link >= 0) {
            link = &msg->nodes[*link].next_sibling;
        }
        *link = id;
    }
    return id;
}

static DBusMessage *mock_new_tree_reply(void) {
    DBusMessage *reply = (DBusMessage *)calloc(1u, sizeof(DBusMessage));
    if (reply == NULL) {
        return NULL;
    }
    reply->reply_kind = MOCK_DBUS_REPLY_TREE;
    reply->msg_type = DRACUA_DBUS_MESSAGE_TYPE_METHOD_RETURN;
    g_mock.dbus_live_messages++;
    return reply;
}

static int mock_add_ref(DBusMessage *msg, int parent, const char *bus, const char *path) {
    int st = mock_msg_add_node(msg, parent, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
    mock_msg_add_node(msg, st, DRACUA_DBUS_TYPE_STRING, bus, 0u, 0, 0u);
    mock_msg_add_node(msg, st, DRACUA_DBUS_TYPE_OBJECT_PATH, path, 0u, 0, 0u);
    return st;
}

static void mock_add_cache_item_s(DBusMessage *msg, int arr, int use_ii_layout, const char *bus,
                                  const char *path, const char *parent_path,
                                  const char *child_path, const char *const *ifaces, size_t niface,
                                  const char *name, uint32_t role, const char *desc,
                                  uint32_t state0, uint32_t state1) {
    int st = mock_msg_add_node(msg, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
    mock_add_ref(msg, st, bus, path);
    mock_add_ref(msg, st, bus, "/org/a11y/atspi/accessible/root");
    mock_add_ref(msg, st, bus, parent_path);
    if (use_ii_layout) {
        mock_msg_add_node(msg, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 0, 0u);
        mock_msg_add_node(msg, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, child_path ? 1 : 0, 0u);
    } else {
        int ch = mock_msg_add_node(msg, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
        if (child_path != NULL) {
            mock_add_ref(msg, ch, bus, child_path);
        }
    }
    int ia = mock_msg_add_node(msg, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
    for (size_t i = 0u; i < niface; i++) {
        mock_msg_add_node(msg, ia, DRACUA_DBUS_TYPE_STRING, ifaces[i], 0u, 0, 0u);
    }
    mock_msg_add_node(msg, st, DRACUA_DBUS_TYPE_STRING, name, 0u, 0, 0u);
    mock_msg_add_node(msg, st, DRACUA_DBUS_TYPE_UINT32, NULL, role, 0, 0u);
    mock_msg_add_node(msg, st, DRACUA_DBUS_TYPE_STRING, desc, 0u, 0, 0u);
    int sa = mock_msg_add_node(msg, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
    mock_msg_add_node(msg, sa, DRACUA_DBUS_TYPE_UINT32, NULL, state0, 0, 0u);
    mock_msg_add_node(msg, sa, DRACUA_DBUS_TYPE_UINT32, NULL, state1, 0, 0u);
}

static void mock_add_cache_item(DBusMessage *msg, int arr, int use_ii_layout, const char *bus,
                                const char *path, const char *parent_path,
                                const char *child_path, const char *const *ifaces, size_t niface,
                                const char *name, uint32_t role, const char *desc,
                                uint32_t state0) {
    mock_add_cache_item_s(msg, arr, use_ii_layout, bus, path, parent_path, child_path, ifaces,
                          niface, name, role, desc, state0, 0u);
}

static int mock_dbus_message_get_type(DBusMessage *msg) {
    return (msg != NULL) ? msg->msg_type : 0;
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
        } else if (arg_type == DRACUA_DBUS_TYPE_INT32) {
            const int32_t *ip = va_arg(ap, const int32_t *);
            if (msg->arg_count == 0) {
                msg->iarg0 = ip ? *ip : 0;
            } else if (msg->arg_count == 1) {
                msg->iarg1 = ip ? *ip : 0;
            }
            msg->arg_count++;
        } else if (arg_type == DRACUA_DBUS_TYPE_UINT32) {
            const uint32_t *up = va_arg(ap, const uint32_t *);
            if (msg->arg_count == 0) {
                msg->iarg0 = up ? (int32_t)(*up) : 0;
            } else if (msg->arg_count == 1) {
                msg->iarg1 = up ? (int32_t)(*up) : 0;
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

static DBusMessage *mock_handle_atspi_r1_scenarios(DBusMessage *msg, DBusError *err) {
    static const char *const ALL_IFACES[4] = {
        "org.a11y.atspi.Action", "org.a11y.atspi.Component",
        "org.a11y.atspi.Text", "org.a11y.atspi.EditableText"
    };
    static const char *const TEXT_IFACES[1] = {"org.a11y.atspi.Text"};
    static const char *const ACT_IFACES[1] = {"org.a11y.atspi.Action"};
    const char *bus = ":1.42";
    const char *p_root = "/org/a11y/atspi/accessible/root";

    if (strcmp(msg->iface, "org.a11y.Bus") == 0 && strcmp(msg->method, "GetAddress") == 0) {
        DBusMessage *r = mock_new_tree_reply();
        mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRING, "unix:path=/tmp/mock-a11y", 0u, 0, 0u);
        return r;
    }
    if (strcmp(msg->iface, "org.freedesktop.DBus") == 0 &&
        strcmp(msg->method, "GetConnectionUnixProcessID") == 0) {
        DBusMessage *r = mock_new_tree_reply();
        mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_UINT32, NULL, 4242u, 0, 0u);
        return r;
    }
    if (strcmp(msg->iface, "org.freedesktop.DBus.Properties") == 0 &&
        strcmp(msg->method, "Get") == 0 &&
        strcmp(msg->arg0, "org.a11y.atspi.Application") == 0 &&
        strcmp(msg->arg1, "ToolkitName") == 0) {
        DBusMessage *r = mock_new_tree_reply();
        int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
        mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING,
                          g_mock.atspi_toolkit ? g_mock.atspi_toolkit : "gtk4", 0u, 0, 0u);
        return r;
    }

    /* Scenario 1: B1 GNOME atspi-constants.h roles & states. */
    if (g_mock.atspi_scenario == 1) {
        const char *p_f1 = "/org/b1/frame";
        const char *p_w2 = "/org/b1/window";
        const char *p_entry = "/org/b1/entry";
        const char *p_text = "/org/b1/text";
        const char *p_link = "/org/b1/link";
        const char *p_cb = "/org/b1/cb";
        const char *p_tog = "/org/b1/toggle";
        const char *p_tb = "/org/b1/toolbar";
        if (strcmp(msg->iface, "org.freedesktop.DBus.Properties") == 0 &&
            strcmp(msg->method, "Get") == 0 &&
            strcmp(msg->arg0, "org.a11y.atspi.Accessible") == 0 &&
            strcmp(msg->arg1, "Name") == 0) {
            const char *nm = "Node";
            if (strcmp(msg->path, p_root) == 0) nm = "org.example.B1";
            else if (strcmp(msg->path, p_f1) == 0) nm = "Main Frame";
            else if (strcmp(msg->path, p_w2) == 0) nm = "Aux Window";
            DBusMessage *r = mock_new_tree_reply();
            int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, nm, 0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->method, "GetChildren") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                if (strcmp(msg->destination, "org.a11y.atspi.Registry") == 0) {
                    mock_add_ref(r, arr, bus, p_root);
                } else if (strcmp(msg->path, p_root) == 0) {
                    mock_add_ref(r, arr, bus, p_f1);
                    mock_add_ref(r, arr, bus, p_w2);
                }
                return r;
            }
            if (strcmp(msg->method, "GetRole") == 0) {
                uint32_t role = 61u;
                if (strcmp(msg->path, p_f1) == 0) role = 23u;      /* ATSPI_ROLE_FRAME */
                else if (strcmp(msg->path, p_w2) == 0) role = 69u; /* ATSPI_ROLE_WINDOW */
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_UINT32, NULL, role, 0, 0u);
                return r;
            }
            if (strcmp(msg->method, "GetAttributes") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Cache") == 0 && strcmp(msg->method, "GetItems") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            /* Frame root with 6 children exercising exact GNOME constants. */
            int st = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_add_ref(r, st, bus, p_f1);
            mock_add_ref(r, st, bus, p_root);
            mock_add_ref(r, st, bus, p_root);
            int ch = mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_add_ref(r, ch, bus, p_entry);
            mock_add_ref(r, ch, bus, p_text);
            mock_add_ref(r, ch, bus, p_link);
            mock_add_ref(r, ch, bus, p_cb);
            mock_add_ref(r, ch, bus, p_tog);
            mock_add_ref(r, ch, bus, p_tb);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "Main Frame", 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_UINT32, NULL, 23u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
            int sa = mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, sa, DRACUA_DBUS_TYPE_UINT32, NULL, (1u << 8) | (1u << 24), 0, 0u);
            mock_msg_add_node(r, sa, DRACUA_DBUS_TYPE_UINT32, NULL, 0u, 0, 0u);

            mock_add_cache_item_s(r, arr, 0, bus, p_entry, p_f1, NULL, NULL, 0u, "B1Entry", 79u,
                                  "", (1u << 8) | (1u << 12) | (1u << 24), 0u);
            mock_add_cache_item_s(r, arr, 0, bus, p_text, p_f1, NULL, NULL, 0u, "B1Text", 61u,
                                  "", (1u << 8) | (1u << 23), 0u);
            mock_add_cache_item_s(r, arr, 0, bus, p_link, p_f1, NULL, NULL, 0u, "B1Link", 88u,
                                  "", (1u << 8) | (1u << 10), 0u);
            mock_add_cache_item_s(r, arr, 0, bus, p_cb, p_f1, NULL, NULL, 0u, "B1Indet", 7u,
                                  "", (1u << 8), (1u << 0));
            mock_add_cache_item_s(r, arr, 0, bus, p_tog, p_f1, NULL, NULL, 0u, "B1Toggle", 62u,
                                  "", (1u << 8), 0u);
            /* TOOL_BAR (63) with EDITABLE (1<<7) and SELECTABLE (1<<22) ONLY:
               must NOT emit enabled:true, selected:true, or checked:unchecked. */
            mock_add_cache_item_s(r, arr, 0, bus, p_tb, p_f1, NULL, NULL, 0u, "B1ToolBar", 63u,
                                  "", (1u << 7) | (1u << 22), 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Component") == 0 &&
            strcmp(msg->method, "GetExtents") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int st = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 400, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 300, 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Action") == 0 &&
            strcmp(msg->method, "GetActions") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            return r;
        }
        return NULL;
    }

    /* Scenario 2: B2 multi-window X11 targeting & Wayland unknown window_id fail-closed. */
    if (g_mock.atspi_scenario == 2) {
        const char *p_fa = "/org/b2/frame_a";
        const char *p_fb = "/org/b2/frame_b";
        const char *p_ca = "/org/b2/child_a";
        const char *p_cb = "/org/b2/child_b";
        if (strcmp(msg->iface, "org.a11y.atspi.Cache") == 0 && strcmp(msg->method, "GetItems") == 0) {
            if (err != NULL) {
                err->name = "org.freedesktop.DBus.Error.UnknownMethod";
                err->message = "use BFS";
            }
            return NULL;
        }
        if (strcmp(msg->iface, "org.freedesktop.DBus.Properties") == 0 &&
            strcmp(msg->method, "Get") == 0 &&
            strcmp(msg->arg0, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->arg1, "Name") == 0) {
                const char *nm = "Node";
                if (strcmp(msg->path, p_root) == 0) nm = "org.example.Mail";
                else if (strcmp(msg->path, p_fa) == 0)
                    nm = (g_mock.atspi_b2_subcase == 1) ? "Shared" : "Inbox";
                else if (strcmp(msg->path, p_fb) == 0)
                    nm = (g_mock.atspi_b2_subcase == 1) ? "Shared" : "Compose";
                else if (strcmp(msg->path, p_ca) == 0) nm = "Inbox Item";
                else if (strcmp(msg->path, p_cb) == 0) nm = "Send Draft";
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, nm, 0u, 0, 0u);
                return r;
            }
            if (strcmp(msg->arg1, "Description") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->method, "GetChildren") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                if (strcmp(msg->destination, "org.a11y.atspi.Registry") == 0) {
                    mock_add_ref(r, arr, bus, p_root);
                } else if (strcmp(msg->path, p_root) == 0) {
                    mock_add_ref(r, arr, bus, p_fa);
                    if (g_mock.atspi_b2_subcase != 2) {
                        mock_add_ref(r, arr, bus, p_fb);
                    }
                } else if (strcmp(msg->path, p_fa) == 0) {
                    mock_add_ref(r, arr, bus, p_ca);
                } else if (strcmp(msg->path, p_fb) == 0) {
                    mock_add_ref(r, arr, bus, p_cb);
                }
                return r;
            }
            if (strcmp(msg->method, "GetRole") == 0) {
                uint32_t role = (strcmp(msg->path, p_fa) == 0 || strcmp(msg->path, p_fb) == 0)
                                    ? 23u
                                    : 43u;
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_UINT32, NULL, role, 0, 0u);
                return r;
            }
            if (strcmp(msg->method, "GetState") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, (1u << 8), 0, 0u);
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, 0u, 0, 0u);
                return r;
            }
            if (strcmp(msg->method, "GetInterfaces") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRING, "org.a11y.atspi.Component", 0u,
                                  0, 0u);
                return r;
            }
            if (strcmp(msg->method, "GetAttributes") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Component") == 0 &&
            strcmp(msg->method, "GetExtents") == 0) {
            int32_t x = 10, y = 20, w = 400, h = 300;
            if (strcmp(msg->path, p_fb) == 0 && g_mock.atspi_b2_subcase != 1) {
                x = 500;
                y = 40;
                w = 350;
                h = 250;
            }
            DBusMessage *r = mock_new_tree_reply();
            int st = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, x, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, y, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, w, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, h, 0u);
            return r;
        }
        return NULL;
    }

    /* Scenario 3: B3 bulk > 4,096 LRU ID interning and retirement across batches. */
    if (g_mock.atspi_scenario == 3) {
        char p_frame[64];
        snprintf(p_frame, sizeof(p_frame), "/org/b3/batch%d/frame", g_mock.atspi_b3_batch);
        if (strcmp(msg->iface, "org.a11y.atspi.Cache") == 0 && strcmp(msg->method, "GetItems") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            int nkids = g_mock.atspi_b3_count;
            int st = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_add_ref(r, st, bus, p_frame);
            mock_add_ref(r, st, bus, p_root);
            mock_add_ref(r, st, bus, p_root);
            int ch = mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            for (int i = 0; i < nkids; i++) {
                char cp[64];
                snprintf(cp, sizeof(cp), "/org/b3/batch%d/n%d", g_mock.atspi_b3_batch, i);
                mock_add_ref(r, ch, bus, cp);
            }
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "B3 Frame", 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_UINT32, NULL, 23u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
            int sa = mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, sa, DRACUA_DBUS_TYPE_UINT32, NULL, (1u << 8), 0, 0u);
            for (int i = 0; i < nkids; i++) {
                char cp[64];
                snprintf(cp, sizeof(cp), "/org/b3/batch%d/n%d", g_mock.atspi_b3_batch, i);
                mock_add_cache_item_s(r, arr, 0, bus, cp, p_frame, NULL, ACT_IFACES, 1u, "Btn",
                                      43u, "", (1u << 8), 0u);
            }
            return r;
        }
        if (strcmp(msg->iface, "org.freedesktop.DBus.Properties") == 0 &&
            strcmp(msg->method, "Get") == 0 &&
            strcmp(msg->arg0, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->arg1, "Name") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, "B3 Frame", 0u, 0, 0u);
                return r;
            }
            if (strcmp(msg->arg1, "Parent") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_add_ref(r, v, bus, p_frame);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->method, "GetChildren") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                if (strcmp(msg->destination, "org.a11y.atspi.Registry") == 0) {
                    mock_add_ref(r, arr, bus, p_root);
                } else if (strcmp(msg->path, p_root) == 0) {
                    mock_add_ref(r, arr, bus, p_frame);
                }
                return r;
            }
            if (strcmp(msg->method, "GetRole") == 0) {
                uint32_t role = (strstr(msg->path, "/frame") != NULL) ? 23u : 43u;
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_UINT32, NULL, role, 0, 0u);
                return r;
            }
            if (strcmp(msg->method, "GetAttributes") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Component") == 0 &&
            strcmp(msg->method, "GetExtents") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int st = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 10, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 20, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 320, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 240, 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Action") == 0) {
            if (strcmp(msg->method, "GetActions") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                if (strstr(msg->path, "/n") != NULL) {
                    int st = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
                    mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "click", 0u, 0, 0u);
                    mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "Click", 0u, 0, 0u);
                    mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
                }
                return r;
            }
            if (strcmp(msg->method, "DoAction") == 0) {
                g_mock.atspi_do_action_calls++;
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_BOOLEAN, NULL, 0u, 0, 1u);
                return r;
            }
        }
        return NULL;
    }

    /* Scenario 4: B4 fail-closed redaction on GetRole / GetAttributes D-Bus error. */
    if (g_mock.atspi_scenario == 4) {
        const char *p_frame = "/org/b4/frame";
        const char *p_target = "/org/b4/target";
        if (strcmp(msg->iface, "org.a11y.atspi.Cache") == 0 && strcmp(msg->method, "GetItems") == 0) {
            if (err != NULL) {
                err->name = "org.freedesktop.DBus.Error.UnknownMethod";
                err->message = "use BFS";
            }
            return NULL;
        }
        if (strcmp(msg->iface, "org.freedesktop.DBus.Properties") == 0 &&
            strcmp(msg->method, "Get") == 0 &&
            strcmp(msg->arg0, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->arg1, "Name") == 0) {
                const char *nm = (strcmp(msg->path, p_frame) == 0) ? "Demo Window" : "Field";
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, nm, 0u, 0, 0u);
                return r;
            }
            if (strcmp(msg->arg1, "Description") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->method, "GetChildren") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                if (strcmp(msg->destination, "org.a11y.atspi.Registry") == 0) {
                    mock_add_ref(r, arr, bus, p_root);
                } else if (strcmp(msg->path, p_root) == 0) {
                    mock_add_ref(r, arr, bus, p_frame);
                } else if (strcmp(msg->path, p_frame) == 0) {
                    mock_add_ref(r, arr, bus, p_target);
                }
                return r;
            }
            if (strcmp(msg->method, "GetRole") == 0) {
                if (g_mock.atspi_b4_fail_role && strcmp(msg->path, p_target) == 0) {
                    if (err != NULL) {
                        err->name = "org.freedesktop.DBus.Error.NoReply";
                        err->message = "simulated GetRole failure";
                    }
                    return NULL;
                }
                uint32_t role = (strcmp(msg->path, p_frame) == 0) ? 23u : 79u;
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_UINT32, NULL, role, 0, 0u);
                return r;
            }
            if (strcmp(msg->method, "GetState") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, (1u << 8), 0, 0u);
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, 0u, 0, 0u);
                return r;
            }
            if (strcmp(msg->method, "GetInterfaces") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                for (size_t i = 0u; i < 4u; i++) {
                    mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRING, ALL_IFACES[i], 0u, 0, 0u);
                }
                return r;
            }
            if (strcmp(msg->method, "GetAttributes") == 0) {
                if (g_mock.atspi_b4_fail_attrs && strcmp(msg->path, p_target) == 0) {
                    if (err != NULL) {
                        err->name = "org.freedesktop.DBus.Error.NoReply";
                        err->message = "simulated GetAttributes failure";
                    }
                    return NULL;
                }
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Component") == 0 &&
            strcmp(msg->method, "GetExtents") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int st = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 10, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 20, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 320, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 240, 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Action") == 0 &&
            strcmp(msg->method, "GetActions") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Text") == 0 && strcmp(msg->method, "GetText") == 0) {
            if (strcmp(msg->path, p_target) == 0) {
                g_mock.atspi_b4_text_calls++;
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRING, "secret-pw-123", 0u, 0, 0u);
                return r;
            }
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
            return r;
        }
        return NULL;
    }

    /* Scenario 5: B5 honest truncation & pending counts. */
    if (g_mock.atspi_scenario == 5) {
        const char *p_frame = "/org/b5/frame";
        int sc = g_mock.atspi_b5_subcase;
        if (strcmp(msg->iface, "org.a11y.atspi.Cache") == 0 && strcmp(msg->method, "GetItems") == 0) {
            if (sc == 1 || sc == 2 || sc == 6) {
                if (err != NULL) {
                    err->name = "org.freedesktop.DBus.Error.UnknownMethod";
                    err->message = "use BFS";
                }
                return NULL;
            }
            DBusMessage *r = mock_new_tree_reply();
            int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            if (sc == 3) {
                /* a(so) cache with 270 children (> 256 cap). */
                int st = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
                mock_add_ref(r, st, bus, p_frame);
                mock_add_ref(r, st, bus, p_root);
                mock_add_ref(r, st, bus, p_root);
                int ch = mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                for (int i = 0; i < 270; i++) {
                    char cp[48];
                    snprintf(cp, sizeof(cp), "/org/b5/c%d", i);
                    mock_add_ref(r, ch, bus, cp);
                }
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "Demo Window", 0u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_UINT32, NULL, 23u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
                int sa = mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, sa, DRACUA_DBUS_TYPE_UINT32, NULL, (1u << 8), 0, 0u);
                for (int i = 0; i < 270; i++) {
                    char cp[48];
                    snprintf(cp, sizeof(cp), "/org/b5/c%d", i);
                    mock_add_cache_item_s(r, arr, 0, bus, cp, p_frame, NULL, TEXT_IFACES, 0u, "C",
                                          29u, "", (1u << 8), 0u);
                }
            } else if (sc == 4) {
                /* ii cache layout where frame reports expected_child_count=10 but only 3 exist. */
                int st = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
                mock_add_ref(r, st, bus, p_frame);
                mock_add_ref(r, st, bus, p_root);
                mock_add_ref(r, st, bus, p_root);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 10, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "Demo Window", 0u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_UINT32, NULL, 23u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
                int sa = mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, sa, DRACUA_DBUS_TYPE_UINT32, NULL, (1u << 8), 0, 0u);
                for (int i = 0; i < 3; i++) {
                    char cp[48];
                    snprintf(cp, sizeof(cp), "/org/b5/c%d", i);
                    mock_add_cache_item_s(r, arr, 1, bus, cp, p_frame, NULL, NULL, 0u, "C", 29u,
                                          "", (1u << 8), 0u);
                }
            } else if (sc == 5) {
                /* Cache returns 4,105 items (> 4,096 DRACUA_ATSPI_CACHE_CAP). */
                mock_add_cache_item_s(r, arr, 0, bus, p_frame, p_root, "/org/b5/k0", NULL, 0u,
                                      "Demo Window", 23u, "", (1u << 8), 0u);
                for (int i = 0; i < 4104; i++) {
                    char cp[48];
                    snprintf(cp, sizeof(cp), "/org/b5/k%d", i);
                    mock_add_cache_item_s(r, arr, 0, bus, cp, p_frame, NULL, NULL, 0u, "K", 29u,
                                          "", (1u << 8), 0u);
                }
            }
            return r;
        }
        if (strcmp(msg->iface, "org.freedesktop.DBus.Properties") == 0 &&
            strcmp(msg->method, "Get") == 0 &&
            strcmp(msg->arg0, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->arg1, "Name") == 0) {
                const char *nm = (strcmp(msg->path, p_frame) == 0) ? "Demo Window" : "Item";
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, nm, 0u, 0, 0u);
                return r;
            }
            if (strcmp(msg->arg1, "Description") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->method, "GetChildren") == 0) {
                if (sc == 1 && strcmp(msg->path, p_frame) == 0) {
                    if (err != NULL) {
                        err->name = "org.freedesktop.DBus.Error.NoReply";
                        err->message = "simulated GetChildren failure";
                    }
                    return NULL;
                }
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                if (strcmp(msg->destination, "org.a11y.atspi.Registry") == 0) {
                    mock_add_ref(r, arr, bus, p_root);
                } else if (strcmp(msg->path, p_root) == 0) {
                    mock_add_ref(r, arr, bus, p_frame);
                } else if (sc == 2 && strcmp(msg->path, p_frame) == 0) {
                    for (int i = 0; i < 270; i++) {
                        char cp[48];
                        snprintf(cp, sizeof(cp), "/org/b5/c%d", i);
                        mock_add_ref(r, arr, bus, cp);
                    }
                } else if (sc == 6 && strcmp(msg->path, p_frame) == 0) {
                    /* 18 folders -> 240 leaves each = 4,339 nodes (overflows qcap=4096 while budget=5000). */
                    for (int f = 0; f < 18; f++) {
                        char fp[48];
                        snprintf(fp, sizeof(fp), "/org/b5/f%d", f);
                        mock_add_ref(r, arr, bus, fp);
                    }
                } else if (sc == 6 && strncmp(msg->path, "/org/b5/f", 9u) == 0) {
                    int f = atoi(msg->path + 9);
                    for (int k = 0; k < 240; k++) {
                        char lp[48];
                        snprintf(lp, sizeof(lp), "/org/b5/l_%d_%d", f, k);
                        mock_add_ref(r, arr, bus, lp);
                    }
                }
                return r;
            }
            if (strcmp(msg->method, "GetRole") == 0) {
                uint32_t role = (strcmp(msg->path, p_frame) == 0) ? 23u : 29u;
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_UINT32, NULL, role, 0, 0u);
                return r;
            }
            if (strcmp(msg->method, "GetState") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, (1u << 8), 0, 0u);
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, 0u, 0, 0u);
                return r;
            }
            if (strcmp(msg->method, "GetInterfaces") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRING, "org.a11y.atspi.Value", 0u, 0,
                                  0u);
                return r;
            }
            if (strcmp(msg->method, "GetAttributes") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Component") == 0 &&
            strcmp(msg->method, "GetExtents") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int st = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 10, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 20, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 320, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 240, 0u);
            return r;
        }
        return NULL;
    }

    /* Scenario 6: R2 re-plan for GTK/ATK ii cache child_count < 0 live fallback. */
    if (g_mock.atspi_scenario == 6) {
        const char *p_frame = "/org/r2/frame";
        const char *p_node = "/org/r2/tree";
        int sc = g_mock.atspi_r2_subcase;
        if (strcmp(msg->iface, "org.a11y.atspi.Cache") == 0 && strcmp(msg->method, "GetItems") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            /* Cached frame (ii layout, child_count = 1). */
            int sf = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_add_ref(r, sf, bus, p_frame);
            mock_add_ref(r, sf, bus, p_root);
            mock_add_ref(r, sf, bus, p_root);
            mock_msg_add_node(r, sf, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, sf, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 1, 0u);
            int ifa = mock_msg_add_node(r, sf, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, ifa, DRACUA_DBUS_TYPE_STRING, "org.a11y.atspi.Value", 0u, 0, 0u);
            mock_msg_add_node(r, sf, DRACUA_DBUS_TYPE_STRING, "Demo Window", 0u, 0, 0u);
            mock_msg_add_node(r, sf, DRACUA_DBUS_TYPE_UINT32, NULL, 23u, 0, 0u);
            mock_msg_add_node(r, sf, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
            int sfa = mock_msg_add_node(r, sf, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, sfa, DRACUA_DBUS_TYPE_UINT32, NULL, (1u << 8), 0, 0u);

            /* Cached tree_table child (ii layout, child_count = -1 / 0 / 5). */
            int32_t node_cc = -1;
            if (sc == 5) {
                node_cc = 0;
            } else if (sc == 6) {
                node_cc = 5;
            }
            int sn = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_add_ref(r, sn, bus, p_node);
            mock_add_ref(r, sn, bus, p_root);
            mock_add_ref(r, sn, bus, p_frame);
            mock_msg_add_node(r, sn, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, sn, DRACUA_DBUS_TYPE_INT32, NULL, 0u, node_cc, 0u);
            int ina = mock_msg_add_node(r, sn, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, ina, DRACUA_DBUS_TYPE_STRING, "org.a11y.atspi.Value", 0u, 0, 0u);
            mock_msg_add_node(r, sn, DRACUA_DBUS_TYPE_STRING, "Files", 0u, 0, 0u);
            mock_msg_add_node(r, sn, DRACUA_DBUS_TYPE_UINT32, NULL, 66u, 0, 0u);
            mock_msg_add_node(r, sn, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
            int sna = mock_msg_add_node(r, sn, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, sna, DRACUA_DBUS_TYPE_UINT32, NULL, (1u << 8), 0, 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.freedesktop.DBus.Properties") == 0 &&
            strcmp(msg->method, "Get") == 0 &&
            strcmp(msg->arg0, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->arg1, "Name") == 0) {
                const char *nm = "Row";
                if (strcmp(msg->path, p_frame) == 0) {
                    nm = "Demo Window";
                } else if (strcmp(msg->path, p_node) == 0) {
                    nm = "Files";
                }
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, nm, 0u, 0, 0u);
                return r;
            }
            if (strcmp(msg->arg1, "Description") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->method, "GetChildren") == 0) {
                if (strcmp(msg->path, p_node) == 0) {
                    g_mock.atspi_r2_target_get_children_calls++;
                    if (sc == 2) {
                        if (err != NULL) {
                            err->name = "org.freedesktop.DBus.Error.NoReply";
                            err->message = "simulated GetChildren timeout";
                        }
                        return NULL;
                    }
                    DBusMessage *r = mock_new_tree_reply();
                    int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                    int n = (sc == 1) ? 5 : ((sc == 3) ? 260 : 0);
                    for (int i = 0; i < n; i++) {
                        char rp[48];
                        snprintf(rp, sizeof(rp), "/org/r2/row%d", i);
                        mock_add_ref(r, arr, bus, rp);
                    }
                    return r;
                }
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                if (strcmp(msg->destination, "org.a11y.atspi.Registry") == 0) {
                    mock_add_ref(r, arr, bus, p_root);
                } else if (strcmp(msg->path, p_root) == 0) {
                    mock_add_ref(r, arr, bus, p_frame);
                }
                return r;
            }
            if (strcmp(msg->method, "GetRole") == 0) {
                uint32_t role = 91u; /* ATSPI_ROLE_TREE_ITEM */
                if (strcmp(msg->path, p_frame) == 0) {
                    role = 23u;
                } else if (strcmp(msg->path, p_node) == 0) {
                    role = 66u;
                }
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_UINT32, NULL, role, 0, 0u);
                return r;
            }
            if (strcmp(msg->method, "GetState") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, (1u << 8), 0, 0u);
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, 0u, 0, 0u);
                return r;
            }
            if (strcmp(msg->method, "GetInterfaces") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRING, "org.a11y.atspi.Value", 0u, 0,
                                  0u);
                return r;
            }
            if (strcmp(msg->method, "GetAttributes") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Component") == 0 &&
            strcmp(msg->method, "GetExtents") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int st = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 10, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 20, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 320, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 240, 0u);
            return r;
        }
        return NULL;
    }

    /* Scenario 7: #310, #311, and #312 polish tests. */
    if (g_mock.atspi_scenario == 7) {
        const char *p_f = "/org/s7/frame", *p_t = "/org/s7/toggle", *p_b = "/org/s7/btn";
        int sc = g_mock.atspi_s7_subcase;
        if (strcmp(msg->iface, "org.a11y.atspi.Cache") == 0 && strcmp(msg->method, "GetItems") == 0) {
            if (sc != 3) return NULL;
            DBusMessage *r = mock_new_tree_reply();
            int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            int s0 = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_add_ref(r, s0, bus, p_f); mock_add_ref(r, s0, bus, p_root); mock_add_ref(r, s0, bus, p_root);
            mock_msg_add_node(r, s0, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, s0, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 2, 0u);
            mock_msg_add_node(r, s0, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, s0, DRACUA_DBUS_TYPE_STRING, "S7 Window", 0u, 0, 0u);
            mock_msg_add_node(r, s0, DRACUA_DBUS_TYPE_UINT32, NULL, 23u, 0, 0u);
            mock_msg_add_node(r, s0, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
            int sa0 = mock_msg_add_node(r, s0, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, sa0, DRACUA_DBUS_TYPE_UINT32, NULL, (1u << 8), 0, 0u);
            int sm = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_add_ref(r, sm, bus, "/org/s7/bad_ii"); mock_add_ref(r, sm, bus, p_root); mock_add_ref(r, sm, bus, p_f);
            mock_msg_add_node(r, sm, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, sm, DRACUA_DBUS_TYPE_STRING, "not-int32", 0u, 0, 0u);
            mock_add_cache_item_s(r, arr, 1, bus, p_b, p_f, NULL, NULL, 0u, "GoodBtn", 43u, "", (1u << 8), 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Accessible") == 0 && strcmp(msg->method, "GetChildren") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            if (strcmp(msg->destination, "org.a11y.atspi.Registry") == 0) {
                mock_add_ref(r, arr, bus, p_root);
            } else if (strcmp(msg->path, p_root) == 0) {
                if (sc == 5 && g_mock.atspi_b2_subcase == 1) {
                    for (int i = 0; i < 65; i++) {
                        char fp[48];
                        snprintf(fp, sizeof(fp), "/org/s7/win%d", i);
                        mock_add_ref(r, arr, bus, fp);
                    }
                } else {
                    mock_add_ref(r, arr, bus, p_f);
                }
            } else if (strcmp(msg->path, p_f) == 0) {
                if (sc == 1) {
                    mock_add_ref(r, arr, "bad bus!", "/org/s7/x1");
                    mock_add_ref(r, arr, bus, "relative/path");
                    mock_add_ref(r, arr, bus, p_b);
                } else if (sc == 2) {
                    mock_add_ref(r, arr, bus, "");
                    mock_add_ref(r, arr, bus, p_b);
                } else if (sc == 4) {
                    mock_add_ref(r, arr, bus, p_t);
                    mock_add_ref(r, arr, bus, p_b);
                }
            }
            return r;
        }
        if (strcmp(msg->iface, "org.freedesktop.DBus.Properties") == 0 && strcmp(msg->method, "Get") == 0 &&
            strcmp(msg->arg0, "org.a11y.atspi.Application") == 0) {
            if (strcmp(msg->arg1, "ToolkitName") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING,
                                  g_mock.atspi_toolkit ? g_mock.atspi_toolkit : "gtk", 0u, 0, 0u);
                return r;
            }
            if (strcmp(msg->arg1, "Version") == 0 && g_mock.atspi_toolkit_version != NULL) {
                DBusMessage *r = mock_new_tree_reply();
                int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, g_mock.atspi_toolkit_version,
                                  0u, 0, 0u);
                return r;
            }
        }
        if (strcmp(msg->iface, "org.freedesktop.DBus.Properties") == 0 && strcmp(msg->method, "Get") == 0 &&
            strcmp(msg->arg0, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(msg->arg1, "Parent") == 0 && g_mock.atspi_fail_parent_prop != 0) {
                if (err != NULL) {
                    err->name = "org.freedesktop.DBus.Error.NoReply";
                    err->message = "Parent property unavailable";
                }
                return NULL;
            }
            DBusMessage *r = mock_new_tree_reply();
            int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
            if (strcmp(msg->arg1, "Name") == 0) {
                const char *nm = (strcmp(msg->path, p_t) == 0) ? "ToggleBtn"
                    : (strcmp(msg->path, p_b) == 0 ? "PushBtn"
                    : ((strcmp(msg->path, p_f) == 0 || strcmp(msg->path, "/org/s7/win0") == 0)
                           ? "S7 Window" : "Other Window"));
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, nm, 0u, 0, 0u);
            } else if (strcmp(msg->arg1, "Parent") == 0) {
                const char *par = (strcmp(msg->path, p_f) == 0) ? p_root : p_f;
                if (g_mock.atspi_live_parent_override != NULL) {
                    par = g_mock.atspi_live_parent_override;
                }
                mock_add_ref(r, v, bus, par);
            } else {
                mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
            }
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Accessible") == 0 && strcmp(msg->method, "GetRole") == 0) {
            if (sc == 2 && strcmp(msg->path, p_f) == 0) {
                struct timespec ts = {0, 35 * 1000000L};
                nanosleep(&ts, NULL);
            }
            uint32_t role = (strcmp(msg->path, p_t) == 0) ? 62u : (strcmp(msg->path, p_b) == 0 ? 43u : 23u);
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_UINT32, NULL, role, 0, 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Accessible") == 0 && strcmp(msg->method, "GetState") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            uint32_t s0 = (1u << 8) | ((sc == 4 && (strcmp(msg->path, p_t) == 0 || strcmp(msg->path, p_b) == 0)) ? (1u << 20) : 0u);
            mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, s0, 0, 0u);
            mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, 0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Accessible") == 0 &&
            (strcmp(msg->method, "GetInterfaces") == 0 || strcmp(msg->method, "GetAttributes") == 0)) {
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Component") == 0 && strcmp(msg->method, "GetExtents") == 0) {
            int bad = (sc == 5 && g_mock.atspi_b2_subcase == 0);
            int32_t ex = g_mock.atspi_custom_extents ? g_mock.atspi_ext_x : (bad ? 500 : 10);
            int32_t ey = g_mock.atspi_custom_extents ? g_mock.atspi_ext_y : (bad ? 500 : 20);
            int32_t ew = g_mock.atspi_custom_extents ? g_mock.atspi_ext_w : (bad ? 600 : 320);
            int32_t eh = g_mock.atspi_custom_extents ? g_mock.atspi_ext_h : (bad ? 400 : 240);
            DBusMessage *r = mock_new_tree_reply();
            int st = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, ex, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, ey, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, ew, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, eh, 0u);
            return r;
        }
        if (strcmp(msg->iface, "org.a11y.atspi.Action") == 0) {
            if (strcmp(msg->method, "GetActions") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
                int st = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "click", 0u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
                return r;
            }
            if (strcmp(msg->method, "DoAction") == 0) {
                DBusMessage *r = mock_new_tree_reply();
                g_mock.atspi_do_action_calls++;
                mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_BOOLEAN, NULL, 0u, 0, 1u);
                return r;
            }
        }
        return NULL;
    }

    return NULL;
}

static DBusMessage *mock_handle_atspi_call(DBusMessage *msg, DBusError *err) {
    if (g_mock.atspi_scenario != 0) {
        return mock_handle_atspi_r1_scenarios(msg, err);
    }
    static const char *const ALL_IFACES[4] = {
        "org.a11y.atspi.Action", "org.a11y.atspi.Component",
        "org.a11y.atspi.Text", "org.a11y.atspi.EditableText"
    };
    const char *bus = ":1.42";
    const char *p_root = "/org/a11y/atspi/accessible/root";
    const char *p_frame = "/org/a11y/atspi/accessible/frame1";
    const char *p_btn = "/org/a11y/atspi/accessible/btn1";
    const char *p_pw = "/org/a11y/atspi/accessible/pw1";
    const char *p_pw_child = "/org/a11y/atspi/accessible/pw1_child";
    const char *p_entry = "/org/a11y/atspi/accessible/entry1";

    if (strcmp(msg->iface, "org.a11y.Bus") == 0 && strcmp(msg->method, "GetAddress") == 0) {
        DBusMessage *r = mock_new_tree_reply();
        mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRING, "unix:path=/tmp/mock-a11y", 0u, 0, 0u);
        return r;
    }
    if (strcmp(msg->iface, "org.freedesktop.DBus") == 0 &&
        strcmp(msg->method, "GetConnectionUnixProcessID") == 0) {
        DBusMessage *r = mock_new_tree_reply();
        mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_UINT32, NULL, 4242u, 0, 0u);
        return r;
    }
    if (strcmp(msg->iface, "org.freedesktop.DBus.Properties") == 0 &&
        strcmp(msg->method, "Get") == 0) {
        if (strcmp(msg->arg0, "org.a11y.atspi.Application") == 0 &&
            strcmp(msg->arg1, "ToolkitName") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING,
                              g_mock.atspi_toolkit ? g_mock.atspi_toolkit : "gtk4", 0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->arg0, "org.a11y.atspi.Application") == 0 &&
            strcmp(msg->arg1, "Version") == 0 && g_mock.atspi_toolkit_version != NULL) {
            DBusMessage *r = mock_new_tree_reply();
            int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, g_mock.atspi_toolkit_version,
                              0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->arg0, "org.a11y.atspi.Accessible") == 0 &&
            strcmp(msg->arg1, "Name") == 0) {
            const char *nm = "Node";
            if (strcmp(msg->path, p_root) == 0) nm = "org.example.App";
            else if (strcmp(msg->path, p_frame) == 0) nm = "Demo Window";
            else if (strcmp(msg->path, p_btn) == 0) nm = "Save";
            else if (strcmp(msg->path, p_pw) == 0) nm = "User Input";
            else if (strcmp(msg->path, p_pw_child) == 0) nm = "Inner";
            else if (strcmp(msg->path, p_entry) == 0) nm = "Notes";
            DBusMessage *r = mock_new_tree_reply();
            int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, nm, 0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->arg0, "org.a11y.atspi.Accessible") == 0 &&
            strcmp(msg->arg1, "Description") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, v, DRACUA_DBUS_TYPE_STRING, "desc", 0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->arg0, "org.a11y.atspi.Accessible") == 0 &&
            strcmp(msg->arg1, "Parent") == 0) {
            if (g_mock.atspi_fail_parent_prop != 0) {
                if (err != NULL) {
                    err->name = "org.freedesktop.DBus.Error.NoReply";
                    err->message = "Parent property unavailable";
                }
                return NULL;
            }
            const char *par = p_frame;
            if (g_mock.atspi_live_parent_override != NULL) {
                par = g_mock.atspi_live_parent_override;
            } else if (strcmp(msg->path, p_frame) == 0) {
                par = p_root;
            } else if (strcmp(msg->path, p_pw_child) == 0) {
                par = p_pw;
            }
            DBusMessage *r = mock_new_tree_reply();
            int v = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
            mock_add_ref(r, v, bus, par);
            return r;
        }
    }
    if (strcmp(msg->iface, "org.a11y.atspi.Cache") == 0 && strcmp(msg->method, "GetItems") == 0) {
        g_mock.atspi_cache_calls++;
        if (g_mock.atspi_mode == 2) {
            if (err != NULL) {
                err->name = "org.freedesktop.DBus.Error.UnknownMethod";
                err->message = "cache disabled for BFS test";
            }
            return NULL;
        }
        int use_ii = (g_mock.atspi_mode == 3) ? 1 : 0;
        DBusMessage *r = mock_new_tree_reply();
        int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
        uint32_t enabled_and_sensitive = (1u << 8) | (1u << 24) | (1u << 25);
        /* Frame with btn, pw, and entry children (for ii layout children are matched by parent). */
        int st = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
        mock_add_ref(r, st, bus, p_frame);
        mock_add_ref(r, st, bus, p_root);
        mock_add_ref(r, st, bus, p_root);
        if (use_ii) {
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 3, 0u);
        } else {
            int ch = mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_add_ref(r, ch, bus, p_btn);
            mock_add_ref(r, ch, bus, p_pw);
            mock_add_ref(r, ch, bus, p_entry);
        }
        int ia = mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
        mock_msg_add_node(r, ia, DRACUA_DBUS_TYPE_STRING, "org.a11y.atspi.Component", 0u, 0, 0u);
        mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "Demo Window", 0u, 0, 0u);
        mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_UINT32, NULL, 23u, 0, 0u);
        mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
        int sa = mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
        mock_msg_add_node(r, sa, DRACUA_DBUS_TYPE_UINT32, NULL, enabled_and_sensitive, 0, 0u);

        mock_add_cache_item(r, arr, use_ii, bus, p_btn, p_frame, NULL, ALL_IFACES, 2u, "Save", 43u,
                            "Save doc", enabled_and_sensitive);
        mock_add_cache_item(r, arr, use_ii, bus, p_pw, p_frame, p_pw_child, ALL_IFACES, 4u,
                            "User Input", 40u, "secret-desc", enabled_and_sensitive);
        mock_add_cache_item(r, arr, use_ii, bus, p_pw_child, p_pw, NULL, ALL_IFACES, 3u, "Child",
                            61u, "child-desc", enabled_and_sensitive);
        mock_add_cache_item(r, arr, use_ii, bus, p_entry, p_frame, NULL, ALL_IFACES, 4u, "Notes",
                            79u, "normal-desc", enabled_and_sensitive);
        return r;
    }
    if (strcmp(msg->iface, "org.a11y.atspi.Accessible") == 0) {
        if (strcmp(msg->method, "GetChildren") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            if (strcmp(msg->path, p_root) == 0 &&
                strcmp(msg->destination, "org.a11y.atspi.Registry") == 0) {
                mock_add_ref(r, arr, bus, p_root);
            } else if (strcmp(msg->path, p_root) == 0) {
                mock_add_ref(r, arr, bus, p_frame);
            } else if (strcmp(msg->path, p_frame) == 0) {
                mock_add_ref(r, arr, bus, p_btn);
                mock_add_ref(r, arr, bus, p_pw);
                mock_add_ref(r, arr, bus, p_entry);
            } else if (strcmp(msg->path, p_pw) == 0) {
                mock_add_ref(r, arr, bus, p_pw_child);
            }
            return r;
        }
        if (strcmp(msg->method, "GetRole") == 0) {
            uint32_t role = 61u;
            if (g_mock.atspi_live_role_override != 0u) {
                role = g_mock.atspi_live_role_override;
            } else if (strcmp(msg->path, p_frame) == 0) role = 23u;
            else if (strcmp(msg->path, p_btn) == 0) role = 43u;
            else if (strcmp(msg->path, p_pw) == 0) role = 40u;
            else if (strcmp(msg->path, p_pw_child) == 0) role = 61u;
            else if (strcmp(msg->path, p_entry) == 0) role = 79u;
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_UINT32, NULL, role, 0, 0u);
            return r;
        }
        if (strcmp(msg->method, "GetState") == 0) {
            uint32_t s0 = (1u << 8) | (1u << 24) | (1u << 25);
            DBusMessage *r = mock_new_tree_reply();
            int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, s0, 0, 0u);
            mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_UINT32, NULL, 0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->method, "GetInterfaces") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            for (size_t i = 0u; i < 4u; i++) {
                mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRING, ALL_IFACES[i], 0u, 0, 0u);
            }
            return r;
        }
        if (strcmp(msg->method, "GetAttributes") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            return r;
        }
    }
    if (strcmp(msg->iface, "org.a11y.atspi.Component") == 0 &&
        strcmp(msg->method, "GetExtents") == 0) {
        DBusMessage *r = mock_new_tree_reply();
        int st = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
        mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 10, 0u);
        mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 20, 0u);
        mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 320, 0u);
        mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_INT32, NULL, 0u, 240, 0u);
        return r;
    }
    if (strcmp(msg->iface, "org.a11y.atspi.Action") == 0) {
        if (strcmp(msg->method, "GetActions") == 0) {
            DBusMessage *r = mock_new_tree_reply();
            int arr = mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
            if (strcmp(msg->path, p_btn) == 0) {
                int st = mock_msg_add_node(r, arr, DRACUA_DBUS_TYPE_STRUCT, NULL, 0u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "click", 0u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "Click", 0u, 0, 0u);
                mock_msg_add_node(r, st, DRACUA_DBUS_TYPE_STRING, "", 0u, 0, 0u);
            }
            return r;
        }
        if (strcmp(msg->method, "DoAction") == 0) {
            g_mock.atspi_do_action_calls++;
            g_mock.atspi_last_do_action_idx = msg->iarg0;
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_BOOLEAN, NULL, 0u, 0, 1u);
            return r;
        }
    }
    if (strcmp(msg->iface, "org.a11y.atspi.Text") == 0 && strcmp(msg->method, "GetText") == 0) {
        if (strcmp(msg->path, p_pw) == 0 || strcmp(msg->path, p_pw_child) == 0) {
            g_mock.atspi_text_calls_on_secret++;
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRING, "TOP-SECRET-SENTINEL", 0u, 0, 0u);
            return r;
        }
        g_mock.atspi_text_calls_on_normal++;
        DBusMessage *r = mock_new_tree_reply();
        mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_STRING, "hello-notes", 0u, 0, 0u);
        return r;
    }
    if (strcmp(msg->iface, "org.a11y.atspi.EditableText") == 0 &&
        strcmp(msg->method, "SetTextContents") == 0) {
        g_mock.atspi_set_text_calls++;
        mock_copy_str(g_mock.atspi_last_text_value, sizeof(g_mock.atspi_last_text_value),
                      msg->arg0);
        DBusMessage *r = mock_new_tree_reply();
        mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_BOOLEAN, NULL, 0u, 0, 1u);
        return r;
    }
    return NULL;
}

static DBusMessage *mock_dbus_connection_send_with_reply_and_block(DBusConnection *conn,
                                                                   DBusMessage *msg, int timeout_ms,
                                                                   DBusError *err) {
    g_mock.dbus_send_calls++;
    if (msg != NULL && g_mock.atspi_scenario == 7 && g_mock.atspi_s7_subcase == 2 &&
        strcmp(msg->path, "/org/s7/frame") == 0) {
        if (strcmp(msg->method, "GetRole") == 0) {
            g_mock.atspi_s7_tmo_role = timeout_ms;
        } else if (strcmp(msg->method, "GetChildren") == 0) {
            g_mock.atspi_s7_tmo_children = timeout_ms;
        }
    }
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
        reply->msg_type = DRACUA_DBUS_MESSAGE_TYPE_METHOD_RETURN;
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
        reply->msg_type = DRACUA_DBUS_MESSAGE_TYPE_METHOD_RETURN;
        reply->u32_val = ver;
        g_mock.dbus_live_messages++;
        return reply;
    }

    if (g_mock.atspi_mode > 0) {
        DBusMessage *ar = mock_handle_atspi_call(msg, err);
        if (ar != NULL) {
            return ar;
        }
    }

    if (g_mock.portal_mode > 0 && strcmp(msg->destination, "org.freedesktop.portal.Desktop") == 0 &&
        strcmp(msg->path, "/org/freedesktop/portal/desktop") == 0) {
        if (strcmp(msg->method, "CreateSession") == 0) {
            g_mock.portal_create_calls++;
            if (g_mock.portal_match_subscribed) {
                g_mock.portal_match_before_create = 1;
            }
            if (msg->has_append_root && msg->append_root >= 0 &&
                msg->append_root < msg->node_count) {
                int arg0 = msg->nodes[msg->append_root].first_child;
                if (arg0 >= 0 && msg->nodes[arg0].type == DRACUA_DBUS_TYPE_ARRAY) {
                    for (int ent = msg->nodes[arg0].first_child; ent >= 0;
                         ent = msg->nodes[ent].next_sibling) {
                        if (msg->nodes[ent].type != DRACUA_DBUS_TYPE_DICT_ENTRY) continue;
                        int kn = msg->nodes[ent].first_child;
                        if (kn < 0 || msg->nodes[kn].type != DRACUA_DBUS_TYPE_STRING) continue;
                        int vn = msg->nodes[kn].next_sibling;
                        if (vn < 0 || msg->nodes[vn].type != DRACUA_DBUS_TYPE_VARIANT) continue;
                        int valn = msg->nodes[vn].first_child;
                        if (valn < 0 || msg->nodes[valn].type != DRACUA_DBUS_TYPE_STRING) continue;
                        if (strcmp(msg->nodes[kn].sval, "handle_token") == 0 &&
                            msg->nodes[valn].sval[0] != '\0') {
                            g_mock.portal_create_has_handle_token = 1;
                        }
                        if (strcmp(msg->nodes[kn].sval, "session_handle_token") == 0 &&
                            msg->nodes[valn].sval[0] != '\0') {
                            g_mock.portal_create_has_session_handle_token = 1;
                        }
                    }
                }
            }
            g_mock.portal_pop_step = 1;
            mock_copy_str(g_mock.portal_last_req_path, sizeof(g_mock.portal_last_req_path),
                          "/org/freedesktop/portal/desktop/request/1/create");
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_OBJECT_PATH,
                              g_mock.portal_last_req_path, 0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->method, "SelectDevices") == 0 || strcmp(msg->method, "SelectSources") == 0) {
            g_mock.portal_pop_step = 2;
            mock_copy_str(g_mock.portal_last_req_path, sizeof(g_mock.portal_last_req_path),
                          "/org/freedesktop/portal/desktop/request/1/select");
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_OBJECT_PATH,
                              g_mock.portal_last_req_path, 0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->method, "Start") == 0) {
            g_mock.portal_start_calls++;
            if (msg->has_append_root && msg->append_root >= 0 &&
                msg->append_root < msg->node_count) {
                int arg0 = msg->nodes[msg->append_root].first_child;
                int arg1 = (arg0 >= 0) ? msg->nodes[arg0].next_sibling : -1;
                int arg2 = (arg1 >= 0) ? msg->nodes[arg1].next_sibling : -1;
                if (arg0 >= 0 && msg->nodes[arg0].type == DRACUA_DBUS_TYPE_OBJECT_PATH &&
                    msg->nodes[arg0].sval[0] != '\0' &&
                    arg1 >= 0 && msg->nodes[arg1].type == DRACUA_DBUS_TYPE_STRING &&
                    strcmp(msg->nodes[arg1].sval, "") == 0 &&
                    arg2 >= 0 && msg->nodes[arg2].type == DRACUA_DBUS_TYPE_ARRAY) {
                    g_mock.portal_start_has_parent_window = 1;
                }
            }
            g_mock.portal_pop_step = 3;
            mock_copy_str(g_mock.portal_last_req_path, sizeof(g_mock.portal_last_req_path),
                          "/org/freedesktop/portal/desktop/request/1/start");
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_OBJECT_PATH,
                              g_mock.portal_last_req_path, 0u, 0, 0u);
            return r;
        }
        if (strcmp(msg->method, "ConnectToEIS") == 0) {
            if (msg->has_append_root && msg->append_root >= 0 &&
                msg->append_root < msg->node_count) {
                int arg0 = msg->nodes[msg->append_root].first_child;
                int arg1 = (arg0 >= 0) ? msg->nodes[arg0].next_sibling : -1;
                if (arg0 >= 0 && msg->nodes[arg0].type == DRACUA_DBUS_TYPE_OBJECT_PATH &&
                    msg->nodes[arg0].sval[0] != '\0' &&
                    arg1 >= 0 && msg->nodes[arg1].type == DRACUA_DBUS_TYPE_ARRAY) {
                    g_mock.portal_eis_has_session_and_opts = 1;
                }
            }
            int pfd[2];
            int fd = -1;
            if (pipe(pfd) == 0) {
                close(pfd[1]);
                fd = pfd[0];
            }
            DBusMessage *r = mock_new_tree_reply();
            mock_msg_add_node(r, -1, DRACUA_DBUS_TYPE_UNIX_FD, NULL, 0u, fd, 0u);
            return r;
        }
    }

    if (err != NULL) {
        err->name = "org.freedesktop.DBus.Error.UnknownMethod";
        err->message = "unexpected mock D-Bus method";
    }
    return NULL;
}

static void mock_dbus_message_unref(DBusMessage *msg) {
    if (msg != NULL) {
        free(msg->nodes);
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
    iter->dummy4 = 0; /* top-level argument / node index */
    if (msg->reply_kind == MOCK_DBUS_REPLY_TREE) {
        return (msg->node_count > 0) ? 1 : 0;
    }
    return (msg->reply_kind != MOCK_DBUS_REPLY_NONE) ? 1 : 0;
}

static int mock_dbus_message_iter_get_arg_type(DBusMessageIter *iter) {
    if (iter == NULL || iter->dummy1 == NULL) {
        return DRACUA_DBUS_TYPE_INVALID;
    }
    const DBusMessage *msg = (const DBusMessage *)iter->dummy1;
    if (msg->reply_kind == MOCK_DBUS_REPLY_TREE) {
        if (iter->dummy4 < 0 || iter->dummy4 >= msg->node_count) {
            return DRACUA_DBUS_TYPE_INVALID;
        }
        return msg->nodes[iter->dummy4].type;
    }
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
    if (msg->reply_kind == MOCK_DBUS_REPLY_TREE) {
        if (iter->dummy4 < 0 || iter->dummy4 >= msg->node_count) {
            return;
        }
        const mock_dbus_node_t *n = &msg->nodes[iter->dummy4];
        if (n->type == DRACUA_DBUS_TYPE_STRING || n->type == DRACUA_DBUS_TYPE_OBJECT_PATH) {
            *(const char **)value = n->sval;
        } else if (n->type == DRACUA_DBUS_TYPE_UINT32) {
            *(uint32_t *)value = n->uval;
        } else if (n->type == DRACUA_DBUS_TYPE_INT32 || n->type == DRACUA_DBUS_TYPE_UNIX_FD) {
            *(int32_t *)value = n->ival;
        } else if (n->type == DRACUA_DBUS_TYPE_BOOLEAN) {
            *(uint32_t *)value = n->bval;
        }
        return;
    }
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
    const DBusMessage *msg = (const DBusMessage *)iter->dummy1;
    if (msg->reply_kind == MOCK_DBUS_REPLY_TREE) {
        if (iter->dummy4 >= 0 && iter->dummy4 < msg->node_count) {
            sub->dummy4 = msg->nodes[iter->dummy4].first_child;
        } else {
            sub->dummy4 = -1;
        }
        return;
    }
    sub->dummy4 = iter->dummy4 + 1;
}

static int mock_dbus_message_iter_next(DBusMessageIter *iter) {
    if (iter == NULL || iter->dummy1 == NULL) {
        return 0;
    }
    const DBusMessage *msg = (const DBusMessage *)iter->dummy1;
    if (msg->reply_kind == MOCK_DBUS_REPLY_TREE) {
        if (iter->dummy4 >= 0 && iter->dummy4 < msg->node_count) {
            iter->dummy4 = msg->nodes[iter->dummy4].next_sibling;
            return (iter->dummy4 >= 0) ? 1 : 0;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- mock X11 / XTest / Xi */

static X11Display *mock_XOpenDisplay(const char *name) {
    g_mock.x11_open_display_calls++;
    mock_copy_str(g_mock.last_opened_display, sizeof(g_mock.last_opened_display),
                  (name != NULL) ? name : "");
    mock_copy_str(g_mock.last_opened_xauthority, sizeof(g_mock.last_opened_xauthority),
                  g_mock.env_xauthority_set ? g_mock.env_xauthority_buf : "");
    const char *eff = (name != NULL && name[0] != '\0') ? name : g_mock.env_display;
    if (eff == NULL || eff[0] == '\0') {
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
    if (strcmp(name, "_NET_WM_NAME") == 0) {
        return ATOM_NET_WM_NAME;
    }
    if (strcmp(name, "WM_NAME") == 0) {
        return ATOM_WM_NAME;
    }
    if (strcmp(name, "_GTK_APPLICATION_ID") == 0) {
        return ATOM_GTK_APP_ID;
    }
    if (strcmp(name, "_GTK_FRAME_EXTENTS") == 0) {
        return ATOM_GTK_FRAME_EXTENTS;
    }
    if (strcmp(name, "WM_CLASS") == 0) {
        return ATOM_WM_CLASS;
    }
    if (strcmp(name, "STRING") == 0) {
        return 31ul;
    }
    return 0ul;
}

static int mock_find_x11_win(X11Window w) {
    for (int i = 0; i < g_mock.x11_win_count; i++) {
        if (g_mock.x11_wins[i].win == w) {
            return i;
        }
    }
    return -1;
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

    if (g_mock.x11_win_count > 0) {
        int idx = mock_find_x11_win(w);
        if (idx >= 0) {
            if (prop == ATOM_WM_PID) {
                long *buf = (long *)malloc(sizeof(long));
                if (buf == NULL) return 1;
                buf[0] = g_mock.x11_wins[idx].pid;
                *actual_type = 6ul;
                *actual_fmt = 32;
                *nitems = 1ul;
                *data = (unsigned char *)buf;
                return 0;
            }
            if (prop == ATOM_NET_WM_NAME && g_mock.x11_wins[idx].title != NULL) {
                size_t len = strlen(g_mock.x11_wins[idx].title);
                unsigned char *buf = (unsigned char *)malloc(len + 1u);
                if (buf == NULL) return 1;
                memcpy(buf, g_mock.x11_wins[idx].title, len + 1u);
                *actual_type = 100ul;
                *actual_fmt = 8;
                *nitems = len;
                *data = buf;
                return 0;
            }
            if (prop == ATOM_GTK_FRAME_EXTENTS && g_mock.has_gtk_frame_extents != 0) {
                long *buf = (long *)calloc(4u, sizeof(long));
                if (buf == NULL) return 1;
                for (int k = 0; k < 4; k++) buf[k] = g_mock.gtk_frame_ext[k];
                *actual_type = 6ul;
                *actual_fmt = 32;
                *nitems = 4ul;
                *data = (unsigned char *)buf;
                return 0;
            }
            return 1;
        }
    }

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
    if (w == g_mock.target_win && prop == ATOM_GTK_FRAME_EXTENTS && g_mock.has_gtk_frame_extents != 0) {
        long *buf = (long *)calloc(4u, sizeof(long));
        if (buf == NULL) {
            return 1;
        }
        for (int k = 0; k < 4; k++) {
            buf[k] = g_mock.gtk_frame_ext[k];
        }
        *actual_type = 6ul;
        *actual_fmt = 32;
        *nitems = 4ul;
        *data = (unsigned char *)buf;
        return 0;
    }
    if (w == g_mock.target_win && prop == ATOM_NET_WM_NAME && g_mock.win_net_wm_name != NULL) {
        size_t len = strlen(g_mock.win_net_wm_name);
        unsigned char *buf = (unsigned char *)malloc(len + 1u);
        if (buf == NULL) return 1;
        memcpy(buf, g_mock.win_net_wm_name, len + 1u);
        *actual_type = 100ul;
        *actual_fmt = 8;
        *nitems = len;
        *bytes_after = g_mock.win_net_wm_name_bytes_after;
        *data = buf;
        return 0;
    }
    if (w == g_mock.target_win && prop == ATOM_WM_NAME && g_mock.win_wm_name != NULL) {
        size_t len = strlen(g_mock.win_wm_name);
        unsigned char *buf = (unsigned char *)malloc(len + 1u);
        if (buf == NULL) return 1;
        memcpy(buf, g_mock.win_wm_name, len + 1u);
        *actual_type = 31ul;
        *actual_fmt = 8;
        *nitems = len;
        *data = buf;
        return 0;
    }
    if (w == g_mock.target_win && prop == ATOM_GTK_APP_ID && g_mock.win_gtk_app_id != NULL) {
        size_t len = strlen(g_mock.win_gtk_app_id);
        unsigned char *buf = (unsigned char *)malloc(len + 1u);
        if (buf == NULL) return 1;
        memcpy(buf, g_mock.win_gtk_app_id, len + 1u);
        *actual_type = 100ul;
        *actual_fmt = 8;
        *nitems = len;
        *data = buf;
        return 0;
    }
    if (w == g_mock.target_win && prop == ATOM_WM_CLASS && g_mock.win_wm_class != NULL &&
        g_mock.win_wm_class_len > 0u) {
        unsigned char *buf = (unsigned char *)malloc(g_mock.win_wm_class_len);
        if (buf == NULL) return 1;
        memcpy(buf, g_mock.win_wm_class, g_mock.win_wm_class_len);
        *actual_type = 31ul;
        *actual_fmt = 8;
        *nitems = g_mock.win_wm_class_len;
        *data = buf;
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
    if (g_mock.x11_win_count > 0) {
        int idx = mock_find_x11_win(w);
        if (idx < 0) {
            return 0;
        }
        memset(attrs, 0, sizeof(*attrs));
        attrs->x = g_mock.x11_wins[idx].x;
        attrs->y = g_mock.x11_wins[idx].y;
        attrs->width = g_mock.x11_wins[idx].w;
        attrs->height = g_mock.x11_wins[idx].h;
        attrs->root = g_mock.root_win;
        attrs->map_state = 2;
        return 1;
    }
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
    if (g_mock.x11_win_count > 0) {
        int idx = mock_find_x11_win(src_w);
        if (idx < 0 || g_mock.translate_fail != 0) {
            return 0;
        }
        *dest_x = g_mock.x11_wins[idx].x + src_x;
        *dest_y = g_mock.x11_wins[idx].y + src_y;
        if (child != NULL) {
            *child = 0ul;
        }
        return 1;
    }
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

static int mock_XQueryTree(X11Display *dpy, X11Window w, X11Window *root_ret,
                           X11Window *parent_ret, X11Window **children_ret,
                           unsigned int *nchildren_ret) {
    (void)dpy;
    if (root_ret != NULL) *root_ret = g_mock.root_win;
    if (parent_ret != NULL) *parent_ret = 0ul;
    if (children_ret != NULL) *children_ret = NULL;
    if (nchildren_ret != NULL) *nchildren_ret = 0u;

    if (w == g_mock.root_win) {
        if (g_mock.x11_win_count > 0) {
            X11Window *arr = (X11Window *)calloc((size_t)g_mock.x11_win_count, sizeof(X11Window));
            if (arr == NULL) return 0;
            for (int i = 0; i < g_mock.x11_win_count; i++) {
                arr[i] = g_mock.x11_wins[i].win;
            }
            if (children_ret != NULL) *children_ret = arr;
            else free(arr);
            if (nchildren_ret != NULL) *nchildren_ret = (unsigned int)g_mock.x11_win_count;
            return 1;
        }
        if (g_mock.target_win != 0ul) {
            X11Window *arr = (X11Window *)calloc(1u, sizeof(X11Window));
            if (arr == NULL) return 0;
            arr[0] = g_mock.target_win;
            if (children_ret != NULL) *children_ret = arr;
            else free(arr);
            if (nchildren_ret != NULL) *nchildren_ret = 1u;
            return 1;
        }
        return 1;
    }
    if ((g_mock.x11_win_count > 0 && mock_find_x11_win(w) >= 0) || w == g_mock.target_win) {
        if (parent_ret != NULL) *parent_ret = g_mock.root_win;
        return 1;
    }
    return 0;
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
    if (strcmp(s, "ISO_Level3_Shift") == 0) {
        return KS_LEVEL3;
    }
    if (strcmp(s, "Mode_switch") == 0) {
        return KS_MODESW;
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
    if (ks == KS_LEVEL3) {
        return KC_LEVEL3;
    }
    if (ks == KS_MODESW) {
        return KC_MODESW;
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
    g_mock.xi_req_major = *maj;
    g_mock.xi_req_minor = *min;
    *maj = 2;
    *min = (*min < g_mock.xi_server_minor) ? *min : g_mock.xi_server_minor;
    return 0;
}

static int mock_XInitThreads(void) {
    return 1;
}

static int mock_XQueryExtension(X11Display *dpy, const char *name, int *opcode, int *ev, int *err) {
    (void)dpy;
    if (name != NULL && strcmp(name, "XInputExtension") == 0 && !g_mock.xi_ext_missing) {
        *opcode = g_mock.xi_opcode;
        *ev = 0;
        *err = 0;
        return 1;
    }
    return 0;
}

static int mock_XConnectionNumber(X11Display *dpy) {
    (void)dpy;
    if (g_mock.xi_pipe[0] < 0) {
        if (pipe(g_mock.xi_pipe) != 0) {
            return -1;
        }
    }
    return g_mock.xi_pipe[0];
}

static int mock_XPending(X11Display *dpy) {
    (void)dpy;
    pthread_mutex_lock(&g_mock.xi_queue_mu);
    int n = (g_mock.xi_q_tail - g_mock.xi_q_head + 32) % 32;
    pthread_mutex_unlock(&g_mock.xi_queue_mu);
    return n;
}

static int mock_XNextEvent(X11Display *dpy, X11Event *ev) {
    (void)dpy;
    memset(ev, 0, sizeof(*ev));
    uint8_t byte = 0u;
    if (g_mock.xi_pipe[0] >= 0) {
        ssize_t ignored = read(g_mock.xi_pipe[0], &byte, 1u);
        (void)ignored;
    }
    pthread_mutex_lock(&g_mock.xi_queue_mu);
    if (g_mock.xi_q_head != g_mock.xi_q_tail) {
        int idx = g_mock.xi_q_head;
        g_mock.xi_q_head = (g_mock.xi_q_head + 1) % 32;
        ev->type = DRACUA_X11_GENERIC_EVENT;
        ev->xcookie.extension = g_mock.xi_opcode;
        ev->xcookie.evtype = g_mock.xi_evtype_queue[idx];
        X11IRawEvent *copy = (X11IRawEvent *)malloc(sizeof(X11IRawEvent));
        if (copy != NULL) {
            *copy = g_mock.xi_queue[idx];
        }
        ev->xcookie.data = copy;
    }
    pthread_mutex_unlock(&g_mock.xi_queue_mu);
    return 0;
}

static int mock_XGetEventData(X11Display *dpy, X11GenericEventCookie *cookie) {
    (void)dpy;
    return (cookie != NULL && cookie->evtype != 0) ? 1 : 0;
}

static void mock_XFreeEventData(X11Display *dpy, X11GenericEventCookie *cookie) {
    (void)dpy;
    if (cookie != NULL && cookie->data != NULL) {
        free(cookie->data);
        cookie->data = NULL;
    }
}

static X11IDeviceInfo *mock_XIQueryDevice(X11Display *dpy, int deviceid, int *ndevices) {
    (void)dpy;
    (void)deviceid;
    g_mock.xi_query_device_calls++;
    if (g_mock.xi_query_device_null) {
        *ndevices = 0;
        return NULL;
    }
    int count = (g_mock.xi_extra_xtest_slave_id > 0) ? 4 : 3;
    X11IDeviceInfo *devs = (X11IDeviceInfo *)calloc((size_t)count, sizeof(X11IDeviceInfo));
    if (devs == NULL) {
        *ndevices = 0;
        return NULL;
    }
    devs[0].deviceid = 2;
    devs[0].name = (char *)"Virtual core pointer";
    devs[0].use = 1;
    devs[1].deviceid = g_mock.xi_xtest_slave_id;
    devs[1].name = (char *)"Virtual core XTEST pointer";
    devs[1].use = DRACUA_XI_SLAVE_POINTER;
    devs[2].deviceid = 9;
    devs[2].name = (char *)"AT Translated Set 2 keyboard";
    devs[2].use = DRACUA_XI_SLAVE_KEYBOARD;
    if (count == 4) {
        devs[3].deviceid = g_mock.xi_extra_xtest_slave_id;
        devs[3].name = (char *)"Virtual XTEST keyboard";
        devs[3].use = DRACUA_XI_SLAVE_KEYBOARD;
    }
    *ndevices = count;
    return devs;
}

static void mock_XIFreeDeviceInfo(X11IDeviceInfo *info) {
    free(info);
}

static int mock_XISelectEvents(X11Display *dpy, X11Window win, X11IEventMask *masks, int nmasks) {
    (void)win;
    (void)masks;
    (void)nmasks;
    if (g_mock.xi_select_delay_ms > 0) {
        struct timespec ts = {0, (long)g_mock.xi_select_delay_ms * 1000000l};
        nanosleep(&ts, NULL);
    }
    if (g_mock.xi_select_x11_error && g_mock.error_handler != NULL) {
        g_mock.error_handler(dpy, NULL);
        return 0;
    }
    return g_mock.xi_select_fail ? -1 : 0;
}

static X11RRMonitorInfo *mock_XRRGetMonitors(X11Display *dpy, X11Window root, int get_active,
                                             int *nmon) {
    (void)dpy;
    (void)root;
    (void)get_active;
    if (g_mock.monitor_count <= 0) {
        *nmon = 0;
        return NULL;
    }
    X11RRMonitorInfo *arr =
        (X11RRMonitorInfo *)calloc((size_t)g_mock.monitor_count, sizeof(X11RRMonitorInfo));
    if (arr == NULL) {
        *nmon = 0;
        return NULL;
    }
    memcpy(arr, g_mock.monitors, (size_t)g_mock.monitor_count * sizeof(X11RRMonitorInfo));
    *nmon = g_mock.monitor_count;
    return arr;
}

static void mock_XRRFreeMonitors(X11RRMonitorInfo *mons) {
    free(mons);
}

static int mock_XDisplayKeycodes(X11Display *dpy, int *min_kc, int *max_kc) {
    (void)dpy;
    *min_kc = 8;
    *max_kc = 12;
    return 1;
}

static unsigned long *mock_XGetKeyboardMapping(X11Display *dpy, unsigned int first_kc,
                                               int count, int *syms_per_kc) {
    (void)dpy;
    (void)first_kc;
    if (g_mock.x11_de_keymap) {
        *syms_per_kc = 6;
        unsigned long *map = (unsigned long *)calloc((size_t)count * 6u, sizeof(unsigned long));
        if (map == NULL) {
            return NULL;
        }
        /* German-like keymap: kc 8 -> q/Q/q/Q/@/Ω (cols 4..5 via ISO_Level3_Shift). */
        if (count >= 2) {
            map[0] = (unsigned long)'q';
            map[1] = (unsigned long)'Q';
            map[2] = (unsigned long)'q';
            map[3] = (unsigned long)'Q';
            map[4] = (unsigned long)'@';
            map[5] = 0x010003A9ul;
            /* kc 9 -> e/E/€ (col 2 via Mode_switch) */
            map[6] = (unsigned long)'e';
            map[7] = (unsigned long)'E';
            map[8] = 0x010020ACul;
        }
        return map;
    }
    *syms_per_kc = 2;
    unsigned long *map = (unsigned long *)calloc((size_t)count * 2u, sizeof(unsigned long));
    if (map == NULL) {
        return NULL;
    }
    /* kc 8 -> 'a'/'A', kc 9 -> 'b'/'B', kc 10 -> 'é'/'É' (0x00E9/0x00C9), kc 11 -> '1'/'!' */
    if (count >= 4) {
        map[0] = (unsigned long)'a';
        map[1] = (unsigned long)'A';
        map[2] = (unsigned long)'b';
        map[3] = (unsigned long)'B';
        map[4] = 0x00E9ul;
        map[5] = 0x00C9ul;
        map[6] = (unsigned long)'1';
        map[7] = (unsigned long)'!';
    }
    return map;
}

static void mock_enqueue_xi_event(int evtype, int deviceid, int sourceid) {
    if (g_mock.xi_pipe[1] < 0) {
        if (pipe(g_mock.xi_pipe) != 0) {
            return;
        }
    }
    pthread_mutex_lock(&g_mock.xi_queue_mu);
    int next = (g_mock.xi_q_tail + 1) % 32;
    if (next != g_mock.xi_q_head) {
        memset(&g_mock.xi_queue[g_mock.xi_q_tail], 0, sizeof(X11IRawEvent));
        g_mock.xi_queue[g_mock.xi_q_tail].evtype = evtype;
        g_mock.xi_queue[g_mock.xi_q_tail].deviceid = deviceid;
        g_mock.xi_queue[g_mock.xi_q_tail].sourceid = sourceid;
        g_mock.xi_evtype_queue[g_mock.xi_q_tail] = evtype;
        g_mock.xi_q_tail = next;
    }
    pthread_mutex_unlock(&g_mock.xi_queue_mu);
    uint8_t byte = 1u;
    ssize_t ignored = write(g_mock.xi_pipe[1], &byte, 1u);
    (void)ignored;
}

static void mock_wait_xi_drained(void) {
    for (int i = 0; i < 100; i++) {
        if (mock_XPending(NULL) == 0) {
            struct timespec ts = {0, 5 * 1000000l};
            nanosleep(&ts, NULL);
            if (mock_XPending(NULL) == 0) {
                return;
            }
        }
        struct timespec ts = {0, 5 * 1000000l};
        nanosleep(&ts, NULL);
    }
}

/* ---------------------------------------------------------------- mock capture / XShm / XComp / PW */

static int mock_destroy_ximage(X11Image *img) {
    g_mock.x11_destroy_image_calls++;
    if (img != NULL) {
        if (img->obdata != NULL) {
            free(img->data);
        }
        free(img);
    }
    return 1;
}

static void mock_fill_bgra(uint8_t *buf, int w, int h, int bpl) {
    for (int y = 0; y < h; y++) {
        uint8_t *row = buf + (size_t)y * (size_t)bpl;
        for (int x = 0; x < w; x++) {
            row[x * 4 + 0] = (uint8_t)(x * 16);
            row[x * 4 + 1] = (uint8_t)(y * 16);
            row[x * 4 + 2] = 180u;
            row[x * 4 + 3] = 255u;
        }
    }
}

static X11Image *mock_XGetImage(X11Display *dpy, unsigned long d, int x, int y, unsigned int w,
                                unsigned int h, unsigned long mask, int fmt) {
    (void)dpy; (void)d; (void)x; (void)y; (void)mask; (void)fmt;
    g_mock.x11_xgetimage_calls++;
    X11Image *img = (X11Image *)calloc(1u, sizeof(X11Image));
    if (img == NULL) return NULL;
    img->width = (int)w;
    img->height = (int)h;
    img->depth = 24;
    img->bits_per_pixel = 32;
    img->bytes_per_line = (int)w * 4;
    img->red_mask = 0x00FF0000ul;
    img->green_mask = 0x0000FF00ul;
    img->blue_mask = 0x000000FFul;
    img->data = (char *)malloc((size_t)img->bytes_per_line * (size_t)img->height);
    img->obdata = (char *)1; /* indicates heap-owned data */
    mock_fill_bgra((uint8_t *)img->data, img->width, img->height, img->bytes_per_line);
    img->f.destroy_image = mock_destroy_ximage;
    return img;
}

static int mock_XFreePixmap(X11Display *dpy, X11Pixmap p) {
    (void)dpy; (void)p;
    return 1;
}

static int mock_XShmQueryExtension(X11Display *dpy) {
    (void)dpy;
    return g_mock.x11_fail_xshm ? 0 : 1;
}

static X11Image *mock_XShmCreateImage(X11Display *dpy, void *vis, unsigned int depth, int fmt,
                                      char *data, X11ShmSegmentInfo *info, unsigned int w,
                                      unsigned int h) {
    (void)dpy; (void)vis; (void)depth; (void)fmt; (void)data; (void)info;
    X11Image *img = (X11Image *)calloc(1u, sizeof(X11Image));
    if (img == NULL) return NULL;
    img->width = (int)w;
    img->height = (int)h;
    img->depth = 24;
    img->bits_per_pixel = 32;
    img->bytes_per_line = (int)w * 4;
    img->red_mask = 0x00FF0000ul;
    img->green_mask = 0x0000FF00ul;
    img->blue_mask = 0x000000FFul;
    img->f.destroy_image = mock_destroy_ximage;
    return img;
}

static int mock_XShmAttach(X11Display *dpy, X11ShmSegmentInfo *info) {
    (void)dpy; (void)info;
    return g_mock.x11_fail_xshm ? 0 : 1;
}

static int mock_XShmDetach(X11Display *dpy, X11ShmSegmentInfo *info) {
    (void)dpy; (void)info;
    return 1;
}

static int mock_XShmGetImage(X11Display *dpy, unsigned long d, X11Image *img, int x, int y,
                             unsigned long mask) {
    (void)dpy; (void)d; (void)x; (void)y; (void)mask;
    g_mock.x11_xshm_calls++;
    if (g_mock.x11_fail_xshm) {
        return 0;
    }
    mock_fill_bgra((uint8_t *)img->data, img->width, img->height, img->bytes_per_line);
    return 1;
}

static int mock_XCompositeQueryExtension(X11Display *dpy, int *ev, int *er) {
    (void)dpy;
    if (ev) *ev = 0;
    if (er) *er = 0;
    return g_mock.x11_fail_xcomp ? 0 : 1;
}

static void mock_XCompositeRedirectWindow(X11Display *dpy, X11Window w, int update) {
    (void)dpy; (void)w; (void)update;
    g_mock.x11_xcomp_redirect_calls++;
}

static void mock_XCompositeUnredirectWindow(X11Display *dpy, X11Window w, int update) {
    (void)dpy; (void)w; (void)update;
    g_mock.x11_xcomp_unredirect_calls++;
}

static X11Pixmap mock_XCompositeNameWindowPixmap(X11Display *dpy, X11Window w) {
    (void)dpy; (void)w;
    return (X11Pixmap)0x777ul;
}

static void mock_pw_init(int *argc, char ***argv) { (void)argc; (void)argv; }
static const char *mock_pw_version(void) { return "1.0.5"; }

static int32_t mock_pw_grab_frame(uint64_t window_id, uint32_t timeout_ms,
                                  dracua_pw_frame_info_t *out) {
    (void)timeout_ms;
    if (g_mock.pw_grab_mode == 3) {
        return DRACUA_LINUX_ERR_CAPTURE_TIMEOUT;
    }
    if (g_mock.pw_grab_mode == 2) {
        out->window_id = window_id;
        out->data_type = DRACUA_PW_DATA_DMABUF;
        out->pixel_fmt = DRACUA_PW_FMT_BGRX;
        out->width = 16u;
        out->height = 16u;
        out->fd = -1;
        return DRACUA_LINUX_OK;
    }
    if (g_mock.pw_grab_mode == 1 || g_mock.pw_grab_mode == 4 || g_mock.pw_grab_mode == 5 ||
        g_mock.pw_grab_mode == 6) {
        int fd = -1;
#if defined(__linux__) && defined(MFD_ALLOW_SEALING)
        fd = memfd_create("dracua-pw-mock", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        if (fd < 0) return DRACUA_LINUX_ERR_PIPEWIRE_UNAVAILABLE;
#else
        char tmpl[] = "/tmp/dracua-pw-mock-XXXXXX";
        fd = mkstemp(tmpl);
        if (fd < 0) return DRACUA_LINUX_ERR_PIPEWIRE_UNAVAILABLE;
        unlink(tmpl);
#endif
        uint32_t w = 16u, h = 16u;
        size_t stride = (size_t)w * 4u;
        size_t sz = stride * (size_t)h;
        size_t write_sz = (g_mock.pw_grab_mode == 4) ? 16u : sz;
        uint8_t *buf = (uint8_t *)malloc(sz);
        if (buf == NULL) { close(fd); return DRACUA_LINUX_ERR_INTERNAL; }
        mock_fill_bgra(buf, (int)w, (int)h, (int)stride);
        ssize_t wr = write(fd, buf, write_sz);
        free(buf);
        if (wr != (ssize_t)write_sz) { close(fd); return DRACUA_LINUX_ERR_INTERNAL; }
#if defined(__linux__) && defined(F_ADD_SEALS) && defined(F_SEAL_SHRINK)
        if (g_mock.pw_grab_mode != 6) {
            if (fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK) != 0) {
                close(fd);
                return DRACUA_LINUX_ERR_INTERNAL;
            }
        }
#endif
        out->window_id = (g_mock.pw_grab_mode == 5) ? (window_id + 1u) : window_id;
        out->data_type = DRACUA_PW_DATA_MEMFD;
        out->pixel_fmt = DRACUA_PW_FMT_BGRX;
        out->fd = fd;
        out->offset = 0u;
        out->stride = (uint32_t)stride;
        out->width = w;
        out->height = h;
        out->map_size = sz;
        return DRACUA_LINUX_OK;
    }
    return DRACUA_LINUX_ERR_PIPEWIRE_UNAVAILABLE;
}

#if !(defined(__linux__) && defined(F_GET_SEALS) && defined(F_SEAL_SHRINK))
static int mock_pw_get_seals(int fd) {
    (void)fd;
    return (g_mock.pw_grab_mode == 6) ? 0 : DRACUA_PW_SEAL_SHRINK;
}
#endif

static void mock_dbus_bus_add_match(DBusConnection *conn, const char *rule, DBusError *err) {
    (void)conn; (void)err;
    if (rule != NULL && strstr(rule, "org.freedesktop.portal.Request") != NULL) {
        g_mock.portal_match_subscribed = 1;
    }
}

static int mock_dbus_connection_read_write(DBusConnection *conn, int timeout_ms) {
    (void)conn;
    if (g_mock.portal_mode == 4 && g_mock.portal_pop_step == 3) {
        long ms = (timeout_ms > 0 && timeout_ms < 20) ? (long)timeout_ms : 5L;
        struct timespec ts = {0, ms * 1000000L};
        nanosleep(&ts, NULL);
    }
    return 1;
}

static DBusMessage *mock_dbus_connection_pop_message(DBusConnection *conn) {
    (void)conn;
    if (g_mock.portal_pop_step == 0) {
        return NULL;
    }
    if (g_mock.portal_mode == 4 && g_mock.portal_pop_step == 3) {
        return NULL; /* simulate Start timeout */
    }
    int step = g_mock.portal_pop_step;
    g_mock.portal_pop_step = 0;

    DBusMessage *sig = mock_new_tree_reply();
    sig->msg_type = DRACUA_DBUS_MESSAGE_TYPE_SIGNAL;
    mock_copy_str(sig->iface, sizeof(sig->iface), "org.freedesktop.portal.Request");
    mock_copy_str(sig->method, sizeof(sig->method), "Response");
    mock_copy_str(sig->path, sizeof(sig->path), g_mock.portal_last_req_path);

    uint32_t status =
        ((g_mock.portal_mode == 2 && step == 3) || (g_mock.portal_mode == 5 && step == 1)) ? 1u : 0u;
    g_mock.portal_last_resp_status = (int)status;
    int n0 = mock_msg_add_node(sig, -1, DRACUA_DBUS_TYPE_UINT32, NULL, status, 0, 0u);
    int arr = mock_msg_add_node(sig, -1, DRACUA_DBUS_TYPE_ARRAY, NULL, 0u, 0, 0u);
    sig->nodes[n0].next_sibling = arr;
    if (status == 0u && step == 1) {
        int ent = mock_msg_add_node(sig, arr, DRACUA_DBUS_TYPE_DICT_ENTRY, NULL, 0u, 0, 0u);
        mock_msg_add_node(sig, ent, DRACUA_DBUS_TYPE_STRING, "session_handle", 0u, 0, 0u);
        int var = mock_msg_add_node(sig, ent, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
        mock_msg_add_node(sig, var, DRACUA_DBUS_TYPE_STRING,
                          "/org/freedesktop/portal/desktop/session/1/dracua", 0u, 0, 0u);
    } else if (status == 0u && step == 3 && g_mock.portal_reply_token != NULL) {
        int ent = mock_msg_add_node(sig, arr, DRACUA_DBUS_TYPE_DICT_ENTRY, NULL, 0u, 0, 0u);
        mock_msg_add_node(sig, ent, DRACUA_DBUS_TYPE_STRING, "restore_token", 0u, 0, 0u);
        int var = mock_msg_add_node(sig, ent, DRACUA_DBUS_TYPE_VARIANT, NULL, 0u, 0, 0u);
        mock_msg_add_node(sig, var, DRACUA_DBUS_TYPE_STRING, g_mock.portal_reply_token, 0u, 0, 0u);
    }
    return sig;
}

static int mock_dbus_message_is_signal(DBusMessage *msg, const char *iface, const char *member) {
    if (msg == NULL || iface == NULL || member == NULL) {
        return 0;
    }
    return (msg->msg_type == DRACUA_DBUS_MESSAGE_TYPE_SIGNAL && strcmp(msg->iface, iface) == 0 &&
            strcmp(msg->method, member) == 0);
}

static const char *mock_dbus_message_get_path(DBusMessage *msg) {
    return (msg != NULL) ? msg->path : NULL;
}

static void mock_dbus_message_iter_init_append(DBusMessage *msg, DBusMessageIter *iter) {
    if (msg == NULL || iter == NULL) {
        return;
    }
    memset(iter, 0, sizeof(*iter));
    int root = mock_msg_add_node(msg, -1, DRACUA_DBUS_TYPE_STRUCT, "__args__", 0u, 0, 0u);
    msg->has_append_root = 1;
    msg->append_root = root;
    iter->dummy1 = msg;
    iter->dummy4 = root;
}

static int mock_dbus_message_iter_open_container(DBusMessageIter *iter, int type,
                                                 const char *contained_sig,
                                                 DBusMessageIter *sub) {
    if (iter == NULL || iter->dummy1 == NULL || sub == NULL) {
        return 0;
    }
    DBusMessage *msg = (DBusMessage *)iter->dummy1;
    int id = mock_msg_add_node(msg, iter->dummy4, type,
                               contained_sig ? contained_sig : "", 0u, 0, 0u);
    if (id < 0) {
        return 0;
    }
    memset(sub, 0, sizeof(*sub));
    sub->dummy1 = msg;
    sub->dummy4 = id;
    return 1;
}

static int mock_dbus_message_iter_close_container(DBusMessageIter *iter, DBusMessageIter *sub) {
    (void)iter;
    (void)sub;
    return 1;
}

static int mock_dbus_message_iter_append_basic(DBusMessageIter *iter, int type, const void *value) {
    if (iter == NULL || iter->dummy1 == NULL || value == NULL) {
        return 0;
    }
    DBusMessage *msg = (DBusMessage *)iter->dummy1;
    if (type == DRACUA_DBUS_TYPE_STRING || type == DRACUA_DBUS_TYPE_OBJECT_PATH) {
        const char *s = *(const char *const *)value;
        return (mock_msg_add_node(msg, iter->dummy4, type, s ? s : "", 0u, 0, 0u) >= 0) ? 1 : 0;
    }
    if (type == DRACUA_DBUS_TYPE_UINT32) {
        uint32_t u = *(const uint32_t *)value;
        return (mock_msg_add_node(msg, iter->dummy4, type, NULL, u, 0, 0u) >= 0) ? 1 : 0;
    }
    if (type == DRACUA_DBUS_TYPE_INT32) {
        int32_t iv = *(const int32_t *)value;
        return (mock_msg_add_node(msg, iter->dummy4, type, NULL, 0u, iv, 0u) >= 0) ? 1 : 0;
    }
    return 0;
}

static int32_t mock_ei_attach_fd(int fd) {
    g_mock.ei_attach_calls++;
    if (fd >= 0) {
        close(fd);
    }
    return DRACUA_LINUX_OK;
}

static int32_t mock_ei_poll_event(void) {
    int32_t ev = g_mock.ei_next_event;
    g_mock.ei_next_event = DRACUA_EI_EVENT_NONE;
    return ev;
}

static int32_t mock_ei_send_event(const dracua_linux_event_t *event, const uint8_t *text_utf8,
                                  size_t text_len) {
    (void)event; (void)text_utf8; (void)text_len;
    g_mock.ei_send_calls++;
    return DRACUA_LINUX_OK;
}

static void mock_ei_close(void) {
    g_mock.ei_close_calls++;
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
    if (strcmp(filename, "libXrandr.so.2") == 0) {
        return g_mock.have_xrandr ? &g_handle_xrandr_tag : NULL;
    }
    if (strcmp(filename, "libXext.so.6") == 0) {
        return g_mock.have_xext ? &g_handle_xext_tag : NULL;
    }
    if (strcmp(filename, "libXcomposite.so.1") == 0) {
        return g_mock.have_xcomp ? &g_handle_xcomp_tag : NULL;
    }
    if (strcmp(filename, "libpipewire-0.3.so.0") == 0) {
        return g_mock.have_pw ? &g_handle_pw_tag : NULL;
    }
    if (strcmp(filename, "libei.so.1") == 0) {
        return g_mock.have_ei ? &g_handle_ei_tag : NULL;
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
        if (strcmp(symbol, "dbus_message_get_type") == 0) return (void *)mock_dbus_message_get_type;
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
        if (strcmp(symbol, "dbus_bus_add_match") == 0) return (void *)mock_dbus_bus_add_match;
        if (strcmp(symbol, "dbus_connection_read_write") == 0)
            return (void *)mock_dbus_connection_read_write;
        if (strcmp(symbol, "dbus_connection_pop_message") == 0)
            return (void *)mock_dbus_connection_pop_message;
        if (strcmp(symbol, "dbus_message_is_signal") == 0)
            return (void *)mock_dbus_message_is_signal;
        if (strcmp(symbol, "dbus_message_get_path") == 0)
            return (void *)mock_dbus_message_get_path;
        if (strcmp(symbol, "dbus_message_iter_init_append") == 0)
            return (void *)mock_dbus_message_iter_init_append;
        if (strcmp(symbol, "dbus_message_iter_open_container") == 0)
            return (void *)mock_dbus_message_iter_open_container;
        if (strcmp(symbol, "dbus_message_iter_close_container") == 0)
            return (void *)mock_dbus_message_iter_close_container;
        if (strcmp(symbol, "dbus_message_iter_append_basic") == 0)
            return (void *)mock_dbus_message_iter_append_basic;
    } else if (handle == &g_handle_x11_tag) {
        if (strcmp(symbol, "XInitThreads") == 0) return (void *)mock_XInitThreads;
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
        if (strcmp(symbol, "XQueryTree") == 0) return (void *)mock_XQueryTree;
        if (strcmp(symbol, "XQueryExtension") == 0) return (void *)mock_XQueryExtension;
        if (strcmp(symbol, "XConnectionNumber") == 0) return (void *)mock_XConnectionNumber;
        if (strcmp(symbol, "XPending") == 0) return (void *)mock_XPending;
        if (strcmp(symbol, "XNextEvent") == 0) return (void *)mock_XNextEvent;
        if (strcmp(symbol, "XGetEventData") == 0) return (void *)mock_XGetEventData;
        if (strcmp(symbol, "XFreeEventData") == 0) return (void *)mock_XFreeEventData;
        if (strcmp(symbol, "XDisplayKeycodes") == 0) return (void *)mock_XDisplayKeycodes;
        if (strcmp(symbol, "XGetKeyboardMapping") == 0) return (void *)mock_XGetKeyboardMapping;
        if (strcmp(symbol, "XGetImage") == 0) return (void *)mock_XGetImage;
        if (strcmp(symbol, "XFreePixmap") == 0) return (void *)mock_XFreePixmap;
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
        if (strcmp(symbol, "XIQueryDevice") == 0) return (void *)mock_XIQueryDevice;
        if (strcmp(symbol, "XIFreeDeviceInfo") == 0) return (void *)mock_XIFreeDeviceInfo;
        if (strcmp(symbol, "XISelectEvents") == 0) return (void *)mock_XISelectEvents;
    } else if (handle == &g_handle_xrandr_tag) {
        if (strcmp(symbol, "XRRGetMonitors") == 0) return (void *)mock_XRRGetMonitors;
        if (strcmp(symbol, "XRRFreeMonitors") == 0) return (void *)mock_XRRFreeMonitors;
    } else if (handle == &g_handle_xext_tag) {
        if (strcmp(symbol, "XShmQueryExtension") == 0) return (void *)mock_XShmQueryExtension;
        if (strcmp(symbol, "XShmCreateImage") == 0) return (void *)mock_XShmCreateImage;
        if (strcmp(symbol, "XShmAttach") == 0) return (void *)mock_XShmAttach;
        if (strcmp(symbol, "XShmDetach") == 0) return (void *)mock_XShmDetach;
        if (strcmp(symbol, "XShmGetImage") == 0) return (void *)mock_XShmGetImage;
    } else if (handle == &g_handle_xcomp_tag) {
        if (strcmp(symbol, "XCompositeQueryExtension") == 0)
            return (void *)mock_XCompositeQueryExtension;
        if (strcmp(symbol, "XCompositeRedirectWindow") == 0)
            return (void *)mock_XCompositeRedirectWindow;
        if (strcmp(symbol, "XCompositeUnredirectWindow") == 0)
            return (void *)mock_XCompositeUnredirectWindow;
        if (strcmp(symbol, "XCompositeNameWindowPixmap") == 0)
            return (void *)mock_XCompositeNameWindowPixmap;
    } else if (handle == &g_handle_pw_tag) {
        if (strcmp(symbol, "pw_init") == 0) return (void *)mock_pw_init;
        if (strcmp(symbol, "pw_get_library_version") == 0) return (void *)mock_pw_version;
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
    if (strcmp(name, "XDG_STATE_HOME") == 0) return g_mock.env_xdg_state;
    if (strcmp(name, "HOME") == 0) return g_mock.env_home;
    if (strcmp(name, "XAUTHORITY") == 0) {
        return g_mock.env_xauthority_set ? g_mock.env_xauthority_buf : NULL;
    }
    return NULL;
}

static int dracua_mock_setenv(const char *name, const char *value, int overwrite) {
    if (name == NULL || value == NULL) {
        return -1;
    }
    if (strcmp(name, "XAUTHORITY") == 0 && (overwrite != 0 || !g_mock.env_xauthority_set)) {
        mock_copy_str(g_mock.env_xauthority_buf, sizeof(g_mock.env_xauthority_buf), value);
        g_mock.env_xauthority_set = 1;
    }
    return 0;
}

static int dracua_mock_unsetenv(const char *name) {
    if (name == NULL) {
        return -1;
    }
    if (strcmp(name, "XAUTHORITY") == 0) {
        g_mock.env_xauthority_set = 0;
        g_mock.env_xauthority_buf[0] = '\0';
    }
    return 0;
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

    /* With AT_SPI_BUS_ADDRESS set directly, ax_snapshot_json opens the a11y bus without session probing. */
    mock_reset();
    g_mock.env_atspi = "unix:path=/tmp/mock-atspi-bus";
    CHECK(dracua_linux_ax_snapshot_json(&ax_req, &ax_stats, ax_buf, sizeof(ax_buf)) ==
          DRACUA_LINUX_ERR_ATSPI_UNAVAILABLE);
    CHECK(g_mock.dbus_name_has_owner_a11y_calls == 0);
    CHECK(g_mock.dbus_open_private_calls == 1);
    CHECK(g_mock.dbus_activating_method_calls == 0);
    CHECK(g_mock.dbus_live_messages == 0);
    CHECK(g_mock.dbus_live_connections == 0);
    CHECK(g_mock.dbus_conn_close_calls == 1);
    CHECK(g_mock.dbus_conn_unref_calls == 1);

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

    /* With libXi loaded but XISelectEvents failing, fail closed with -46. */
    mock_reset();
    g_mock.xi_select_fail = 1;
    count = 99u;
    CHECK(dracua_linux_human_events(g_mock.target_win, &count) ==
          DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(count == 0u);

    /* Foreground input MUST refuse cleanly with -46 when monitor startup fails. */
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

    /* X11 error during XISelectEvents also stays fail-closed with -46. */
    mock_reset();
    g_mock.xi_select_x11_error = 1;
    CHECK(dracua_linux_human_events(g_mock.target_win, &count) ==
          DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(count == 0u);

    /* Scoped Xvfb bg_event MUST also refuse with -46 when monitor startup fails. */
    mock_reset();
    g_mock.env_display = ":99";
    g_mock.env_xvfb = "1";
    g_mock.xi_select_fail = 1;
    CHECK(dracua_linux_bg_event(&ev, key_c, 1u) == DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(g_mock.event_count == 0);

    /* When a live monitor IS active (mocked), human_events returns OK and its monotonic count. */
    dracua_posix_test_set_human_monitor(1, 7u);
    CHECK(dracua_linux_human_events(0u, &count) == DRACUA_LINUX_OK);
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

    /* Monitor startup failure (XISelectEvents failed): refuse with -46 before anything moves. */
    mock_reset();
    g_mock.xi_select_fail = 1;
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

static void test_193_xi2_monitor_xtest_exclusion_and_hierarchy(void) {
    mock_reset();
    g_mock.xi_xtest_slave_id = 4;
    g_mock.active_win = 0x2001ul;

    uint64_t count = 99u;
    CHECK(dracua_linux_human_events(0u, &count) == DRACUA_LINUX_OK);
    CHECK(count == 0u);

    /* XTEST slave events MUST be ignored. */
    mock_enqueue_xi_event(DRACUA_XI_RAW_BUTTON_PRESS, 2, 4);
    mock_enqueue_xi_event(DRACUA_XI_RAW_KEY_PRESS, 4, 4);
    mock_wait_xi_drained();
    CHECK(dracua_linux_human_events(0u, &count) == DRACUA_LINUX_OK);
    CHECK(count == 0u);

    /* Real hardware slave (sourceid 9) increments desktop and active window counters only. */
    mock_enqueue_xi_event(DRACUA_XI_RAW_KEY_PRESS, 3, 9);
    mock_wait_xi_drained();
    CHECK(dracua_linux_human_events(0u, &count) == DRACUA_LINUX_OK);
    CHECK(count == 1u);
    CHECK(dracua_linux_human_events(0x2001ul, &count) == DRACUA_LINUX_OK);
    CHECK(count == 1u);
    CHECK(dracua_linux_human_events(0x9999ul, &count) == DRACUA_LINUX_OK);
    CHECK(count == 0u);

    /* XI_HierarchyChanged refreshes XTEST slave table and excludes newly attached XTEST device 12. */
    int qcalls_before = g_mock.xi_query_device_calls;
    g_mock.xi_extra_xtest_slave_id = 12;
    mock_enqueue_xi_event(DRACUA_XI_HIERARCHY_CHANGED, 0, 0);
    mock_enqueue_xi_event(DRACUA_XI_RAW_KEY_PRESS, 3, 12);
    mock_wait_xi_drained();
    CHECK(g_mock.xi_query_device_calls > qcalls_before);
    CHECK(dracua_linux_human_events(0u, &count) == DRACUA_LINUX_OK);
    CHECK(count == 1u);

    dracua_stop_human_monitor();
}

static void test_193_window_metadata_and_randr_display_id(void) {
    mock_reset();
    g_mock.monitor_count = 2;
    g_mock.monitors[0].x = 0;
    g_mock.monitors[0].y = 0;
    g_mock.monitors[0].width = 1920;
    g_mock.monitors[0].height = 1080;
    g_mock.monitors[0].primary = 1;
    g_mock.monitors[1].x = 1920;
    g_mock.monitors[1].y = 0;
    g_mock.monitors[1].width = 1920;
    g_mock.monitors[1].height = 1080;
    g_mock.root_x = 2100;
    g_mock.root_y = 120;
    g_mock.win_net_wm_name = "Draft \"Q4\" \\ Notes";
    static const char wm_class[] = "editor\0org.gnome.TextEditor";
    g_mock.win_wm_class = wm_class;
    g_mock.win_wm_class_len = sizeof(wm_class);

    uint8_t buf[1024];
    uint64_t len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, buf, sizeof(buf) - 1u, &len) == DRACUA_LINUX_OK);
    buf[len] = '\0';
    CHECK(strstr((const char *)buf, "\"display_id\":2") != NULL);
    CHECK(strstr((const char *)buf, "\"bundle_id\":\"org.gnome.TextEditor\"") != NULL);
    CHECK(strstr((const char *)buf, "\"title\":\"Draft \\\"Q4\\\" \\\\ Notes\"") != NULL);

    /* WM_NAME fallback when _NET_WM_NAME is absent, plus _GTK_APPLICATION_ID precedence. */
    mock_reset();
    g_mock.win_wm_name = "Fallback Title";
    g_mock.win_gtk_app_id = "org.example.GtkTool";
    len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, buf, sizeof(buf) - 1u, &len) == DRACUA_LINUX_OK);
    buf[len] = '\0';
    CHECK(strstr((const char *)buf, "\"title\":\"Fallback Title\"") != NULL);
    CHECK(strstr((const char *)buf, "\"bundle_id\":\"org.example.GtkTool\"") != NULL);
    CHECK(strstr((const char *)buf, "\"toolkit\":\"gtk\"") != NULL);
}

static void test_193_unicode_hover_scroll_and_drag_xtest(void) {
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);

    /* Unicode typing: "aBé" (UTF-8: 0x61 0x42 0xC3 0xA9). */
    dracua_linux_event_t type_ev = {
        .pid = 4242, .kind = DRACUA_LINUX_EVENT_TEXT_UNICODE, .window_id = g_mock.target_win,
        .local_x = 0.0, .local_y = 0.0, .button = 0u, .click_count = 1u,
        .modifiers = 0u, .flags = 0u,
    };
    const uint8_t text[] = {'a', 'B', 0xC3u, 0xA9u};
    CHECK(dracua_linux_foreground_event(&type_ev, text, sizeof(text)) == DRACUA_LINUX_OK);
    /* 'a' (2) + 'B' with shift (4) + 'é' (2) = 8 key events. */
    CHECK(g_mock.event_count == 8);

    /* Malformed UTF-8 fails closed with 0 events sent. */
    g_mock.event_count = 0;
    const uint8_t bad_utf8[] = {0xC3u, 0x28u};
    CHECK(dracua_linux_foreground_event(&type_ev, bad_utf8, sizeof(bad_utf8)) ==
          DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(g_mock.event_count == 0);

    /* Unmappable character fails closed with 0 events sent (all-or-nothing pre-resolution). */
    const uint8_t unmap[] = {'a', 0xE2u, 0x98u, 0x83u}; /* snowman U+2603 not in mock keymap */
    CHECK(dracua_linux_foreground_event(&type_ev, unmap, sizeof(unmap)) ==
          DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(g_mock.event_count == 0);

    /* Hover (MOUSE_MOVE). */
    g_mock.event_count = 0;
    dracua_linux_event_t hover = {
        .pid = 4242, .kind = DRACUA_LINUX_EVENT_MOUSE_MOVE, .window_id = g_mock.target_win,
        .local_x = 15.0, .local_y = 25.0, .button = 0u, .click_count = 1u,
        .modifiers = 0u, .flags = 0u,
    };
    CHECK(dracua_linux_foreground_event(&hover, NULL, 0u) == DRACUA_LINUX_OK);
    CHECK(g_mock.event_count == 1 && g_mock.events[0].kind == MOCK_EV_MOTION &&
          g_mock.events[0].a == 315 && g_mock.events[0].b == 425);

    /* Scroll down 2 notches -> X11 button 5 press/release twice after motion. */
    g_mock.event_count = 0;
    dracua_linux_event_t scroll = hover;
    scroll.kind = DRACUA_LINUX_EVENT_MOUSE_SCROLL;
    scroll.button = 1u;
    scroll.click_count = 2u;
    CHECK(dracua_linux_foreground_event(&scroll, NULL, 0u) == DRACUA_LINUX_OK);
    CHECK(g_mock.event_count == 5);
    CHECK(g_mock.events[1].kind == MOCK_EV_BUTTON && g_mock.events[1].a == 5 &&
          g_mock.events[1].b == 1);
    CHECK(g_mock.events[4].kind == MOCK_EV_BUTTON && g_mock.events[4].a == 5 &&
          g_mock.events[4].b == 0);

    /* Drag from (10,20) to (90,100) -> motion + button down + 8 steps + button up = 11 events. */
    g_mock.event_count = 0;
    dracua_linux_event_t drag = hover;
    drag.kind = DRACUA_LINUX_EVENT_MOUSE_DRAG;
    drag.local_x = 10.0;
    drag.local_y = 20.0;
    const uint8_t drag_end[] = "90,100";
    CHECK(dracua_linux_foreground_event(&drag, drag_end, sizeof(drag_end) - 1u) == DRACUA_LINUX_OK);
    CHECK(g_mock.event_count == 11);
    CHECK(g_mock.events[1].kind == MOCK_EV_BUTTON && g_mock.events[1].a == 1 &&
          g_mock.events[1].b == 1);
    CHECK(g_mock.events[9].kind == MOCK_EV_MOTION && g_mock.events[9].a == 390 &&
          g_mock.events[9].b == 500);
    CHECK(g_mock.events[10].kind == MOCK_EV_BUTTON && g_mock.events[10].a == 1 &&
          g_mock.events[10].b == 0);
}

static int mock_is_valid_utf8(const uint8_t *buf, size_t len) {
    if (buf == NULL) {
        return len == 0u;
    }
    size_t i = 0u;
    while (i < len) {
        uint8_t b0 = buf[i];
        if (b0 < 0x80u) {
            i += 1u;
        } else if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1u >= len || (buf[i + 1u] & 0xC0u) != 0x80u) {
                return 0;
            }
            i += 2u;
        } else if (b0 == 0xE0u) {
            if (i + 2u >= len || buf[i + 1u] < 0xA0u || buf[i + 1u] > 0xBFu ||
                (buf[i + 2u] & 0xC0u) != 0x80u) {
                return 0;
            }
            i += 3u;
        } else if ((b0 >= 0xE1u && b0 <= 0xECu) || b0 == 0xEEu || b0 == 0xEFu) {
            if (i + 2u >= len || (buf[i + 1u] & 0xC0u) != 0x80u ||
                (buf[i + 2u] & 0xC0u) != 0x80u) {
                return 0;
            }
            i += 3u;
        } else if (b0 == 0xEDu) {
            if (i + 2u >= len || buf[i + 1u] < 0x80u || buf[i + 1u] > 0x9Fu ||
                (buf[i + 2u] & 0xC0u) != 0x80u) {
                return 0;
            }
            i += 3u;
        } else if (b0 == 0xF0u) {
            if (i + 3u >= len || buf[i + 1u] < 0x90u || buf[i + 1u] > 0xBFu ||
                (buf[i + 2u] & 0xC0u) != 0x80u || (buf[i + 3u] & 0xC0u) != 0x80u) {
                return 0;
            }
            i += 4u;
        } else if (b0 >= 0xF1u && b0 <= 0xF3u) {
            if (i + 3u >= len || (buf[i + 1u] & 0xC0u) != 0x80u ||
                (buf[i + 2u] & 0xC0u) != 0x80u || (buf[i + 3u] & 0xC0u) != 0x80u) {
                return 0;
            }
            i += 4u;
        } else if (b0 == 0xF4u) {
            if (i + 3u >= len || buf[i + 1u] < 0x80u || buf[i + 1u] > 0x8Fu ||
                (buf[i + 2u] & 0xC0u) != 0x80u || (buf[i + 3u] & 0xC0u) != 0x80u) {
                return 0;
            }
            i += 4u;
        } else {
            return 0;
        }
    }
    return 1;
}

static void test_193_r1_utf8_and_latin1_window_metadata(void) {
    uint8_t buf[4096];
    uint64_t len = 0u;

    /* 1. Latin-1 WM_NAME ("caf\xe9") with _NET_WM_NAME absent -> valid UTF-8 "caf\xc3\xa9". */
    mock_reset();
    g_mock.win_wm_name = "caf\xe9";
    CHECK(dracua_linux_list_windows_json(0u, buf, sizeof(buf) - 1u, &len) == DRACUA_LINUX_OK);
    buf[len] = '\0';
    CHECK(mock_is_valid_utf8(buf, (size_t)len) == 1);
    CHECK(strstr((const char *)buf, "\"title\":\"caf\xc3\xa9\"") != NULL);

    /* 2a. Overlong multi-byte _NET_WM_NAME (435 repeats of "\xe6\x97\xa5" = 1,305 bytes). */
    char long_title[435 * 3 + 1];
    for (int i = 0; i < 435; i++) {
        long_title[i * 3 + 0] = '\xe6';
        long_title[i * 3 + 1] = '\x97';
        long_title[i * 3 + 2] = '\xa5';
    }
    long_title[435 * 3] = '\0';
    mock_reset();
    g_mock.win_net_wm_name = long_title;
    len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, buf, sizeof(buf) - 1u, &len) == DRACUA_LINUX_OK);
    buf[len] = '\0';
    CHECK(mock_is_valid_utf8(buf, (size_t)len) == 1);
    CHECK(strstr((const char *)buf, "\xEF\xBF\xBD") == NULL);

    /* 2b. Offset overlong multi-byte _NET_WM_NAME ("A" + 435 repeats -> splits 3-byte char at 1023). */
    char offset_title[1 + 435 * 3 + 1];
    offset_title[0] = 'A';
    memcpy(offset_title + 1, long_title, sizeof(long_title));
    mock_reset();
    g_mock.win_net_wm_name = offset_title;
    len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, buf, sizeof(buf) - 1u, &len) == DRACUA_LINUX_OK);
    buf[len] = '\0';
    CHECK(mock_is_valid_utf8(buf, (size_t)len) == 1);
    CHECK(strstr((const char *)buf, "\xEF\xBF\xBD") == NULL);
    {
        const char *tp = strstr((const char *)buf, "\"title\":\"");
        CHECK(tp != NULL);
        if (tp != NULL) {
            tp += 9;
            const char *te = strchr(tp, '"');
            CHECK(te != NULL);
            if (te != NULL) {
                size_t tlen = (size_t)(te - tp);
                CHECK(tlen == 1u + 340u * 3u);
            }
        }
    }

    /* 2c. X11 bytes_after > 0 trailing incomplete UTF-8 sequence trimmed cleanly without U+FFFD. */
    mock_reset();
    g_mock.win_net_wm_name = "Hi\xe6\x97";
    g_mock.win_net_wm_name_bytes_after = 12ul;
    len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, buf, sizeof(buf) - 1u, &len) == DRACUA_LINUX_OK);
    buf[len] = '\0';
    CHECK(mock_is_valid_utf8(buf, (size_t)len) == 1);
    CHECK(strstr((const char *)buf, "\"title\":\"Hi\"") != NULL);
    CHECK(strstr((const char *)buf, "\xEF\xBF\xBD") == NULL);

    /* 3. Invalid UTF-8 bytes in _NET_WM_NAME (lone 0xFF, overlong 0xC0 0xAF, surrogate 0xED 0xA0 0x80). */
    mock_reset();
    g_mock.win_net_wm_name = "a\xff" "b\xc0\xaf" "c\xed\xa0\x80" "d";
    len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, buf, sizeof(buf) - 1u, &len) == DRACUA_LINUX_OK);
    buf[len] = '\0';
    CHECK(mock_is_valid_utf8(buf, (size_t)len) == 1);
    CHECK(strstr((const char *)buf, "\xEF\xBF\xBD") != NULL);

    /* 4. Latin-1 WM_CLASS ("inst\0Caf\xe9App\0") -> valid UTF-8 "Caf\xc3\xa9App". */
    mock_reset();
    static const char latin1_class[] = "inst\0Caf\xe9" "App";
    g_mock.win_wm_class = latin1_class;
    g_mock.win_wm_class_len = sizeof(latin1_class);
    len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, buf, sizeof(buf) - 1u, &len) == DRACUA_LINUX_OK);
    buf[len] = '\0';
    CHECK(mock_is_valid_utf8(buf, (size_t)len) == 1);
    CHECK(strstr((const char *)buf, "\"bundle_id\":\"Caf\xc3\xa9" "App\"") != NULL);

    /* 5a. Overlong multi-byte _GTK_APPLICATION_ID (100 repeats of "\xe6\x97\xa5" = 300 bytes). */
    char long_gtk[100 * 3 + 1];
    for (int i = 0; i < 100; i++) {
        long_gtk[i * 3 + 0] = '\xe6';
        long_gtk[i * 3 + 1] = '\x97';
        long_gtk[i * 3 + 2] = '\xa5';
    }
    long_gtk[100 * 3] = '\0';
    mock_reset();
    g_mock.win_gtk_app_id = long_gtk;
    len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, buf, sizeof(buf) - 1u, &len) == DRACUA_LINUX_OK);
    buf[len] = '\0';
    CHECK(mock_is_valid_utf8(buf, (size_t)len) == 1);
    CHECK(strstr((const char *)buf, "\xEF\xBF\xBD") == NULL);

    /* 5b. Offset overlong _GTK_APPLICATION_ID ("x" + 100 repeats -> splits 3-byte char at 255). */
    char offset_gtk[1 + 100 * 3 + 1];
    offset_gtk[0] = 'x';
    memcpy(offset_gtk + 1, long_gtk, sizeof(long_gtk));
    mock_reset();
    g_mock.win_gtk_app_id = offset_gtk;
    len = 0u;
    CHECK(dracua_linux_list_windows_json(0u, buf, sizeof(buf) - 1u, &len) == DRACUA_LINUX_OK);
    buf[len] = '\0';
    CHECK(mock_is_valid_utf8(buf, (size_t)len) == 1);
    CHECK(strstr((const char *)buf, "\xEF\xBF\xBD") == NULL);
    {
        const char *bp = strstr((const char *)buf, "\"bundle_id\":\"");
        CHECK(bp != NULL);
        if (bp != NULL) {
            bp += 13;
            const char *be = strchr(bp, '"');
            CHECK(be != NULL);
            if (be != NULL) {
                size_t blen = (size_t)(be - bp);
                CHECK(blen == 1u + 84u * 3u);
                CHECK(blen <= 255u);
            }
        }
    }

    /* 6. Direct dracua_sb_append_json_str test with invalid raw bytes -> valid UTF-8 with U+FFFD. */
    dracua_strbuf_t sb;
    memset(&sb, 0, sizeof(sb));
    const char raw_bad[] = {'o', 'k', (char)0xFFu, (char)0xC0u, (char)0xAFu, (char)0xE6u,
                            (char)0x97u, (char)0xA5u, (char)0xEDu, (char)0xA0u, (char)0x80u};
    dracua_sb_append_json_str(&sb, raw_bad, sizeof(raw_bad));
    CHECK(sb.oom == 0 && sb.data != NULL);
    if (sb.data != NULL) {
        CHECK(mock_is_valid_utf8((const uint8_t *)sb.data, sb.len) == 1);
        CHECK(strstr(sb.data, "\xEF\xBF\xBD") != NULL);
        CHECK(strstr(sb.data, "\xe6\x97\xa5") != NULL);
    }
    dracua_sb_free(&sb);
}

typedef struct concurrent_start_arg {
    int32_t rc;
    uint64_t count;
} concurrent_start_arg_t;

static void *concurrent_human_events_worker(void *arg) {
    concurrent_start_arg_t *a = (concurrent_start_arg_t *)arg;
    a->count = 99u;
    a->rc = dracua_linux_human_events(0u, &a->count);
    return NULL;
}

static void test_193_r1_monitor_lifecycle_hardening(void) {
    /* 7. XIQueryDevice returning NULL during monitor startup must fail closed. */
    mock_reset();
    g_mock.xi_query_device_null = 1;
    uint64_t count = 99u;
    CHECK(dracua_linux_human_events(0u, &count) == DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(count == 0u);
    pthread_mutex_lock(&g_state_mu);
    int32_t active_after_null = g_human_monitor_active;
    pthread_mutex_unlock(&g_state_mu);
    CHECK(active_after_null == 0);

    /* 7b. Runtime XI_HierarchyChanged with XIQueryDevice == NULL preserves existing xtest_ids. */
    mock_reset();
    g_mock.xi_xtest_slave_id = 4;
    CHECK(dracua_linux_human_events(0u, &count) == DRACUA_LINUX_OK);
    CHECK(count == 0u);
    g_mock.xi_query_device_null = 1;
    mock_enqueue_xi_event(DRACUA_XI_HIERARCHY_CHANGED, 0, 0);
    mock_enqueue_xi_event(DRACUA_XI_RAW_KEY_PRESS, 4, 4);
    mock_wait_xi_drained();
    CHECK(dracua_linux_human_events(0u, &count) == DRACUA_LINUX_OK);
    CHECK(count == 0u);
    dracua_stop_human_monitor();

    /* 9 (Follow-up #5). Monitor exit on POLLHUP allows clean restart on next call. */
    mock_reset();
    CHECK(dracua_linux_human_events(0u, &count) == DRACUA_LINUX_OK);
    CHECK(count == 0u);
    if (g_mock.xi_pipe[1] >= 0) {
        close(g_mock.xi_pipe[1]);
        g_mock.xi_pipe[1] = -1;
    }
    int32_t still_active = 1;
    for (int i = 0; i < 200; i++) {
        pthread_mutex_lock(&g_state_mu);
        still_active = g_human_monitor_active;
        pthread_mutex_unlock(&g_state_mu);
        if (!still_active) {
            break;
        }
        struct timespec ts = {0, 5 * 1000000l};
        nanosleep(&ts, NULL);
    }
    CHECK(still_active == 0);
    if (g_mock.xi_pipe[0] >= 0) {
        close(g_mock.xi_pipe[0]);
        g_mock.xi_pipe[0] = -1;
    }
    /* Next call must join the exited thread, recreate pipes, and restart cleanly. */
    CHECK(dracua_linux_human_events(0u, &count) == DRACUA_LINUX_OK);
    mock_enqueue_xi_event(DRACUA_XI_RAW_KEY_PRESS, 3, 9);
    mock_wait_xi_drained();
    CHECK(dracua_linux_human_events(0u, &count) == DRACUA_LINUX_OK);
    CHECK(count == 1u);
    dracua_stop_human_monitor();

    /* 8 (Follow-up #4). Concurrent failed monitor startup: no double-join, no hang, clean ASan. */
    mock_reset();
    g_mock.xi_select_fail = 1;
    g_mock.xi_select_delay_ms = 20;
    pthread_t t1, t2;
    concurrent_start_arg_t a1 = {0, 0u};
    concurrent_start_arg_t a2 = {0, 0u};
    CHECK(pthread_create(&t1, NULL, concurrent_human_events_worker, &a1) == 0);
    CHECK(pthread_create(&t2, NULL, concurrent_human_events_worker, &a2) == 0);
    pthread_join(t1, NULL);
    pthread_join(t2, NULL);
    CHECK(a1.rc == DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(a2.rc == DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);
    CHECK(a1.count == 0u && a2.count == 0u);
    pthread_mutex_lock(&g_state_mu);
    int32_t active_after_race = g_human_monitor_active;
    pthread_mutex_unlock(&g_state_mu);
    CHECK(active_after_race == 0);
    pthread_mutex_lock(&g_mon.mu);
    CHECK(g_mon.thread_running == 0);
    CHECK(g_mon.wake_pipe[0] == -1 && g_mon.wake_pipe[1] == -1);
    pthread_mutex_unlock(&g_mon.mu);
}

static uint64_t mock_find_element_id_by_role(const char *json, const char *role_str) {
    char needle[64];
    snprintf(needle, sizeof(needle), "\"role\":\"%s\"", role_str);
    const char *hit = strstr(json, needle);
    if (hit == NULL) {
        return 0u;
    }
    const char *eid = hit;
    while (eid > json && strncmp(eid, "\"element_id\":", 13u) != 0) {
        eid--;
    }
    if (strncmp(eid, "\"element_id\":", 13u) != 0) {
        return 0u;
    }
    return (uint64_t)strtoull(eid + 13u, NULL, 10);
}

static void test_194_atspi_cache_bfs_redaction_and_perform(void) {
    /* 1. Cache.GetItems a(so) path + Wayland frame listing + password/descendant redaction. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.atspi_mode = 1;
    g_mock.atspi_toolkit = "gtk4";

    uint8_t wbuf[2048];
    uint64_t wlen = 0u;
    CHECK(dracua_linux_list_windows_json(0u, wbuf, sizeof(wbuf), &wlen) == DRACUA_LINUX_OK);
    wbuf[wlen] = '\0';
    CHECK(mock_is_valid_utf8(wbuf, (size_t)wlen) == 1);
    CHECK(strstr((const char *)wbuf, "\"bundle_id\":\"org.example.App\"") != NULL);
    CHECK(strstr((const char *)wbuf, "\"title\":\"Demo Window\"") != NULL);
    CHECK(strstr((const char *)wbuf, "\"toolkit\":\"gtk4\"") != NULL);
    const char *wid_p = strstr((const char *)wbuf, "\"window_id\":");
    CHECK(wid_p != NULL);
    uint64_t wid = wid_p ? (uint64_t)strtoull(wid_p + 12u, NULL, 10) : 0u;
    CHECK(wid != 0u);

    dracua_linux_ax_req_t req = {
        .pid = 4242, .node_budget = 400u, .depth_budget = 32u, .time_budget_ms = 500u,
        .window_id = wid
    };
    dracua_linux_ax_stats_t stats;
    uint8_t jbuf[8192];
    CHECK(dracua_linux_ax_snapshot_json(&req, &stats, jbuf, sizeof(jbuf)) == DRACUA_LINUX_OK);
    jbuf[stats.bytes_written] = '\0';
    CHECK(mock_is_valid_utf8(jbuf, (size_t)stats.bytes_written) == 1);
    CHECK(stats.nodes_visited == 5u);
    CHECK(g_mock.atspi_cache_calls == 1);
    /* Zero GetText calls on password or descendant; normal entry text IS read (STATE_SENSITIVE != secret). */
    CHECK(g_mock.atspi_text_calls_on_secret == 0);
    CHECK(g_mock.atspi_text_calls_on_normal == 1);
    CHECK(strstr((const char *)jbuf, "TOP-SECRET-SENTINEL") == NULL);
    CHECK(strstr((const char *)jbuf, "\"value\":\"[redacted]\",\"value_redacted\":true") != NULL);
    CHECK(strstr((const char *)jbuf, "\"value\":\"hello-notes\"") != NULL);
    CHECK(strstr((const char *)jbuf, "secret-desc") == NULL);
    CHECK(strstr((const char *)jbuf, "child-desc") == NULL);

    /* Action.DoAction & EditableText.SetTextContents succeed with live revalidation. */
    uint64_t btn_id = mock_find_element_id_by_role((const char *)jbuf, "push_button");
    uint64_t entry_id = mock_find_element_id_by_role((const char *)jbuf, "entry");
    CHECK(btn_id != 0u && entry_id != 0u);
    int32_t ax_err = 0;
    CHECK(dracua_linux_ax_perform(4242, wid, (const uint8_t *)"press", 5u, NULL, 0u, btn_id,
                                  &ax_err) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_do_action_calls == 1 && g_mock.atspi_last_do_action_idx == 0);
    CHECK(dracua_linux_ax_perform(4242, wid, (const uint8_t *)"set_value", 9u,
                                  (const uint8_t *)"updated", 7u, entry_id,
                                  &ax_err) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_set_text_calls == 1 &&
          strcmp(g_mock.atspi_last_text_value, "updated") == 0);

    /* Live role drift retires the element and returns DRACUA_LINUX_ERR_ELEMENT_STALE (-13). */
    g_mock.atspi_live_role_override = 29u; /* drifted to label */
    CHECK(dracua_linux_ax_perform(4242, wid, (const uint8_t *)"press", 5u, NULL, 0u, btn_id,
                                  &ax_err) == DRACUA_LINUX_ERR_ELEMENT_STALE);
    g_mock.atspi_live_role_override = 0u;
    CHECK(dracua_linux_ax_perform(4242, wid, (const uint8_t *)"press", 5u, NULL, 0u, btn_id,
                                  &ax_err) == DRACUA_LINUX_ERR_ELEMENT_STALE);

    /* Live parent drift also retires and returns -13. */
    g_mock.atspi_live_parent_override = "/org/a11y/atspi/accessible/other";
    CHECK(dracua_linux_ax_perform(4242, wid, (const uint8_t *)"set_value", 9u,
                                  (const uint8_t *)"nope", 4u, entry_id,
                                  &ax_err) == DRACUA_LINUX_ERR_ELEMENT_STALE);
    CHECK(g_mock.dbus_live_messages == 0);

    /* 2. Older ii-layout Cache.GetItems works identically. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 3;
    g_mock.atspi_toolkit = "gtk3";
    g_mock.root_x = 10;
    g_mock.root_y = 20;
    g_mock.attr_w = 320;
    g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    req.window_id = g_mock.target_win;
    CHECK(dracua_linux_ax_snapshot_json(&req, &stats, jbuf, sizeof(jbuf)) == DRACUA_LINUX_OK);
    jbuf[stats.bytes_written] = '\0';
    CHECK(mock_is_valid_utf8(jbuf, (size_t)stats.bytes_written) == 1);
    CHECK(stats.nodes_visited == 5u);
    CHECK(g_mock.atspi_text_calls_on_secret == 0);
    CHECK(strstr((const char *)jbuf, "TOP-SECRET-SENTINEL") == NULL);
    CHECK(g_mock.dbus_live_messages == 0);

    /* 3. Chunked BFS fallback when Cache.GetItems fails. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 2;
    g_mock.atspi_toolkit = "gtk3";
    g_mock.root_x = 10;
    g_mock.root_y = 20;
    g_mock.attr_w = 320;
    g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    req.window_id = g_mock.target_win;
    CHECK(dracua_linux_ax_snapshot_json(&req, &stats, jbuf, sizeof(jbuf)) == DRACUA_LINUX_OK);
    jbuf[stats.bytes_written] = '\0';
    CHECK(mock_is_valid_utf8(jbuf, (size_t)stats.bytes_written) == 1);
    CHECK(stats.nodes_visited == 5u);
    CHECK(g_mock.atspi_text_calls_on_secret == 0);
    CHECK(strstr((const char *)jbuf, "TOP-SECRET-SENTINEL") == NULL);
    CHECK(strstr((const char *)jbuf, "\"value\":\"hello-notes\"") != NULL);
    CHECK(g_mock.dbus_live_messages == 0);

    /* 4. Chromium/Electron skips Cache.GetItems entirely. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 1;
    g_mock.atspi_toolkit = "chromium";
    g_mock.root_x = 10;
    g_mock.root_y = 20;
    g_mock.attr_w = 320;
    g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    req.window_id = g_mock.target_win;
    CHECK(dracua_linux_ax_snapshot_json(&req, &stats, jbuf, sizeof(jbuf)) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_cache_calls == 0);
    CHECK(stats.nodes_visited == 5u);
    CHECK(g_mock.dbus_live_messages == 0);
}

static void test_194_r1_b1_gnome_atspi_constants(void) {
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.atspi_mode = 1;
    g_mock.atspi_scenario = 1;

    /* Wayland listing recognizes both ATSPI_ROLE_FRAME (23) and ATSPI_ROLE_WINDOW (69). */
    uint8_t wbuf[4096];
    uint64_t wlen = 0u;
    CHECK(dracua_linux_list_windows_json(0u, wbuf, sizeof(wbuf) - 1u, &wlen) == DRACUA_LINUX_OK);
    wbuf[wlen] = '\0';
    CHECK(strstr((const char *)wbuf, "\"title\":\"Main Frame\"") != NULL);
    CHECK(strstr((const char *)wbuf, "\"title\":\"Aux Window\"") != NULL);

    const char *wid_p = strstr((const char *)wbuf, "\"window_id\":");
    CHECK(wid_p != NULL);
    uint64_t wid = wid_p ? (uint64_t)strtoull(wid_p + 12u, NULL, 10) : 0u;
    CHECK(wid != 0u);

    dracua_linux_ax_req_t req = {
        .pid = 4242, .node_budget = 64u, .depth_budget = 8u, .time_budget_ms = 500u,
        .window_id = wid
    };
    dracua_linux_ax_stats_t st;
    uint8_t jbuf[8192];
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';
    const char *json = (const char *)jbuf;

    /* Verify exact GNOME roles & states. */
    CHECK(strstr(json, "\"role\":\"frame\",\"title\":\"Main Frame\",\"enabled\":true") != NULL);
    CHECK(strstr(json, "\"role\":\"entry\",\"title\":\"B1Entry\",\"enabled\":true,\"focused\":true") != NULL);
    CHECK(strstr(json, "\"role\":\"text\",\"title\":\"B1Text\",\"enabled\":true,\"selected\":true") != NULL);
    CHECK(strstr(json, "\"role\":\"link\",\"title\":\"B1Link\",\"enabled\":true,\"expanded\":true") != NULL);
    CHECK(strstr(json, "\"role\":\"check_box\",\"title\":\"B1Indet\",\"enabled\":true,\"checked\":\"mixed\"") != NULL);
    CHECK(strstr(json, "\"role\":\"toggle_button\",\"title\":\"B1Toggle\",\"enabled\":true,\"checked\":\"unchecked\"") != NULL);
    /* TOOL_BAR (63) with EDITABLE (1<<7) and SELECTABLE (1<<22):
       must NOT emit enabled:true, selected:true, or checked:unchecked. */
    const char *tb = strstr(json, "\"title\":\"B1ToolBar\"");
    CHECK(tb != NULL);
    CHECK(strstr(json, "\"role\":\"tool_bar\",\"title\":\"B1ToolBar\",\"enabled\":false") != NULL);
    if (tb != NULL) {
        const char *tb_end = strchr(tb, '}');
        CHECK(tb_end != NULL);
        if (tb_end != NULL) {
            size_t tblen = (size_t)(tb_end - tb);
            char slice[512];
            if (tblen >= sizeof(slice)) tblen = sizeof(slice) - 1u;
            memcpy(slice, tb, tblen);
            slice[tblen] = '\0';
            CHECK(strstr(slice, "\"enabled\":true") == NULL);
            CHECK(strstr(slice, "\"selected\":true") == NULL);
            CHECK(strstr(slice, "\"checked\":") == NULL);
        }
    }
    CHECK(g_mock.dbus_live_messages == 0);
}

static void test_194_r1_b2_multi_window_matching(void) {
    /* 1. Two-window X11 app: Window B ("Compose") returns Window B, never Window A ("Inbox"). */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 2;
    g_mock.atspi_scenario = 2;
    g_mock.atspi_b2_subcase = 0;
    g_mock.x11_win_count = 3;
    g_mock.x11_wins[0].win = 0x3001ul; g_mock.x11_wins[0].pid = 4242;
    g_mock.x11_wins[0].x = 10; g_mock.x11_wins[0].y = 20; g_mock.x11_wins[0].w = 400; g_mock.x11_wins[0].h = 300;
    g_mock.x11_wins[0].title = "Inbox";
    g_mock.x11_wins[1].win = 0x3002ul; g_mock.x11_wins[1].pid = 4242;
    g_mock.x11_wins[1].x = 500; g_mock.x11_wins[1].y = 40; g_mock.x11_wins[1].w = 350; g_mock.x11_wins[1].h = 250;
    g_mock.x11_wins[1].title = "Compose";
    g_mock.x11_wins[2].win = 0x3003ul; g_mock.x11_wins[2].pid = 4242;
    g_mock.x11_wins[2].x = 900; g_mock.x11_wins[2].y = 900; g_mock.x11_wins[2].w = 200; g_mock.x11_wins[2].h = 200;
    g_mock.x11_wins[2].title = "Settings";

    dracua_linux_ax_req_t req = {
        .pid = 4242, .node_budget = 64u, .depth_budget = 8u, .time_budget_ms = 500u,
        .window_id = 0x3002ul
    };
    dracua_linux_ax_stats_t st;
    uint8_t jbuf[4096];
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';
    CHECK(strstr((const char *)jbuf, "\"title\":\"Compose\"") != NULL);
    CHECK(strstr((const char *)jbuf, "\"title\":\"Send Draft\"") != NULL);
    CHECK(strstr((const char *)jbuf, "\"title\":\"Inbox\"") == NULL);
    CHECK(strstr((const char *)jbuf, "\"title\":\"Inbox Item\"") == NULL);

    /* 2. Unmatched Window C fails closed (never falls back to kids[0]). */
    req.window_id = 0x3003ul;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) ==
          DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);

    /* 3. Ambiguous two-window app (both "Shared" at identical rect) fails closed. */
    g_mock.atspi_b2_subcase = 1;
    g_mock.x11_wins[0].title = "Shared";
    req.window_id = 0x3001ul;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) ==
          DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);

    /* 4. Single-child contradiction (kc==1 "Inbox" vs X11 "Settings" at different rect) fails closed. */
    g_mock.atspi_b2_subcase = 2;
    req.window_id = 0x3003ul;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) ==
          DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);

    /* 5. Unknown Wayland window_id fails closed (never falls back to kids[0]). */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.atspi_mode = 2;
    g_mock.atspi_scenario = 2;
    g_mock.atspi_b2_subcase = 0;
    req.window_id = 0xDEADBEEFul;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) ==
          DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
    CHECK(g_mock.dbus_live_messages == 0);
}

static void test_194_r1_b3_id_table_lru_eviction(void) {
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 1;
    g_mock.atspi_scenario = 3;
    g_mock.atspi_b3_count = 99; /* 1 frame + 99 buttons = 100 distinct nodes per snapshot */
    g_mock.root_x = 10;
    g_mock.root_y = 20;
    g_mock.attr_w = 320;
    g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "B3 Frame";

    uint8_t *jbuf = (uint8_t *)malloc(65536u);
    CHECK(jbuf != NULL);
    uint64_t prev_max_eid = 0u;
    uint64_t first_btn_eid = 0u;
    uint64_t last_btn_eid = 0u;
    uint64_t total_nodes = 0u;

    /* 45 snapshots * 100 distinct elements = 4,500 > 4,096 capacity. */
    for (int b = 0; b < 45; b++) {
        g_mock.atspi_b3_batch = b;
        dracua_linux_ax_req_t req = {
            .pid = 4242, .node_budget = 200u, .depth_budget = 8u, .time_budget_ms = 2000u,
            .window_id = g_mock.target_win
        };
        dracua_linux_ax_stats_t st;
        int32_t rc = dracua_linux_ax_snapshot_json(&req, &st, jbuf, 65535u);
        CHECK(rc == DRACUA_LINUX_OK);
        CHECK(st.nodes_visited == 100u);
        CHECK(st.truncated == 0u);
        jbuf[st.bytes_written] = '\0';

        const char *p = (const char *)jbuf;
        int seen_in_batch = 0;
        while ((p = strstr(p, "\"element_id\":")) != NULL) {
            uint64_t eid = (uint64_t)strtoull(p + 13u, NULL, 10);
            CHECK(eid > prev_max_eid && eid <= DRACUA_LINUX_JSON_SAFE_MASK);
            if (b == 0 && seen_in_batch == 1) {
                first_btn_eid = eid;
            }
            if (b == 44 && seen_in_batch == 99) {
                last_btn_eid = eid;
            }
            prev_max_eid = eid;
            seen_in_batch++;
            total_nodes++;
            p += 13;
        }
        CHECK(seen_in_batch == 100);
    }
    CHECK(total_nodes == 4500u);
    CHECK(first_btn_eid != 0u && last_btn_eid > first_btn_eid);

    /* Evicted oldest element MUST fail ax_perform with DRACUA_LINUX_ERR_ELEMENT_STALE (-13). */
    int32_t ax_err = 0;
    CHECK(dracua_linux_ax_perform(4242, g_mock.target_win, (const uint8_t *)"press", 5u, NULL, 0u,
                                  first_btn_eid, &ax_err) == DRACUA_LINUX_ERR_ELEMENT_STALE);

    /* Most recent element MUST still succeed. */
    CHECK(dracua_linux_ax_perform(4242, g_mock.target_win, (const uint8_t *)"press", 5u, NULL, 0u,
                                  last_btn_eid, &ax_err) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_do_action_calls == 1);
    free(jbuf);
    CHECK(g_mock.dbus_live_messages == 0);
}

static void test_194_r1_b4_fail_closed_redaction_on_dbus_error(void) {
    /* (a) GetRole D-Bus failure on live-walk node -> skip GetText, emit redacted, never leak secret. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 2;
    g_mock.atspi_scenario = 4;
    g_mock.atspi_b4_fail_role = 1;
    g_mock.root_x = 10;
    g_mock.root_y = 20;
    g_mock.attr_w = 320;
    g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";

    dracua_linux_ax_req_t req = {
        .pid = 4242, .node_budget = 64u, .depth_budget = 8u, .time_budget_ms = 500u,
        .window_id = g_mock.target_win
    };
    dracua_linux_ax_stats_t st;
    uint8_t jbuf[4096];
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';
    CHECK(g_mock.atspi_b4_text_calls == 0);
    CHECK(strstr((const char *)jbuf, "secret-pw-123") == NULL);
    CHECK(strstr((const char *)jbuf, "\"value\":\"[redacted]\",\"value_redacted\":true") != NULL);

    /* (b) GetAttributes D-Bus failure on live-walk node -> skip GetText, emit redacted, never leak secret. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 2;
    g_mock.atspi_scenario = 4;
    g_mock.atspi_b4_fail_attrs = 1;
    g_mock.root_x = 10;
    g_mock.root_y = 20;
    g_mock.attr_w = 320;
    g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";

    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';
    CHECK(g_mock.atspi_b4_text_calls == 0);
    CHECK(strstr((const char *)jbuf, "secret-pw-123") == NULL);
    CHECK(strstr((const char *)jbuf, "\"value\":\"[redacted]\",\"value_redacted\":true") != NULL);
    CHECK(g_mock.dbus_live_messages == 0);
}

static void test_194_r1_b5_honest_truncation_and_pending(void) {
    dracua_linux_ax_stats_t st;
    uint8_t *big = (uint8_t *)malloc(1024u * 1024u);
    CHECK(big != NULL);

    /* (a) Failed GetChildren D-Bus call marks truncated=1, nodes_pending>=1, reason!=0. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 2;
    g_mock.atspi_scenario = 5;
    g_mock.atspi_b5_subcase = 1;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    dracua_linux_ax_req_t req = {
        .pid = 4242, .node_budget = 400u, .depth_budget = 8u, .time_budget_ms = 2000u,
        .window_id = g_mock.target_win
    };
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    CHECK(st.truncated == 1u);
    CHECK(st.nodes_pending >= 1u);
    CHECK(st.truncation_reason != DRACUA_LINUX_TRUNCATED_NONE);

    /* (b1) Live BFS > 256 children (270) marks truncated=1 and counts 14 omitted children. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 2;
    g_mock.atspi_scenario = 5;
    g_mock.atspi_b5_subcase = 2;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    CHECK(st.truncated == 1u);
    CHECK(st.nodes_pending >= 14u);
    CHECK(st.truncation_reason == DRACUA_LINUX_TRUNCATED_NODES);

    /* (b2) a(so) cache > 256 children (270) marks truncated=1 and counts 14 omitted children. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 1;
    g_mock.atspi_scenario = 5;
    g_mock.atspi_b5_subcase = 3;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    CHECK(st.truncated == 1u);
    CHECK(st.nodes_pending >= 14u);
    CHECK(st.truncation_reason == DRACUA_LINUX_TRUNCATED_NODES);

    /* (c) Old ii cache layout with expected_child_count=10 > present=3 marks truncated=1, pending>=7. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 3;
    g_mock.atspi_scenario = 5;
    g_mock.atspi_b5_subcase = 4;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    CHECK(st.truncated == 1u);
    CHECK(st.nodes_pending >= 7u);
    CHECK(st.truncation_reason == DRACUA_LINUX_TRUNCATED_NODES);

    /* (d1) > 4,096 cache items (4,105) marks truncated=1 and counts >= 9 omitted items. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 1;
    g_mock.atspi_scenario = 5;
    g_mock.atspi_b5_subcase = 5;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    CHECK(st.truncated == 1u);
    CHECK(st.nodes_pending >= 9u);
    CHECK(st.truncation_reason == DRACUA_LINUX_TRUNCATED_NODES);

    /* (d2) Queue overflow (qcap=4096, node_budget=5000, 4,339 live BFS nodes) marks truncated=1. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 2;
    g_mock.atspi_scenario = 5;
    g_mock.atspi_b5_subcase = 6;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    req.node_budget = 5000u;
    /* Generous wall-clock budget so TSan instrumentation does not trigger TRUNCATED_TIME before qcap=4096 overflows. */
    req.time_budget_ms = 30000u;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    CHECK(st.truncated == 1u);
    CHECK(st.nodes_pending >= 243u);
    CHECK(st.truncation_reason == DRACUA_LINUX_TRUNCATED_NODES);

    free(big);
    CHECK(g_mock.dbus_live_messages == 0);
}

static void test_194_r2_ii_negative_child_count_live_fallback(void) {
    dracua_linux_ax_stats_t st;
    uint8_t *big = (uint8_t *)malloc(1024u * 1024u);
    CHECK(big != NULL);

    /* 1. Cached ii frame -> tree_table (role 66) with child_count = -1 and 5 live uncached
       tree_item (role 91) rows -> calls live GetChildren, visits 7 nodes, truncated=0, pending=0. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 3;
    g_mock.atspi_scenario = 6;
    g_mock.atspi_r2_subcase = 1;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    dracua_linux_ax_req_t req = {
        .pid = 4242, .node_budget = 400u, .depth_budget = 8u, .time_budget_ms = 2000u,
        .window_id = g_mock.target_win
    };
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    big[st.bytes_written] = '\0';
    CHECK(mock_is_valid_utf8(big, (size_t)st.bytes_written) == 1);
    CHECK(g_mock.atspi_r2_target_get_children_calls == 1);
    CHECK(st.nodes_visited == 7u);
    CHECK(st.truncated == 0u);
    CHECK(st.nodes_pending == 0u);
    CHECK(st.truncation_reason == DRACUA_LINUX_TRUNCATED_NONE);
    CHECK(strstr((const char *)big, "\"role\":\"tree_table\"") != NULL);
    CHECK(strstr((const char *)big, "\"role\":\"tree_item\"") != NULL);

    /* 2. Cached ii node with child_count = -1 whose live GetChildren fails ->
       truncated=1, nodes_pending>=1, reason=DRACUA_LINUX_TRUNCATED_UNRESPONSIVE. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 3;
    g_mock.atspi_scenario = 6;
    g_mock.atspi_r2_subcase = 2;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_r2_target_get_children_calls == 1);
    CHECK(st.nodes_visited == 2u);
    CHECK(st.truncated == 1u);
    CHECK(st.nodes_pending >= 1u);
    CHECK(st.truncation_reason == DRACUA_LINUX_TRUNCATED_UNRESPONSIVE);

    /* 3. Cached ii node with child_count = -1 whose live GetChildren returns 260 (> 256) ->
       truncated=1, nodes_pending>=4, reason=DRACUA_LINUX_TRUNCATED_NODES. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 3;
    g_mock.atspi_scenario = 6;
    g_mock.atspi_r2_subcase = 3;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_r2_target_get_children_calls == 1);
    CHECK(st.nodes_visited == 258u);
    CHECK(st.truncated == 1u);
    CHECK(st.nodes_pending >= 4u);
    CHECK(st.truncation_reason == DRACUA_LINUX_TRUNCATED_NODES);

    /* 4. Cached ii node with child_count = -1 whose live GetChildren returns 0 children ->
       truncated=0, nodes_pending=0. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 3;
    g_mock.atspi_scenario = 6;
    g_mock.atspi_r2_subcase = 4;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_r2_target_get_children_calls == 1);
    CHECK(st.nodes_visited == 2u);
    CHECK(st.truncated == 0u);
    CHECK(st.nodes_pending == 0u);
    CHECK(st.truncation_reason == DRACUA_LINUX_TRUNCATED_NONE);

    /* 5. Cached ii node with child_count = 0 -> must NOT invoke live GetChildren on that node,
       truncated=0, nodes_pending=0. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 3;
    g_mock.atspi_scenario = 6;
    g_mock.atspi_r2_subcase = 5;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_r2_target_get_children_calls == 0);
    CHECK(st.nodes_visited == 2u);
    CHECK(st.truncated == 0u);
    CHECK(st.nodes_pending == 0u);
    CHECK(st.truncation_reason == DRACUA_LINUX_TRUNCATED_NONE);

    /* 6. Control: cached ii node with child_count = 5 and 0 cached children ->
       truncated=1, nodes_pending=5, reason=DRACUA_LINUX_TRUNCATED_NODES. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 3;
    g_mock.atspi_scenario = 6;
    g_mock.atspi_r2_subcase = 6;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "Demo Window";
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, big, 1024u * 1024u - 1u) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_r2_target_get_children_calls == 0);
    CHECK(st.nodes_visited == 2u);
    CHECK(st.truncated == 1u);
    CHECK(st.nodes_pending == 5u);
    CHECK(st.truncation_reason == DRACUA_LINUX_TRUNCATED_NODES);

    free(big);
    CHECK(g_mock.dbus_live_messages == 0);
}

static void test_194_capture_x11_xshm_fallback_and_pipewire(void) {
    /* 1. X11 XComposite + XShm path. */
    mock_reset();
    g_mock.have_x11 = 1;
    g_mock.have_xext = 1;
    g_mock.have_xcomp = 1;
    g_mock.env_display = ":99";
    g_mock.env_xvfb = "1";
    g_mock.target_win = 0x101ul;
    g_mock.attr_w = 32;
    g_mock.attr_h = 24;

    dracua_linux_capture_t meta;
    uint8_t jbuf[65536];
    CHECK(dracua_linux_capture_window_jpeg(0x101ul, 16u, 80u, 2000u, &meta, jbuf, sizeof(jbuf)) ==
          DRACUA_LINUX_OK);
    CHECK(g_mock.x11_xcomp_redirect_calls == 1 && g_mock.x11_xcomp_unredirect_calls == 1);
    CHECK(g_mock.x11_xshm_calls == 1 && g_mock.x11_xgetimage_calls == 0);
    CHECK(g_mock.x11_destroy_image_calls == 1);
    CHECK(meta.original_width == 32u && meta.original_height == 24u);
    CHECK(meta.width == 16u && meta.height == 12u);
    CHECK(meta.pixel_to_logical_x == 2.0 && meta.pixel_to_logical_y == 2.0);
    CHECK(jbuf[0] == 0xFFu && jbuf[1] == 0xD8u);
    CHECK(jbuf[meta.bytes_written - 2u] == 0xFFu && jbuf[meta.bytes_written - 1u] == 0xD9u);

    /* 2. Bare Xvfb fallback to XGetImage when XShm/XComposite fail. */
    g_mock.x11_fail_xshm = 1;
    g_mock.x11_fail_xcomp = 1;
    g_mock.x11_xshm_calls = 0;
    g_mock.x11_xgetimage_calls = 0;
    g_mock.x11_destroy_image_calls = 0;
    CHECK(dracua_linux_capture_window_jpeg(0x101ul, 1280u, 80u, 2000u, &meta, jbuf, sizeof(jbuf)) ==
          DRACUA_LINUX_OK);
    CHECK(g_mock.x11_xgetimage_calls == 1 && g_mock.x11_destroy_image_calls == 1);
    CHECK(meta.width == 32u && meta.height == 24u);
    CHECK(meta.pixel_to_logical_x == 1.0 && meta.pixel_to_logical_y == 1.0);

    /* 3. Production Wayland capture (grab_memfd_frame == NULL) fails closed with -8. */
    mock_reset();
    g_mock.have_pw = 1;
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    dracua_ensure_runtime_init();
    uint64_t ph = 0u;
    dracua_linux_restore_meta_t rm;
    memset(&rm, 0, sizeof(rm));
    CHECK(dracua_linux_portal_lifecycle_activate(&g_portal_lc, 0, 1, 0, &rm, &ph) ==
          DRACUA_LINUX_OK);
    CHECK(g_pw.grab_memfd_frame == NULL);
    CHECK(dracua_linux_capture_window_jpeg(1u, 1280u, 80u, 2000u, &meta, jbuf, sizeof(jbuf)) ==
          DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE);

    /* 3b. Mock PipeWire MemFd capture decoder/encoder path (with active portal grant). */
    g_pw.grab_memfd_frame = mock_pw_grab_frame;
#if !(defined(__linux__) && defined(F_GET_SEALS) && defined(F_SEAL_SHRINK))
    g_pw.get_memfd_seals = mock_pw_get_seals;
#endif
    g_mock.pw_grab_mode = 1; /* MemFd BGRx */
    CHECK(dracua_linux_capture_window_jpeg(1u, 1280u, 80u, 2000u, &meta, jbuf, sizeof(jbuf)) ==
          DRACUA_LINUX_OK);
    CHECK(meta.width == 16u && meta.height == 16u);
    CHECK(jbuf[0] == 0xFFu && jbuf[1] == 0xD8u);

    /* 4. DMA-BUF-only stream refuses honestly with DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE (-8). */
    g_mock.pw_grab_mode = 2;
    CHECK(dracua_linux_capture_window_jpeg(1u, 1280u, 80u, 2000u, &meta, jbuf, sizeof(jbuf)) ==
          DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE);

    /* 5. Timeout surfaces honestly as DRACUA_LINUX_ERR_CAPTURE_TIMEOUT (-9). */
    g_mock.pw_grab_mode = 3;
    CHECK(dracua_linux_capture_window_jpeg(1u, 1280u, 80u, 100u, &meta, jbuf, sizeof(jbuf)) ==
          DRACUA_LINUX_ERR_CAPTURE_TIMEOUT);
}

static void test_195_portal_handshake_vault_wlroots_and_eis(void) {
    char state_tmpl[] = "/tmp/dracua-state-XXXXXX";
    char *state_dir = mkdtemp(state_tmpl);
    CHECK(state_dir != NULL);
    if (state_dir == NULL) {
        return;
    }

    /* 1. Full Wayland portal handshake, Request.Response match before CreateSession, 0700/0600 vault, and EIS. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.have_ei = 1;
    g_mock.dbus_own_portal_desktop = 1;
    g_mock.dbus_ver_remote_desktop = 2u;
    g_mock.dbus_ver_screencast = 5u;
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.env_xdg_state = state_dir;
    g_mock.portal_mode = 1;
    g_mock.portal_reply_token = "opaque-test-restore-tok-99";
    dracua_ensure_runtime_init();
    g_pw.ei_attach_fd = mock_ei_attach_fd;
    g_pw.ei_poll_event = mock_ei_poll_event;
    g_pw.ei_send_event = mock_ei_send_event;
    g_pw.ei_close = mock_ei_close;

    /* Doctor probe must NEVER invoke CreateSession or Start. */
    dracua_linux_doctor_t doc;
    uint8_t fbuf[512];
    uint64_t flen = 0u;
    CHECK(dracua_linux_doctor_probe(&doc, fbuf, sizeof(fbuf) - 1u, &flen) == DRACUA_LINUX_OK);
    fbuf[flen] = '\0';
    CHECK(g_mock.portal_create_calls == 0 && g_mock.portal_start_calls == 0);
    CHECK(strstr((const char *)fbuf, "opaque-test-restore-tok-99") == NULL);

    uint64_t ph = 0u;
    dracua_linux_portal_state_t pstate;
    CHECK(dracua_linux_portal_open(DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP |
                                       DRACUA_LINUX_PORTAL_WANT_SCREENCAST,
                                   2u, 5000u, &ph, &pstate) == DRACUA_LINUX_OK);
    CHECK(ph != 0u);
    CHECK(g_mock.portal_match_before_create == 1);
    CHECK(g_mock.portal_create_calls == 1 && g_mock.portal_start_calls == 1);
    CHECK(g_mock.ei_attach_calls == 1);
    CHECK(pstate.portal_grant_state == DRACUA_LINUX_PORTAL_GRANTED);
    CHECK(pstate.remote_desktop_active == 1 && pstate.screencast_active == 1);
    CHECK(pstate.eis_connected == 1 && pstate.has_restore_token == 1);
    CHECK(g_mock.dbus_live_messages == 0);

    /* Verify vault directory is 0700 and token file is 0600. */
    char vdir[512];
    char vfile[576];
    snprintf(vdir, sizeof(vdir), "%s/dracua", state_dir);
    snprintf(vfile, sizeof(vfile), "%s/dracua/portal_restore.token", state_dir);
    struct stat st_dir, st_file;
    CHECK(stat(vdir, &st_dir) == 0 && (st_dir.st_mode & 0777) == 0700);
    CHECK(stat(vfile, &st_file) == 0 && (st_file.st_mode & 0777) == 0600);

    /* Foreground EIS send succeeds, then DEVICE_PAUSED -> user interference (-16) & counter bump. */
    dracua_linux_event_t ev = {
        .pid = 4242, .kind = DRACUA_LINUX_EVENT_MOUSE_CLICK, .window_id = 1u,
        .local_x = 10.0, .local_y = 20.0, .button = 0u, .click_count = 1u,
        .modifiers = 0u, .flags = 0u,
    };
    uint64_t h0 = 99u;
    CHECK(dracua_linux_human_events(0u, &h0) == DRACUA_LINUX_OK && h0 == 0u);
    CHECK(dracua_linux_foreground_event(&ev, NULL, 0u) == DRACUA_LINUX_OK);
    CHECK(g_mock.ei_send_calls == 1);

    g_mock.ei_next_event = DRACUA_EI_EVENT_DEVICE_PAUSED;
    CHECK(dracua_linux_foreground_event(&ev, NULL, 0u) == DRACUA_LINUX_ERR_USER_INTERFERENCE);
    uint64_t h1 = 0u;
    CHECK(dracua_linux_human_events(0u, &h1) == DRACUA_LINUX_OK && h1 >= 1u);

    /* EIS DISCONNECT closes EIS, revokes portal session, and returns -40. */
    g_mock.ei_next_event = DRACUA_EI_EVENT_DISCONNECT;
    CHECK(dracua_linux_foreground_event(&ev, NULL, 0u) == DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED);
    CHECK(g_mock.ei_close_calls == 1);
    CHECK(dracua_linux_portal_query(&pstate) == DRACUA_LINUX_OK);
    CHECK(pstate.eis_connected == 0 && pstate.portal_grant_state == DRACUA_LINUX_PORTAL_REQUIRED);

    /* 2. User cancel (response == 1) -> PORTAL_DENIED + -40 + unlink stale token file. */
    g_mock.portal_mode = 2;
    g_mock.portal_pop_step = 0;
    ph = 0u;
    CHECK(dracua_linux_portal_open(DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP |
                                       DRACUA_LINUX_PORTAL_WANT_SCREENCAST,
                                   2u, 5000u, &ph, &pstate) ==
          DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED);
    CHECK(pstate.portal_grant_state == DRACUA_LINUX_PORTAL_DENIED);
    CHECK(stat(vfile, &st_file) != 0); /* stale token deleted */

    /* 3. wlroots ScreenCast-only: RD-only refused with UNSUPPORTED; both -> SC-only granted. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_portal_desktop = 1;
    g_mock.dbus_ver_remote_desktop = 0u;
    g_mock.dbus_ver_screencast = 5u;
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.env_xdg_state = state_dir;
    g_mock.portal_mode = 3;
    CHECK(dracua_linux_portal_open(DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP, 0u, 5000u, &ph,
                                   &pstate) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(dracua_linux_portal_open(DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP |
                                       DRACUA_LINUX_PORTAL_WANT_SCREENCAST,
                                   0u, 5000u, &ph, &pstate) == DRACUA_LINUX_OK);
    CHECK(pstate.remote_desktop_active == 0 && pstate.screencast_active == 1);
    CHECK(dracua_linux_portal_close(ph) == DRACUA_LINUX_OK);

    /* Reject ".." path traversal in XDG_STATE_HOME (never writes token). */
    g_mock.env_xdg_state = "/tmp/../etc";
    g_mock.portal_reply_token = "must-not-write";
    CHECK(dracua_linux_portal_open(DRACUA_LINUX_PORTAL_WANT_SCREENCAST, 2u, 5000u, &ph, &pstate) ==
          DRACUA_LINUX_OK);
    CHECK(pstate.has_restore_token == 0);
    CHECK(dracua_linux_portal_close(ph) == DRACUA_LINUX_OK);

    (void)rmdir(vdir);
    (void)rmdir(state_dir);
}

static void test_195_r1_b3_ei_constants_and_portal_dbus_protocol(void) {
    /* 1. Upstream libei.h enum values: PAUSED == 7, RESUMED == 8; 5/6 are DEVICE_ADDED/REMOVED. */
    CHECK(DRACUA_EI_EVENT_NONE == 0);
    CHECK(DRACUA_EI_EVENT_CONNECT == 1);
    CHECK(DRACUA_EI_EVENT_DISCONNECT == 2);
    CHECK(DRACUA_EI_EVENT_DEVICE_PAUSED == 7);
    CHECK(DRACUA_EI_EVENT_DEVICE_RESUMED == 8);

    char state_tmpl[] = "/tmp/dracua-r1b3-XXXXXX";
    char *state_dir = mkdtemp(state_tmpl);
    CHECK(state_dir != NULL);
    if (state_dir == NULL) {
        return;
    }

    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.have_ei = 1;
    g_mock.dbus_own_portal_desktop = 1;
    g_mock.dbus_ver_remote_desktop = 2u;
    g_mock.dbus_ver_screencast = 5u;
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.env_xdg_state = state_dir;
    g_mock.portal_mode = 1;
    g_mock.portal_reply_token = "r1-b3-restore-99";
    dracua_ensure_runtime_init();
    g_pw.ei_attach_fd = mock_ei_attach_fd;
    g_pw.ei_poll_event = mock_ei_poll_event;
    g_pw.ei_send_event = mock_ei_send_event;
    g_pw.ei_close = mock_ei_close;

    uint64_t ph = 0u;
    dracua_linux_portal_state_t pstate;
    CHECK(dracua_linux_portal_open(DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP |
                                       DRACUA_LINUX_PORTAL_WANT_SCREENCAST,
                                   2u, 5000u, &ph, &pstate) == DRACUA_LINUX_OK);

    /* 2. Portal D-Bus marshaling: session_handle_token, Start parent_window, ConnectToEIS (o, a{sv}). */
    CHECK(g_mock.portal_create_has_handle_token == 1);
    CHECK(g_mock.portal_create_has_session_handle_token == 1);
    CHECK(g_mock.portal_start_has_parent_window == 1);
    CHECK(g_mock.portal_eis_has_session_and_opts == 1);

    /* 3. Portal D-Bus connection stays open after portal_open succeeds! */
    CHECK(g_mock.dbus_live_connections == 1);

    /* 4. Events 5 (DEVICE_ADDED) and 6 (DEVICE_REMOVED) MUST NOT pause EIS or bump human events. */
    dracua_linux_event_t ev = {
        .pid = 4242, .kind = DRACUA_LINUX_EVENT_MOUSE_CLICK, .window_id = 1u,
        .local_x = 12.0, .local_y = 24.0, .button = 0u, .click_count = 1u,
        .modifiers = 0u, .flags = 0u,
    };
    g_mock.ei_next_event = 5;
    CHECK(dracua_linux_foreground_event(&ev, NULL, 0u) == DRACUA_LINUX_OK);
    CHECK(g_mock.ei_send_calls == 1);
    g_mock.ei_next_event = 6;
    CHECK(dracua_linux_foreground_event(&ev, NULL, 0u) == DRACUA_LINUX_OK);
    CHECK(g_mock.ei_send_calls == 2);
    uint64_t h0 = 99u;
    CHECK(dracua_linux_human_events(0u, &h0) == DRACUA_LINUX_OK && h0 == 0u);

    /* Event 7 (DEVICE_PAUSED) triggers user_interference; Event 8 (DEVICE_RESUMED) resumes. */
    g_mock.ei_next_event = 7;
    CHECK(dracua_linux_foreground_event(&ev, NULL, 0u) == DRACUA_LINUX_ERR_USER_INTERFERENCE);
    g_mock.ei_next_event = 8;
    CHECK(dracua_linux_foreground_event(&ev, NULL, 0u) == DRACUA_LINUX_OK);
    CHECK(g_mock.ei_send_calls == 3);

    /* 5. Closing portal closes the D-Bus connection cleanly (zero leaked connections). */
    CHECK(dracua_linux_portal_close(ph) == DRACUA_LINUX_OK);
    CHECK(g_mock.dbus_live_connections == 0);

    /* Re-open and verify DISCONNECT also closes the D-Bus connection cleanly. */
    ph = 0u;
    CHECK(dracua_linux_portal_open(DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP, 0u, 5000u, &ph,
                                   &pstate) == DRACUA_LINUX_OK);
    CHECK(g_mock.dbus_live_connections == 1);
    g_mock.ei_next_event = DRACUA_EI_EVENT_DISCONNECT;
    CHECK(dracua_linux_foreground_event(&ev, NULL, 0u) == DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED);
    CHECK(g_mock.dbus_live_connections == 0);

    /* Re-open and verify dracua_posix_test_reset() closes the D-Bus connection cleanly. */
    ph = 0u;
    CHECK(dracua_linux_portal_open(DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP, 0u, 5000u, &ph,
                                   &pstate) == DRACUA_LINUX_OK);
    CHECK(g_mock.dbus_live_connections == 1);
    dracua_posix_test_reset();
    CHECK(g_mock.dbus_live_connections == 0);

    char vdir[512];
    char vfile[576];
    snprintf(vdir, sizeof(vdir), "%s/dracua", state_dir);
    snprintf(vfile, sizeof(vfile), "%s/dracua/portal_restore.token", state_dir);
    (void)unlink(vfile);
    (void)rmdir(vdir);
    (void)rmdir(state_dir);
}

static void test_309_atspi_password_set_value_and_title_redaction(void) {
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.atspi_mode = 1;
    g_mock.atspi_toolkit = "gtk4";

    uint8_t wbuf[2048];
    uint64_t wlen = 0u;
    CHECK(dracua_linux_list_windows_json(0u, wbuf, sizeof(wbuf), &wlen) == DRACUA_LINUX_OK);
    wbuf[wlen] = '\0';
    const char *wid_p = strstr((const char *)wbuf, "\"window_id\":");
    uint64_t wid = wid_p ? (uint64_t)strtoull(wid_p + 12u, NULL, 10) : 0u;
    CHECK(wid != 0u);

    dracua_linux_ax_req_t req = {
        .pid = 4242, .node_budget = 400u, .depth_budget = 32u, .time_budget_ms = 500u,
        .window_id = wid
    };
    dracua_linux_ax_stats_t st;
    uint8_t jbuf[8192];
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';

    /* Both sensitive password node and sensitive descendant MUST redact titles. */
    CHECK(strstr((const char *)jbuf, "\"title\":\"User Input\"") == NULL);
    CHECK(strstr((const char *)jbuf, "\"title\":\"Child\"") == NULL);
    CHECK(strstr((const char *)jbuf, "\"role\":\"password_text\",\"title\":\"[redacted]\"") != NULL);
    CHECK(strstr((const char *)jbuf, "\"role\":\"text\",\"title\":\"[redacted]\"") != NULL);
    /* Non-sensitive siblings keep their titles intact. */
    CHECK(strstr((const char *)jbuf, "\"title\":\"Save\"") != NULL);
    CHECK(strstr((const char *)jbuf, "\"title\":\"Notes\"") != NULL);

    /* Policy: set_value MUST refuse password nodes and sensitive descendants with UNSUPPORTED. */
    uint64_t pw_id = mock_find_element_id_by_role((const char *)jbuf, "password_text");
    uint64_t pw_child_id = mock_find_element_id_by_role((const char *)jbuf, "text");
    uint64_t entry_id = mock_find_element_id_by_role((const char *)jbuf, "entry");
    CHECK(pw_id != 0u && pw_child_id != 0u && entry_id != 0u);

    int32_t ax_err = 0;
    CHECK(dracua_linux_ax_perform(4242, wid, (const uint8_t *)"set_value", 9u,
                                  (const uint8_t *)"hunter2", 7u, pw_id,
                                  &ax_err) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(g_mock.atspi_set_text_calls == 0);

    CHECK(dracua_linux_ax_perform(4242, wid, (const uint8_t *)"set_value", 9u,
                                  (const uint8_t *)"hunter2", 7u, pw_child_id,
                                  &ax_err) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(g_mock.atspi_set_text_calls == 0);

    /* Non-sensitive entry continues to allow set_value cleanly. */
    CHECK(dracua_linux_ax_perform(4242, wid, (const uint8_t *)"set_value", 9u,
                                  (const uint8_t *)"plain-ok", 8u, entry_id,
                                  &ax_err) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_set_text_calls == 1);
    CHECK(g_mock.dbus_live_messages == 0);
}

static void test_323_portal_second_denial_and_start_timeout(void) {
    char state_tmpl[] = "/tmp/dracua-323-XXXXXX";
    char *state_dir = mkdtemp(state_tmpl);
    CHECK(state_dir != NULL);
    if (state_dir == NULL) {
        return;
    }

    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.have_ei = 1;
    g_mock.dbus_own_portal_desktop = 1;
    g_mock.dbus_ver_remote_desktop = 2u;
    g_mock.dbus_ver_screencast = 5u;
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.env_xdg_state = state_dir;
    g_mock.portal_mode = 1;
    g_mock.portal_reply_token = "valid-restore-token-323";
    dracua_ensure_runtime_init();
    g_pw.ei_attach_fd = mock_ei_attach_fd;
    g_pw.ei_poll_event = mock_ei_poll_event;
    g_pw.ei_send_event = mock_ei_send_event;
    g_pw.ei_close = mock_ei_close;

    uint64_t ph1 = 0u;
    dracua_linux_portal_state_t st;
    CHECK(dracua_linux_portal_open(DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP |
                                       DRACUA_LINUX_PORTAL_WANT_SCREENCAST,
                                   2u, 5000u, &ph1, &st) == DRACUA_LINUX_OK);
    CHECK(ph1 != 0u && st.portal_grant_state == DRACUA_LINUX_PORTAL_GRANTED);

    char vdir[512];
    char vfile[576];
    snprintf(vdir, sizeof(vdir), "%s/dracua", state_dir);
    snprintf(vfile, sizeof(vfile), "%s/dracua/portal_restore.token", state_dir);
    struct stat fst;
    CHECK(stat(vfile, &fst) == 0);

    /* 1. Start timeout (mode 4): must NOT record DENIED and must preserve saved restore token. */
    g_mock.portal_mode = 4;
    g_mock.portal_pop_step = 0;
    uint64_t ph_tmo = 99u;
    dracua_linux_portal_state_t st_tmo;
    CHECK(dracua_linux_portal_open(DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP |
                                       DRACUA_LINUX_PORTAL_WANT_SCREENCAST,
                                   2u, 20u, &ph_tmo, &st_tmo) ==
          DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED);
    CHECK(ph_tmo == 0u);
    CHECK(st_tmo.portal_grant_state != DRACUA_LINUX_PORTAL_DENIED);
    CHECK(stat(vfile, &fst) == 0); /* valid restore token preserved on timeout */

    /* 2. Second-request denial at CreateSession (mode 5): clears active_handle and active flags. */
    g_mock.portal_mode = 5;
    g_mock.portal_pop_step = 0;
    uint64_t ph2 = 99u;
    dracua_linux_portal_state_t st_den;
    CHECK(dracua_linux_portal_open(DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP |
                                       DRACUA_LINUX_PORTAL_WANT_SCREENCAST,
                                   2u, 5000u, &ph2, &st_den) ==
          DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED);
    CHECK(ph2 == 0u);
    CHECK(st_den.portal_grant_state == DRACUA_LINUX_PORTAL_DENIED);
    CHECK(st_den.remote_desktop_active == 0);
    CHECK(st_den.screencast_active == 0);
    CHECK(st_den.eis_connected == 0);
    CHECK(st_den.has_restore_token == 0);
    CHECK(st_den.persist_mode == 0u);
    CHECK(stat(vfile, &fst) != 0); /* explicit denial deletes restore token */

    dracua_linux_portal_state_t qst;
    CHECK(dracua_linux_portal_query(&qst) == DRACUA_LINUX_OK);
    CHECK(qst.portal_grant_state == DRACUA_LINUX_PORTAL_DENIED);
    CHECK(qst.remote_desktop_active == 0 && qst.screencast_active == 0 && qst.eis_connected == 0);
    CHECK(dracua_linux_portal_close(ph1) == DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(g_mock.dbus_live_connections == 0);

    (void)unlink(vfile);
    (void)rmdir(vdir);
    (void)rmdir(state_dir);
}

static void test_324_per_session_xvfb_display_and_xauthority_routing(void) {
    mock_reset();
    g_mock.have_x11 = 1;
    g_mock.have_xtst = 1;
    g_mock.have_xi = 1;
    g_mock.have_xrandr = 1;
    g_mock.have_xext = 1;
    g_mock.have_xcomp = 1;
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.env_display = ":0";
    g_mock.env_xvfb = NULL;
    mock_copy_str(g_mock.env_xauthority_buf, sizeof(g_mock.env_xauthority_buf),
                  "/home/user/.Xauthority");
    g_mock.env_xauthority_set = 1;
    g_mock.target_win = 0x101ul;
    g_mock.attr_w = 32;
    g_mock.attr_h = 24;

    /* Negative guards: host :0 as Xvfb and ".." XAUTHORITY are rejected. */
    CHECK(dracua_linux_set_display_context((const uint8_t *)":0", 2u, NULL, 0u, 1) ==
          DRACUA_LINUX_ERR_INVALID_ARG);
    CHECK(dracua_linux_set_display_context((const uint8_t *)":101", 4u,
                                           (const uint8_t *)"/tmp/../bad", 11u, 1) ==
          DRACUA_LINUX_ERR_INVALID_ARG);

    /* Route session A to isolated :101 with its own XAUTHORITY file. */
    const uint8_t d101[] = ":101";
    const uint8_t auth101[] = "/tmp/dracua-xvfb-1/Xauthority";
    CHECK(dracua_linux_set_display_context(d101, 4u, auth101, sizeof(auth101) - 1u, 1) ==
          DRACUA_LINUX_OK);

    dracua_linux_doctor_t doc;
    uint8_t fbuf[512];
    uint64_t flen = 0u;
    CHECK(dracua_linux_doctor_probe(&doc, fbuf, sizeof(fbuf) - 1u, &flen) == DRACUA_LINUX_OK);
    CHECK(doc.session_kind == DRACUA_LINUX_SESSION_XVFB);
    CHECK(strcmp(g_mock.last_opened_display, ":101") == 0);
    CHECK(strcmp(g_mock.last_opened_xauthority, "/tmp/dracua-xvfb-1/Xauthority") == 0);
    /* Host XAUTHORITY is restored immediately after XOpenDisplay returns. */
    CHECK(g_mock.env_xauthority_set == 1 &&
          strcmp(g_mock.env_xauthority_buf, "/home/user/.Xauthority") == 0);

    dracua_linux_display_t disps[4];
    uint64_t dcount = 0u;
    CHECK(dracua_linux_list_displays(disps, 4u, &dcount) == DRACUA_LINUX_OK);
    CHECK(dcount >= 1u && disps[0].is_virtual == 1u);
    CHECK(strcmp(g_mock.last_opened_display, ":101") == 0);

    dracua_linux_capture_t meta;
    uint8_t jbuf[65536];
    CHECK(dracua_linux_capture_window_jpeg(0x101ul, 16u, 80u, 2000u, &meta, jbuf, sizeof(jbuf)) ==
          DRACUA_LINUX_OK);
    CHECK(strcmp(g_mock.last_opened_display, ":101") == 0);
    CHECK(strcmp(g_mock.last_opened_xauthority, "/tmp/dracua-xvfb-1/Xauthority") == 0);

    uint64_t h0 = 99u;
    CHECK(dracua_linux_human_events(0u, &h0) == DRACUA_LINUX_OK);
    CHECK(strcmp(g_mock.last_opened_display, ":101") == 0);
    CHECK(strcmp(g_mock.last_opened_xauthority, "/tmp/dracua-xvfb-1/Xauthority") == 0);

    /* Switching to session B (:102) stops the old XI2 monitor and routes cleanly to :102. */
    const uint8_t d102[] = ":102";
    const uint8_t auth102[] = "/tmp/dracua-xvfb-2/Xauthority";
    CHECK(dracua_linux_set_display_context(d102, 4u, auth102, sizeof(auth102) - 1u, 1) ==
          DRACUA_LINUX_OK);
    CHECK(g_human_monitor_active == 0);
    CHECK(dracua_linux_human_events(0u, &h0) == DRACUA_LINUX_OK);
    CHECK(strcmp(g_mock.last_opened_display, ":102") == 0);
    CHECK(strcmp(g_mock.last_opened_xauthority, "/tmp/dracua-xvfb-2/Xauthority") == 0);
    CHECK(strcmp(g_mock.env_xauthority_buf, "/home/user/.Xauthority") == 0);

    /* Clearing context reverts to host Wayland environment and process-global DISPLAY/XAUTHORITY. */
    CHECK(dracua_linux_set_display_context(NULL, 0u, NULL, 0u, 0) == DRACUA_LINUX_OK);
    CHECK(g_human_monitor_active == 0);
    CHECK(dracua_linux_doctor_probe(&doc, fbuf, sizeof(fbuf) - 1u, &flen) == DRACUA_LINUX_OK);
    CHECK(doc.session_kind == DRACUA_LINUX_SESSION_WAYLAND);
    CHECK(strcmp(g_mock.last_opened_display, "") == 0);
    CHECK(strcmp(g_mock.last_opened_xauthority, "/home/user/.Xauthority") == 0);
}

typedef struct jpeg_race_ctx {
    const uint8_t *rgb;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int ready;
} jpeg_race_ctx_t;

static void *jpeg_race_worker(void *arg) {
    jpeg_race_ctx_t *ctx = (jpeg_race_ctx_t *)arg;
    pthread_mutex_lock(&ctx->mu);
    ctx->ready++;
    if (ctx->ready >= 2) {
        pthread_cond_broadcast(&ctx->cv);
    } else {
        while (ctx->ready < 2) {
            pthread_cond_wait(&ctx->cv, &ctx->mu);
        }
    }
    pthread_mutex_unlock(&ctx->mu);

    for (int i = 0; i < 4; i++) {
        uint8_t *jpeg = NULL;
        size_t jlen = 0u;
        int32_t rc = dracua_jpeg_encode_rgb24(ctx->rgb, 16u, 16u, 80u, &jpeg, &jlen);
        free(jpeg);
        if (rc != DRACUA_LINUX_OK || jlen <= 32u) {
            return NULL;
        }
    }
    return (void *)1;
}

static void test_313_concurrent_jpeg_tsan(void) {
    uint8_t rgb[16 * 16 * 3];
    for (size_t i = 0u; i < sizeof(rgb); i++) {
        rgb[i] = (uint8_t)(i * 7u);
    }
    jpeg_race_ctx_t ctx;
    ctx.rgb = rgb;
    ctx.ready = 0;
    pthread_mutex_init(&ctx.mu, NULL);
    pthread_cond_init(&ctx.cv, NULL);
    pthread_t t1, t2;
    void *r1 = NULL;
    void *r2 = NULL;
    CHECK(pthread_create(&t1, NULL, jpeg_race_worker, &ctx) == 0);
    CHECK(pthread_create(&t2, NULL, jpeg_race_worker, &ctx) == 0);
    pthread_join(t1, &r1);
    pthread_join(t2, &r2);
    pthread_cond_destroy(&ctx.cv);
    pthread_mutex_destroy(&ctx.mu);
    CHECK(r1 != NULL && r2 != NULL);
}

static void test_300_301_302_x11_polish(void) {
    /* #301: human monitor must request XI 2.1+ and fail closed on XI 2.0 server. */
    mock_reset();
    uint64_t h0 = 0u;
    CHECK(dracua_linux_human_events(0u, &h0) == DRACUA_LINUX_OK);
    CHECK(g_mock.xi_req_major == 2 && g_mock.xi_req_minor >= 1);
    dracua_stop_human_monitor();

    mock_reset();
    g_mock.xi_server_minor = 0;
    CHECK(dracua_linux_human_events(0u, &h0) == DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE);

    /* #300: diagonal scroll emits both vertical and horizontal XTest button events. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    dracua_linux_event_t dscroll = {
        .pid = 4242, .kind = DRACUA_LINUX_EVENT_MOUSE_SCROLL, .window_id = g_mock.target_win,
        .local_x = 15.0, .local_y = 25.0, .button = 1u, .click_count = 3u,
        .modifiers = 0u, .flags = 0u,
    };
    const uint8_t sec[] = "3,2";
    CHECK(dracua_linux_foreground_event(&dscroll, sec, sizeof(sec) - 1u) == DRACUA_LINUX_OK);
    /* 1 motion + 3*2 vertical (btn 5) + 2*2 horizontal (btn 7) = 11 events. */
    CHECK(g_mock.event_count == 11);
    CHECK(g_mock.events[1].kind == MOCK_EV_BUTTON && g_mock.events[1].a == 5);
    CHECK(g_mock.events[7].kind == MOCK_EV_BUTTON && g_mock.events[7].a == 7);

    /* #302: AltGr / ISO_Level3_Shift ('@' col 4, 'Ω' col 5) and Mode_switch ('€' col 2). */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.x11_de_keymap = 1;
    dracua_linux_event_t tev = {
        .pid = 4242, .kind = DRACUA_LINUX_EVENT_TEXT_UNICODE, .window_id = g_mock.target_win,
        .local_x = 0.0, .local_y = 0.0, .button = 0u, .click_count = 1u,
        .modifiers = 0u, .flags = 0u,
    };
    const uint8_t at_utf8[] = "@";
    CHECK(dracua_linux_foreground_event(&tev, at_utf8, 1u) == DRACUA_LINUX_OK);
    CHECK(g_mock.event_count == 4);
    CHECK(g_mock.events[0].kind == MOCK_EV_KEY && g_mock.events[0].a == (int)KC_LEVEL3 &&
          g_mock.events[0].b == 1);
    CHECK(g_mock.events[1].kind == MOCK_EV_KEY && g_mock.events[1].a == 8 &&
          g_mock.events[1].b == 1);
    CHECK(g_mock.events[3].kind == MOCK_EV_KEY && g_mock.events[3].a == (int)KC_LEVEL3 &&
          g_mock.events[3].b == 0);

    g_mock.event_count = 0;
    const uint8_t omega_utf8[] = {0xCEu, 0xA9u}; /* U+03A9 at col 5: Level3 + Shift */
    CHECK(dracua_linux_foreground_event(&tev, omega_utf8, sizeof(omega_utf8)) == DRACUA_LINUX_OK);
    CHECK(g_mock.event_count == 6);
    CHECK(g_mock.events[0].a == (int)KC_LEVEL3 && g_mock.events[1].a == (int)KC_SHIFT &&
          g_mock.events[2].a == 8);

    g_mock.event_count = 0;
    const uint8_t euro_utf8[] = {0xE2u, 0x82u, 0xACu}; /* U+20AC at col 2: Mode_switch */
    CHECK(dracua_linux_foreground_event(&tev, euro_utf8, sizeof(euro_utf8)) == DRACUA_LINUX_OK);
    CHECK(g_mock.event_count == 4 && g_mock.events[0].a == (int)KC_MODESW &&
          g_mock.events[1].a == 9);
}

static void mock_setup_s7(int mode, int subcase) {
    mock_reset();
    g_mock.atspi_mode = mode;
    g_mock.atspi_scenario = 7;
    g_mock.atspi_s7_subcase = subcase;
    g_mock.root_x = 10; g_mock.root_y = 20; g_mock.attr_w = 320; g_mock.attr_h = 240;
    g_mock.win_net_wm_name = "S7 Window";
}

static void test_310_311_312_313_atspi_capture_polish(void) {
    dracua_linux_ax_stats_t st;
    uint8_t jbuf[16384];
    dracua_linux_ax_req_t req = {
        .pid = 4242, .node_budget = 64u, .depth_budget = 8u, .time_budget_ms = 500u,
        .window_id = 0x2001ul,
    };

    /* #310: reject invalid D-Bus bus/path refs before libdbus AND allow ax_perform on root. */
    mock_setup_s7(2, 1);
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';
    CHECK(g_mock.dbus_invalid_name_or_path_calls == 0);
    CHECK(st.truncated == 1u && st.nodes_pending >= 2u);
    uint64_t root_eid = mock_find_element_id_by_role((const char *)jbuf, "frame");
    CHECK(root_eid != 0u);
    int32_t ax_err = 0;
    CHECK(dracua_linux_ax_perform(4242, req.window_id, (const uint8_t *)"press", 5u, NULL, 0u,
                                  root_eid, &ax_err) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_do_action_calls == 1);

    /* #311: per-call timeout recomputation inside a node + unreadable child ref counted omitted. */
    mock_setup_s7(2, 2);
    req.time_budget_ms = 200u;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_s7_tmo_role > 0 && g_mock.atspi_s7_tmo_children > 0);
    CHECK(g_mock.atspi_s7_tmo_children < g_mock.atspi_s7_tmo_role);
    CHECK(st.truncated == 1u && st.nodes_pending >= 1u);

    /* #311: malformed second-INT32 ii cache entry skipped safely + no +1 double-count on budget hit. */
    mock_setup_s7(3, 3);
    req.time_budget_ms = 500u;
    req.node_budget = 64u;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';
    CHECK(strstr((const char *)jbuf, "\"title\":\"GoodBtn\"") != NULL);
    CHECK(st.truncated == 1u && st.nodes_pending == 1u);
    CHECK(g_mock.dbus_live_messages == 0);

    req.node_budget = 1u; /* root visited, 1 valid queued child + 1 missing = 2 pending (not 3). */
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    CHECK(st.nodes_visited == 1u && st.nodes_pending == 2u);

    /* #312: ATSPI_STATE_PRESSED maps to checked on toggle_button (62), not push_button (43). */
    mock_setup_s7(2, 4);
    req.node_budget = 64u;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';
    CHECK(strstr((const char *)jbuf, "\"role\":\"toggle_button\",\"title\":\"ToggleBtn\",\"enabled\":true,\"checked\":\"checked\"") != NULL);
    const char *pb = strstr((const char *)jbuf, "\"role\":\"push_button\",\"title\":\"PushBtn\"");
    CHECK(pb != NULL && strstr(pb, "\"checked\":") == NULL);

    /* #312: title-only X11 match rejects contradicting geometry, and >64 children fails closed. */
    mock_setup_s7(2, 5);
    g_mock.atspi_b2_subcase = 0; /* AT-SPI2 rect (500,500,600,400) != X11 (10,20,320,240) */
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) ==
          DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);

    g_mock.atspi_b2_subcase = 1; /* 65 windows beyond 64-child cap */
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) ==
          DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);

    /* #313: PipeWire MemFd fstat rejects backing file smaller than map_size before mmap. */
    mock_reset();
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.have_pw = 1;
    g_mock.pw_grab_mode = 4;
    dracua_ensure_runtime_init();
    g_pw.grab_memfd_frame = mock_pw_grab_frame;
#if !(defined(__linux__) && defined(F_GET_SEALS) && defined(F_SEAL_SHRINK))
    g_pw.get_memfd_seals = mock_pw_get_seals;
#endif
    pthread_mutex_lock(&g_state_mu);
    g_portal_lc.state.session_kind = DRACUA_LINUX_SESSION_WAYLAND;
    g_portal_lc.state.portal_grant_state = DRACUA_LINUX_PORTAL_GRANTED;
    g_portal_lc.state.screencast_active = 1;
    pthread_mutex_unlock(&g_state_mu);
    dracua_linux_capture_t cmeta;
    uint8_t cbuf[4096];
    CHECK(dracua_linux_capture_window_jpeg(0x2001ul, 1280u, 80u, 2000u, &cmeta, cbuf,
                                           sizeof(cbuf)) == DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE);
    g_mock.pw_grab_mode = 5; /* stream bound to different window_id fails closed */
    CHECK(dracua_linux_capture_window_jpeg(0x2001ul, 1280u, 80u, 2000u, &cmeta, cbuf,
                                           sizeof(cbuf)) == DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
    CHECK(g_mock.dbus_live_messages == 0);
}

static void test_362_linux_x11_atspi_capture_hardening(void) {
    /* 1. #362 AltGr: never cross-fallback between Mode_switch and ISO_Level3_Shift. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.x11_de_keymap = 1;
    dracua_linux_event_t tev = {
        .pid = 4242, .kind = DRACUA_LINUX_EVENT_TEXT_UNICODE, .window_id = g_mock.target_win,
        .local_x = 0.0, .local_y = 0.0, .button = 0u, .click_count = 1u,
        .modifiers = 0u, .flags = 0u,
    };
    const uint8_t euro_utf8[] = {0xE2u, 0x82u, 0xACu}; /* col 2: needs Mode_switch */
    g_mock.unmappable_keysym = "Mode_switch";
    CHECK(dracua_linux_foreground_event(&tev, euro_utf8, sizeof(euro_utf8)) ==
          DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(g_mock.event_count == 0);

    const uint8_t at_utf8[] = "@"; /* col 4: needs ISO_Level3_Shift */
    g_mock.unmappable_keysym = "ISO_Level3_Shift";
    CHECK(dracua_linux_foreground_event(&tev, at_utf8, 1u) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(g_mock.event_count == 0);

    const uint8_t omega_utf8[] = {0xCEu, 0xA9u}; /* col 5: needs ISO_Level3_Shift + Shift */
    CHECK(dracua_linux_foreground_event(&tev, omega_utf8, sizeof(omega_utf8)) ==
          DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(g_mock.event_count == 0);

    /* 2. #362 GTK 3 & GTK 4 CSD shadow bounds (_GTK_FRAME_EXTENTS) in AT-SPI2/X11 matching. */
    dracua_linux_ax_stats_t st;
    uint8_t jbuf[16384];
    dracua_linux_ax_req_t req = {
        .pid = 4242, .node_budget = 64u, .depth_budget = 8u, .time_budget_ms = 500u,
        .window_id = 0x2001ul,
    };
    /* 2a. GTK 3 CSD window with _GTK_FRAME_EXTENTS [26,26,23,29] and shadow-inset AT-SPI2 rect. */
    mock_setup_s7(2, 1);
    g_mock.root_x = 74; g_mock.root_y = 97; g_mock.attr_w = 452; g_mock.attr_h = 399;
    g_mock.has_gtk_frame_extents = 1;
    g_mock.gtk_frame_ext[0] = 26; g_mock.gtk_frame_ext[1] = 26;
    g_mock.gtk_frame_ext[2] = 23; g_mock.gtk_frame_ext[3] = 29;
    g_mock.atspi_toolkit = "gtk";
    g_mock.atspi_toolkit_version = "3.24.41";
    g_mock.atspi_custom_extents = 1;
    g_mock.atspi_ext_x = 100; g_mock.atspi_ext_y = 120;
    g_mock.atspi_ext_w = 400; g_mock.atspi_ext_h = 347;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);

    /* 2b. GTK 4 CSD window (ToolkitName="GTK", Version="4.14.5") with origin-less (0,0,400,300). */
    mock_setup_s7(2, 1);
    g_mock.root_x = 100; g_mock.root_y = 120; g_mock.attr_w = 428; g_mock.attr_h = 329;
    g_mock.has_gtk_frame_extents = 1;
    g_mock.gtk_frame_ext[0] = 14; g_mock.gtk_frame_ext[1] = 14;
    g_mock.gtk_frame_ext[2] = 12; g_mock.gtk_frame_ext[3] = 17;
    g_mock.atspi_toolkit = "GTK";
    g_mock.atspi_toolkit_version = "4.14.5";
    g_mock.atspi_custom_extents = 1;
    g_mock.atspi_ext_x = 0; g_mock.atspi_ext_y = 0;
    g_mock.atspi_ext_w = 400; g_mock.atspi_ext_h = 300;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);

    /* 2c. GTK 4 with contradicting size still fails closed. */
    g_mock.atspi_ext_w = 600; g_mock.atspi_ext_h = 400;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) ==
          DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);

    /* 2d. Non-GTK4 app at (100,120) must not match a (0,0) frame even with matching size. */
    g_mock.atspi_toolkit = "gtk";
    g_mock.atspi_toolkit_version = "3.24.41";
    g_mock.atspi_ext_w = 400; g_mock.atspi_ext_h = 300;
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) ==
          DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);

    /* 2e. Wayland AT-SPI2 window listing uses Version to distinguish GTK 4 ("GTK" 4.14.5) vs GTK 3. */
    mock_reset();
    g_mock.have_dbus = 1;
    g_mock.dbus_own_a11y_bus = 1;
    g_mock.atspi_mode = 1;
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.atspi_toolkit = "GTK";
    g_mock.atspi_toolkit_version = "4.14.5";
    uint8_t wbuf[4096];
    uint64_t wlen = 0u;
    CHECK(dracua_linux_list_windows_json(0u, wbuf, sizeof(wbuf) - 1u, &wlen) == DRACUA_LINUX_OK);
    wbuf[wlen] = '\0';
    CHECK(strstr((const char *)wbuf, "\"toolkit\":\"gtk4\"") != NULL);

    g_mock.atspi_toolkit = "gtk";
    g_mock.atspi_toolkit_version = "3.24.41";
    CHECK(dracua_linux_list_windows_json(0u, wbuf, sizeof(wbuf) - 1u, &wlen) == DRACUA_LINUX_OK);
    wbuf[wlen] = '\0';
    CHECK(strstr((const char *)wbuf, "\"toolkit\":\"gtk3\"") != NULL);

    /* 3. #362 AT-SPI2 root parent fallback fails closed when Parent cannot be read. */
    mock_setup_s7(2, 1);
    g_mock.atspi_fail_parent_prop = 1; /* Parent unreadable at snapshot AND action time */
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';
    uint64_t root_eid = mock_find_element_id_by_role((const char *)jbuf, "frame");
    CHECK(root_eid != 0u);
    int32_t ax_err = 0;
    CHECK(dracua_linux_ax_perform(4242, req.window_id, (const uint8_t *)"press", 5u, NULL, 0u,
                                  root_eid, &ax_err) == DRACUA_LINUX_ERR_ELEMENT_STALE);
    CHECK(g_mock.atspi_do_action_calls == 0);

    /* Parent readable at snapshot time, then unreadable at action time -> fail closed. */
    mock_setup_s7(2, 1);
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';
    root_eid = mock_find_element_id_by_role((const char *)jbuf, "frame");
    CHECK(root_eid != 0u);
    g_mock.atspi_fail_parent_prop = 1;
    CHECK(dracua_linux_ax_perform(4242, req.window_id, (const uint8_t *)"press", 5u, NULL, 0u,
                                  root_eid, &ax_err) == DRACUA_LINUX_ERR_ELEMENT_STALE);
    CHECK(g_mock.atspi_do_action_calls == 0);

    /* Explicit /org/a11y/atspi/null parent readable at both snapshot and action time succeeds. */
    mock_setup_s7(2, 1);
    g_mock.atspi_live_parent_override = "/org/a11y/atspi/null";
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';
    root_eid = mock_find_element_id_by_role((const char *)jbuf, "frame");
    CHECK(root_eid != 0u);
    CHECK(dracua_linux_ax_perform(4242, req.window_id, (const uint8_t *)"press", 5u, NULL, 0u,
                                  root_eid, &ax_err) == DRACUA_LINUX_OK);
    CHECK(g_mock.atspi_do_action_calls == 1);

    /* 4. #362 Covered X11 window without Composite returns degraded status (not OK/black pixels). */
    mock_reset();
    g_mock.have_x11 = 1;
    g_mock.have_xext = 1;
    g_mock.have_xcomp = 1;
    g_mock.x11_fail_xcomp = 1;
    g_mock.x11_fail_xshm = 1;
    g_mock.env_display = ":99";
    g_mock.env_xvfb = "1";
    g_mock.x11_win_count = 2;
    /* Bottom-to-top: 0x101 (target) is below 0x102 (covering sibling). */
    g_mock.x11_wins[0].win = 0x101ul; g_mock.x11_wins[0].pid = 4242;
    g_mock.x11_wins[0].x = 10; g_mock.x11_wins[0].y = 20;
    g_mock.x11_wins[0].w = 32; g_mock.x11_wins[0].h = 24;
    g_mock.x11_wins[1].win = 0x102ul; g_mock.x11_wins[1].pid = 4243;
    g_mock.x11_wins[1].x = 20; g_mock.x11_wins[1].y = 25;
    g_mock.x11_wins[1].w = 32; g_mock.x11_wins[1].h = 24;
    dracua_linux_capture_t cmeta;
    uint8_t cbuf[65536];
    CHECK(dracua_linux_capture_window_jpeg(0x101ul, 1280u, 80u, 2000u, &cmeta, cbuf,
                                           sizeof(cbuf)) == DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE);
    CHECK(g_mock.x11_xgetimage_calls == 0);

    /* Non-overlapping sibling stacked above target still captures cleanly without Composite. */
    g_mock.x11_wins[1].x = 500; g_mock.x11_wins[1].y = 500;
    CHECK(dracua_linux_capture_window_jpeg(0x101ul, 1280u, 80u, 2000u, &cmeta, cbuf,
                                           sizeof(cbuf)) == DRACUA_LINUX_OK);
    CHECK(g_mock.x11_xgetimage_calls == 1);

    /* Covered target WITH Composite active still captures cleanly via offscreen pixmap. */
    g_mock.x11_wins[1].x = 20; g_mock.x11_wins[1].y = 25;
    g_mock.x11_fail_xcomp = 0;
    g_mock.x11_fail_xshm = 0;
    CHECK(dracua_linux_capture_window_jpeg(0x101ul, 1280u, 80u, 2000u, &cmeta, cbuf,
                                           sizeof(cbuf)) == DRACUA_LINUX_OK);

    /* 5. #362 PipeWire MemFd capture requires F_SEAL_SHRINK before fstat/mmap. */
    mock_reset();
    g_mock.env_wayland = "wayland-0";
    g_mock.env_xdg_session = "wayland";
    g_mock.have_pw = 1;
    g_mock.pw_grab_mode = 6; /* unsealed MemFd must be refused */
    dracua_ensure_runtime_init();
    g_pw.grab_memfd_frame = mock_pw_grab_frame;
#if !(defined(__linux__) && defined(F_GET_SEALS) && defined(F_SEAL_SHRINK))
    g_pw.get_memfd_seals = mock_pw_get_seals;
#endif
    pthread_mutex_lock(&g_state_mu);
    g_portal_lc.state.session_kind = DRACUA_LINUX_SESSION_WAYLAND;
    g_portal_lc.state.portal_grant_state = DRACUA_LINUX_PORTAL_GRANTED;
    g_portal_lc.state.screencast_active = 1;
    pthread_mutex_unlock(&g_state_mu);
    CHECK(dracua_linux_capture_window_jpeg(0x2001ul, 1280u, 80u, 2000u, &cmeta, cbuf,
                                           sizeof(cbuf)) == DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE);
    g_mock.pw_grab_mode = 1; /* sealed MemFd succeeds */
    CHECK(dracua_linux_capture_window_jpeg(0x2001ul, 1280u, 80u, 2000u, &cmeta, cbuf,
                                           sizeof(cbuf)) == DRACUA_LINUX_OK);
    CHECK(g_mock.dbus_live_messages == 0);
}

int main(void) {
    test_313_concurrent_jpeg_tsan();
    test_b1_password_role_constant();
    test_dbus_non_activating_probes_and_doctor();
    test_b4_human_events_and_input_refusal_without_monitor();
    test_b2_modifiers_press_release_and_fail_closed();
    test_b3_focus_pid_format_and_root_coordinates();
    test_set_window_frame_x11_xvfb_and_wayland();
    test_set_window_frame_owner_monitor_and_readback();
    test_bonus_xvfb_display_zero_not_isolated();
    test_193_xi2_monitor_xtest_exclusion_and_hierarchy();
    test_193_window_metadata_and_randr_display_id();
    test_193_unicode_hover_scroll_and_drag_xtest();
    test_193_r1_utf8_and_latin1_window_metadata();
    test_193_r1_monitor_lifecycle_hardening();
    test_194_atspi_cache_bfs_redaction_and_perform();
    test_194_r1_b1_gnome_atspi_constants();
    test_194_r1_b2_multi_window_matching();
    test_194_r1_b3_id_table_lru_eviction();
    test_194_r1_b4_fail_closed_redaction_on_dbus_error();
    test_194_r1_b5_honest_truncation_and_pending();
    test_194_r2_ii_negative_child_count_live_fallback();
    test_194_capture_x11_xshm_fallback_and_pipewire();
    test_195_portal_handshake_vault_wlroots_and_eis();
    test_195_r1_b3_ei_constants_and_portal_dbus_protocol();
    test_309_atspi_password_set_value_and_title_redaction();
    test_323_portal_second_denial_and_start_timeout();
    test_324_per_session_xvfb_display_and_xauthority_routing();
    test_300_301_302_x11_polish();
    test_310_311_312_313_atspi_capture_polish();
    test_362_linux_x11_atspi_capture_hardening();
    mock_reset();

    printf("%d posix mock checks, %d failed\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
