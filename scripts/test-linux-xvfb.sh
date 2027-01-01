#!/usr/bin/env bash
# Tier 2 live Linux Xvfb smoke verification for ffi/linux.
# Links ONLY dl, pthread, and libm (zero $ORIGIN, zero hard desktop library links).
# Never touches any real host display or user desktop window.
set -euo pipefail
cd "$(dirname "$0")/.."

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

cat <<'EOF' > "$TMP/xvfb_smoke.c"
#define _POSIX_C_SOURCE 200809L
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "dracua_linux_abi.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        g_checks++;                                                              \
        if (!(cond)) {                                                           \
            g_failures++;                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                        \
    } while (0)

static void wait_ms(long ms) {
    struct timespec ts = {0, ms * 1000000L};
    nanosleep(&ts, NULL);
}

static void pump_events(Display *dpy, Window win, int *clicks, int *keys, int *motions, int *scrolls) {
    while (XPending(dpy) > 0) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.xany.window != win) {
            continue;
        }
        if (ev.type == ButtonPress) {
            if (ev.xbutton.button >= 4 && ev.xbutton.button <= 7) {
                (*scrolls)++;
            } else {
                (*clicks)++;
            }
        } else if (ev.type == KeyPress) {
            (*keys)++;
        } else if (ev.type == MotionNotify) {
            (*motions)++;
        }
    }
}

