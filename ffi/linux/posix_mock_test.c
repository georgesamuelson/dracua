/*
 * Tier 1 POSIX runtime mock tests for ffi/linux/dracua_linux_posix.c.
 *
 * Compiles the real Linux body of dracua_linux_posix.c on macOS and Linux against
 * in-memory fake dlopen/dlsym X11/XTest/Xi/D-Bus symbols under ASan + UBSan.
 * Touches no real display server, D-Bus service, or desktop window.
 */
#define DRACUA_LINUX_TEST_POSIX_MOCK 1

#include "dracua_linux_core.c"
#include "dracua_linux_posix.c"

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

typedef struct mock_x11_state {
    const char *env_wayland;
    const char *env_display;
    const char *env_xdg_session;
    const char *env_xvfb;
    const char *env_atspi;

    int have_x11;
    int have_xtst;
    int have_xi;
    int have_xrandr;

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

    const char *unmappable_keysym;
    int x11_error_on_event_index; /* -1 = none */

    X11ErrorHandler error_handler;

    mock_ev_t events[64];
    int event_count;
} mock_x11_state_t;

static mock_x11_state_t g_mock;

/* Fake opaque handles returned by mock dlopen. */
static int g_handle_x11_tag = 1;
static int g_handle_xtst_tag = 2;
static int g_handle_xi_tag = 3;
static int g_handle_xrandr_tag = 4;
static int g_fake_display_obj = 99;

/* Fake atoms. */
#define ATOM_CLIENT_LIST 101ul
#define ATOM_WM_PID 102ul
#define ATOM_ACTIVE_WINDOW 103ul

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

static void mock_reset(void) {
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.env_display = ":0";
    g_mock.env_xdg_session = "x11";
    g_mock.have_x11 = 1;
    g_mock.have_xtst = 1;
    g_mock.have_xi = 1;
    g_mock.have_xrandr = 0;

    g_mock.root_win = 0x100ul;
    g_mock.target_win = 0x2001ul;
    g_mock.active_win = 0x2001ul;
    g_mock.active_fmt = 32;

    g_mock.target_pid = 4242;
    g_mock.target_pid_fmt = 32;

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
        uint8_t *small = (uint8_t *)malloc(1u);
        if (small == NULL) {
            return 1;
        }
        small[0] = 0x42u;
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
    return 1;
}

static int mock_XGetWindowAttributes(X11Display *dpy, X11Window w, X11WindowAttributes *attrs) {
    (void)dpy;
    if (w != g_mock.target_win) {
        return 0;
    }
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
    (void)dpy;
    (void)w;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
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
    return NULL;
}

static void *dracua_mock_dlsym(void *handle, const char *symbol) {
    if (handle == NULL || symbol == NULL) {
        return NULL;
    }
    if (handle == &g_handle_x11_tag) {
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

static void test_b4_human_events_and_input_refusal_without_monitor(void) {
    /* Missing libXi fails closed with DRACUA_LINUX_ERR_DLOPEN_MISSING (-45). */
    mock_reset();
    g_mock.have_xi = 0;
    uint64_t count = 99u;
    CHECK(dracua_linux_human_events(g_mock.target_win, &count) == DRACUA_LINUX_ERR_DLOPEN_MISSING);
    CHECK(count == 0u);

    /* With libXi loaded but no live human-event monitor running, fail closed with -14. */
    mock_reset();
    count = 99u;
    CHECK(dracua_linux_human_events(g_mock.target_win, &count) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(count == 0u);

    /* Foreground input MUST refuse cleanly when no live human-event monitor is active. */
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
    CHECK(dracua_linux_foreground_event(&ev, key_c, 1u) == DRACUA_LINUX_ERR_UNSUPPORTED);
    CHECK(g_mock.event_count == 0);

    /* Scoped Xvfb bg_event MUST also refuse when no live human-event monitor is active. */
    mock_reset();
    g_mock.env_display = ":99";
    g_mock.env_xvfb = "1";
    CHECK(dracua_linux_bg_event(&ev, key_c, 1u) == DRACUA_LINUX_ERR_UNSUPPORTED);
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

    /* Mid-dispatch X11 error still releases every pressed modifier cleanly. */
    mock_reset();
    dracua_posix_test_set_human_monitor(1, 0u);
    g_mock.x11_error_on_event_index = 1; /* error on 'c' key down while Control is held */
    CHECK(dracua_linux_foreground_event(&ctrl_c, key_c, 1u) == DRACUA_LINUX_ERR_WINDOW_NOT_FOUND);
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
    test_b4_human_events_and_input_refusal_without_monitor();
    test_b2_modifiers_press_release_and_fail_closed();
    test_b3_focus_pid_format_and_root_coordinates();
    test_bonus_xvfb_display_zero_not_isolated();

    printf("%d posix mock checks, %d failed\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