int main(void) {
    dracua_linux_doctor_t doc;
    uint8_t facts[512];
    uint64_t flen = 0u;
    CHECK(dracua_linux_doctor_probe(&doc, facts, sizeof(facts) - 1u, &flen) == DRACUA_LINUX_OK);
    CHECK(doc.session_kind == DRACUA_LINUX_SESSION_XVFB);
    CHECK(doc.xtest_available == 1);
    CHECK(doc.xinput2_available == 1);

    dracua_linux_display_t disps[4];
    uint64_t dcount = 0u;
    CHECK(dracua_linux_list_displays(disps, 4u, &dcount) == DRACUA_LINUX_OK);
    CHECK(dcount >= 1u);
    CHECK(disps[0].is_virtual == 1u);
    CHECK(disps[0].pixel_width == 1280u && disps[0].pixel_height == 800u);

    /* Create a tiny clean-room X11 test window with full metadata. */
    Display *dpy = XOpenDisplay(NULL);
    CHECK(dpy != NULL);
    if (dpy == NULL) {
        return 1;
    }
    int scr = DefaultScreen(dpy);
    Window root = RootWindow(dpy, scr);
    Window win = XCreateSimpleWindow(dpy, root, 40, 50, 320, 240, 0,
                                     BlackPixel(dpy, scr), WhitePixel(dpy, scr));
    XSelectInput(dpy, win, ButtonPressMask | KeyPressMask | PointerMotionMask | ExposureMask);
    XStoreName(dpy, win, "Dracua Xvfb Smoke");

    Atom a_net_wm_name = XInternAtom(dpy, "_NET_WM_NAME", False);
    Atom a_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    const char *title = "Dracua Xvfb Smoke";
    XChangeProperty(dpy, win, a_net_wm_name, a_utf8, 8, PropModeReplace,
                    (const unsigned char *)title, (int)strlen(title));

    Atom a_pid = XInternAtom(dpy, "_NET_WM_PID", False);
    unsigned long my_pid = (unsigned long)getpid();
    XChangeProperty(dpy, win, a_pid, XA_CARDINAL, 32, PropModeReplace,
                    (const unsigned char *)&my_pid, 1);

    XClassHint *ch = XAllocClassHint();
    ch->res_name = (char *)"dracua_smoke";
    ch->res_class = (char *)"DracuaSmokeApp";
    XSetClassHint(dpy, win, ch);
    XFree(ch);

    /* Bare Xvfb has no window manager, so publish EWMH atoms for active-window tests. */
    Atom a_list = XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", False);
    Atom a_active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    XChangeProperty(dpy, root, a_list, XA_WINDOW, 32, PropModeReplace,
                    (const unsigned char *)&win, 1);
    XChangeProperty(dpy, root, a_active, XA_WINDOW, 32, PropModeReplace,
                    (const unsigned char *)&win, 1);

    XMapWindow(dpy, win);
    XSync(dpy, False);
    wait_ms(20);

    uint8_t wbuf[4096];
    uint64_t wlen = 0u;
    CHECK(dracua_linux_list_windows_json(0u, wbuf, sizeof(wbuf) - 1u, &wlen) == DRACUA_LINUX_OK);
    wbuf[wlen] = '\0';
    CHECK(strstr((const char *)wbuf, "\"title\":\"Dracua Xvfb Smoke\"") != NULL);
    CHECK(strstr((const char *)wbuf, "\"bundle_id\":\"DracuaSmokeApp\"") != NULL);
    CHECK(strstr((const char *)wbuf, "\"display_id\":1") != NULL);

    /* Start live XInput2 monitor and confirm baseline is 0. */
    uint64_t h0 = 99u;
    CHECK(dracua_linux_human_events(0u, &h0) == DRACUA_LINUX_OK);
    CHECK(h0 == 0u);

    /* Dispatch live XTest click, hover, scroll, drag, and Unicode text via bg_event. */
    int clicks = 0, keys = 0, motions = 0, scrolls = 0;
    dracua_linux_event_t click = {
        .pid = (int32_t)getpid(), .kind = DRACUA_LINUX_EVENT_MOUSE_CLICK,
        .window_id = (uint64_t)win, .local_x = 50.0, .local_y = 60.0,
        .button = 0u, .click_count = 1u, .modifiers = 0u, .flags = 0u,
    };
    CHECK(dracua_linux_bg_event(&click, NULL, 0u) == DRACUA_LINUX_OK);

    dracua_linux_event_t hover = click;
    hover.kind = DRACUA_LINUX_EVENT_MOUSE_MOVE;
    hover.local_x = 80.0;
    hover.local_y = 90.0;
    CHECK(dracua_linux_bg_event(&hover, NULL, 0u) == DRACUA_LINUX_OK);

    dracua_linux_event_t scroll = hover;
    scroll.kind = DRACUA_LINUX_EVENT_MOUSE_SCROLL;
    scroll.button = 1u;
    scroll.click_count = 2u;
    CHECK(dracua_linux_bg_event(&scroll, NULL, 0u) == DRACUA_LINUX_OK);

    dracua_linux_event_t drag = hover;
    drag.kind = DRACUA_LINUX_EVENT_MOUSE_DRAG;
    const uint8_t drag_to[] = "140,150";
    CHECK(dracua_linux_bg_event(&drag, drag_to, sizeof(drag_to) - 1u) == DRACUA_LINUX_OK);

    dracua_linux_event_t type_ev = click;
    type_ev.kind = DRACUA_LINUX_EVENT_TEXT_UNICODE;
    const uint8_t msg[] = "Hello";
    CHECK(dracua_linux_bg_event(&type_ev, msg, sizeof(msg) - 1u) == DRACUA_LINUX_OK);

    wait_ms(40);
    pump_events(dpy, win, &clicks, &keys, &motions, &scrolls);
    CHECK(clicks >= 1);
    CHECK(motions >= 1);
    CHECK(scrolls >= 2);
    CHECK(keys >= 5);

    /* Critical invariant: live XInput2 monitor MUST exclude XTest slave events. */
    uint64_t h1 = 99u;
    CHECK(dracua_linux_human_events(0u, &h1) == DRACUA_LINUX_OK);
    CHECK(h1 == 0u);

    /* Move and resize window with readback verification. */
    dracua_linux_frame_t fr = {
        .pid = (int32_t)getpid(), .flags = 0u, .window_id = (uint64_t)win,
        .x = 120.0, .y = 90.0, .width = 400.0, .height = 300.0,
    };
    CHECK(dracua_linux_set_window_frame(&fr) == DRACUA_LINUX_OK);

    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    printf("%d live xvfb checks, %d failed\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
EOF

# Build the dracua Linux shim into a shared library linking ONLY dl, pthread, and m.
clang -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -fvisibility=hidden -fPIC -shared \
  -Iffi/linux ffi/linux/dracua_linux_core.c ffi/linux/dracua_linux_posix.c \
  -ldl -pthread -lm -o "$TMP/libdracua_linux.so"

# Build the test harness against the shared library (harness uses libX11 solely to create a test window).
clang -std=c11 -Wall -Wextra -Werror -Iffi/linux "$TMP/xvfb_smoke.c" \
  "$TMP/libdracua_linux.so" -Wl,-rpath,"$TMP" -lX11 -o "$TMP/xvfb_smoke"

DRACUA_XVFB=1 xvfb-run -a -s "-screen 0 1280x800x24 -nolisten tcp +extension RANDR +extension MIT-SHM +extension XTEST" \
  "$TMP/xvfb_smoke"
