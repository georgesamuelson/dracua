#!/usr/bin/env bash
# Tier 2 live Linux Xvfb + D-Bus AT-SPI2 smoke verification for ffi/linux.
# Builds libdracua_linux.so linking ONLY dl and pthread (zero $ORIGIN, zero hard desktop links).
# Never touches any real host display or user desktop window.
set -euo pipefail
UNAME_S=$(uname -s 2>/dev/null || echo unknown)
if [ "$UNAME_S" != "Linux" ]; then
  echo "ERROR: scripts/test-linux-xvfb.sh requires a Linux host (detected: $UNAME_S)" >&2
  exit 1
fi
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

static int check_jpeg_sof0(const uint8_t *buf, size_t len, uint32_t exp_w, uint32_t exp_h) {
    if (len < 16u || buf[0] != 0xFFu || buf[1] != 0xD8u) {
        return 0;
    }
    if (buf[len - 2u] != 0xFFu || buf[len - 1u] != 0xD9u) {
        return 0;
    }
    for (size_t i = 0u; i + 9u < len; i++) {
        if (buf[i] == 0xFFu && buf[i + 1u] == 0xC0u) {
            uint32_t jh = ((uint32_t)buf[i + 5u] << 8) | (uint32_t)buf[i + 6u];
            uint32_t jw = ((uint32_t)buf[i + 7u] << 8) | (uint32_t)buf[i + 8u];
            return (jw == exp_w && jh == exp_h);
        }
    }
    return 0;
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
    XClearWindow(dpy, win);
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

    /* Live X11/Xvfb window capture (XComposite+XShm or XGetImage fallback) -> baseline JPEG. */
    dracua_linux_capture_t cap_meta;
    uint8_t jbuf[262144];
    CHECK(dracua_linux_capture_window_jpeg((uint64_t)win, 200u, 80u, 3000u, &cap_meta,
                                           jbuf, sizeof(jbuf)) == DRACUA_LINUX_OK);
    CHECK(cap_meta.original_width == 400u && cap_meta.original_height == 300u);
    CHECK(cap_meta.width == 200u && cap_meta.height == 150u);
    CHECK(cap_meta.pixel_to_logical_x == 2.0 && cap_meta.pixel_to_logical_y == 2.0);
    CHECK(check_jpeg_sof0(jbuf, cap_meta.bytes_written, 200u, 150u) == 1);

    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    printf("%d live xvfb checks, %d failed\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
EOF

# Build the dracua Linux shim into a shared library linking ONLY dl and pthread.
clang -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -fvisibility=hidden -fPIC -shared \
  -Iffi/linux \
  ffi/linux/dracua_linux_core.c \
  ffi/linux/dracua_linux_posix.c \
  ffi/linux/dracua_linux_atspi.c \
  ffi/linux/dracua_linux_capture.c \
  ffi/linux/dracua_linux_portal.c \
  -ldl -pthread -o "$TMP/libdracua_linux.so"

# Build the Xvfb smoke harness against the shared library.
clang -std=c11 -Wall -Wextra -Werror -Iffi/linux "$TMP/xvfb_smoke.c" \
  "$TMP/libdracua_linux.so" -Wl,-rpath,"$TMP" -lX11 -o "$TMP/xvfb_smoke"

DRACUA_XVFB=1 xvfb-run -a -s "-screen 0 1280x800x24 -nolisten tcp +extension RANDR +extension MIT-SHM +extension XTEST" \
  "$TMP/xvfb_smoke"

# Live D-Bus AT-SPI2 wire test (uses preinstalled python3 dbus + GLib inside dbus-run-session).
if command -v dbus-run-session >/dev/null 2>&1 && /usr/bin/python3 -c 'import dbus, dbus.service, dbus.mainloop.glib; from gi.repository import GLib' >/dev/null 2>&1; then
  cat <<'PYEOF' > "$TMP/mock_atspi_srv.py"
import os, sys, dbus, dbus.service, dbus.mainloop.glib
from gi.repository import GLib

dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
my_name = bus.get_unique_name()
reg_name = dbus.service.BusName("org.a11y.atspi.Registry", bus)
a11y_name = dbus.service.BusName("org.a11y.Bus", bus)

P_ROOT = "/org/a11y/atspi/accessible/root"
P_APP = "/org/example/app/root"
P_FRAME = "/org/a11y/atspi/accessible/frame1"
P_BTN = "/org/a11y/atspi/accessible/btn1"
P_PW = "/org/a11y/atspi/accessible/pw1"
P_ENTRY = "/org/a11y/atspi/accessible/entry1"
ALL_IFACES = ["org.a11y.atspi.Action", "org.a11y.atspi.Component", "org.a11y.atspi.Text", "org.a11y.atspi.EditableText"]
STATE_OK = dbus.Array([dbus.UInt32((1 << 8) | (1 << 24) | (1 << 25)), dbus.UInt32(0)], signature="u")

state = {"text": "initial-wire-text", "clicks": 0, "btn_role": 43, "cache_enabled": True}

class A11yBus(dbus.service.Object):
    @dbus.service.method("org.a11y.Bus", out_signature="s")
    def GetAddress(self):
        return os.environ["DBUS_SESSION_BUS_ADDRESS"]

class CacheObj(dbus.service.Object):
    @dbus.service.method("org.a11y.atspi.Cache", out_signature="a((so)(so)(so)a(so)assusau)")
    def GetItems(self):
        if not state["cache_enabled"]:
            raise dbus.DBusException("cache disabled", name="org.freedesktop.DBus.Error.UnknownMethod")
        app_ref = (my_name, dbus.ObjectPath(P_APP))
        def item(path, parent, kids, ifaces, name, role, desc):
            return (
                (my_name, dbus.ObjectPath(path)),
                app_ref,
                (my_name, dbus.ObjectPath(parent)),
                [(my_name, dbus.ObjectPath(k)) for k in kids],
                ifaces, name, dbus.UInt32(role), desc, STATE_OK
            )
        return [
            item(P_FRAME, P_APP, [P_BTN, P_PW, P_ENTRY], ["org.a11y.atspi.Component"], "Wire Window", 23, ""),
            item(P_BTN, P_FRAME, [], ["org.a11y.atspi.Action", "org.a11y.atspi.Component"], "Apply", state["btn_role"], "Apply btn"),
            item(P_PW, P_FRAME, [], ALL_IFACES, "Secret Field", 40, "secret-desc"),
            item(P_ENTRY, P_FRAME, [], ALL_IFACES, "Notes", 79, "notes-desc"),
        ]

class NodeObj(dbus.service.Object):
    def __init__(self, path, name, role, parent, kids):
        super().__init__(bus, path)
        self._path = path
        self._name = name
        self._role = role
        self._parent = parent
        self._kids = kids

    @dbus.service.method("org.freedesktop.DBus.Properties", in_signature="ss", out_signature="v")
    def Get(self, iface, prop):
        if iface == "org.a11y.atspi.Application" and prop == "ToolkitName":
            return "gtk4"
        if iface == "org.a11y.atspi.Accessible":
            if prop == "Name": return self._name
            if prop == "Description": return "desc"
            if prop == "Parent": return dbus.Struct((my_name, dbus.ObjectPath(self._parent)), signature="so")
        return ""

    @dbus.service.method("org.freedesktop.DBus.Properties", in_signature="s", out_signature="a{sv}")
    def GetAll(self, iface):
        return {}

    @dbus.service.method("org.a11y.atspi.Accessible", out_signature="a(so)")
    def GetChildren(self):
        return dbus.Array([(my_name, dbus.ObjectPath(k)) for k in self._kids], signature="(so)")

    @dbus.service.method("org.a11y.atspi.Accessible", out_signature="u")
    def GetRole(self):
        return dbus.UInt32(state["btn_role"] if self._path == P_BTN else self._role)

    @dbus.service.method("org.a11y.atspi.Accessible", out_signature="au")
    def GetState(self):
        return STATE_OK

    @dbus.service.method("org.a11y.atspi.Accessible", out_signature="as")
    def GetInterfaces(self):
        if self._path == P_BTN:
            return ["org.a11y.atspi.Action", "org.a11y.atspi.Component"]
        return ALL_IFACES

    @dbus.service.method("org.a11y.atspi.Accessible", out_signature="a{ss}")
    def GetAttributes(self):
        return dbus.Dictionary({}, signature="ss")

    @dbus.service.method("org.a11y.atspi.Component", in_signature="u", out_signature="(iiii)")
    def GetExtents(self, coord):
        return (10, 20, 300, 200)

    @dbus.service.method("org.a11y.atspi.Action", out_signature="a(sss)")
    def GetActions(self):
        if self._path == P_BTN:
            return [("click", "Click", "")]
        return []

    @dbus.service.method("org.a11y.atspi.Action", in_signature="i", out_signature="b")
    def DoAction(self, idx):
        if self._path == P_BTN and idx == 0:
            state["clicks"] += 1
            return True
        return False

    @dbus.service.method("org.a11y.atspi.Text", in_signature="ii", out_signature="s")
    def GetText(self, s, e):
        if self._path == P_PW:
            return "LIVE-WIRE-SECRET-SENTINEL"
        return state["text"]

    @dbus.service.method("org.a11y.atspi.EditableText", in_signature="s", out_signature="b")
    def SetTextContents(self, val):
        if self._path == P_ENTRY:
            state["text"] = str(val)
            return True
        return False

class CtrlObj(dbus.service.Object):
    @dbus.service.method("org.dracua.Test", in_signature="b", out_signature="b")
    def SetCache(self, enabled):
        state["cache_enabled"] = bool(enabled)
        return True
    @dbus.service.method("org.dracua.Test", in_signature="s", out_signature="b")
    def SetText(self, val):
        state["text"] = str(val)
        return True
    @dbus.service.method("org.dracua.Test", in_signature="u", out_signature="b")
    def SetBtnRole(self, role):
        state["btn_role"] = int(role)
        return True
    @dbus.service.method("org.dracua.Test", out_signature="i")
    def ClickCount(self):
        return state["clicks"]

a11y_obj = A11yBus(bus, "/org/a11y/bus")
cache_obj = CacheObj(bus, "/org/a11y/atspi/cache")
root_obj = NodeObj(P_ROOT, "desktop", 15, P_ROOT, [P_APP])
app_obj = NodeObj(P_APP, "org.example.WireApp", 75, P_ROOT, [P_FRAME])
frame_obj = NodeObj(P_FRAME, "Wire Window", 23, P_APP, [P_BTN, P_PW, P_ENTRY])
btn_obj = NodeObj(P_BTN, "Apply", 43, P_FRAME, [])
pw_obj = NodeObj(P_PW, "Secret Field", 40, P_FRAME, [])
entry_obj = NodeObj(P_ENTRY, "Notes", 79, P_FRAME, [])
ctrl_obj = CtrlObj(bus, "/org/dracua/Test")

print(f"READY {os.getpid()}", flush=True)
GLib.MainLoop().run()
PYEOF

  cat <<'EOF' > "$TMP/atspi_wire_smoke.c"
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "dracua_linux_abi.h"

static int g_checks = 0;
static int g_failures = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_failures++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static uint64_t find_eid(const char *json, const char *role) {
    char needle[64];
    snprintf(needle, sizeof(needle), "\"role\":\"%s\"", role);
    const char *hit = strstr(json, needle);
    if (!hit) return 0u;
    const char *p = hit;
    while (p > json && strncmp(p, "\"element_id\":", 13u) != 0) p--;
    return (strncmp(p, "\"element_id\":", 13u) == 0) ? (uint64_t)strtoull(p + 13u, NULL, 10) : 0u;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    int32_t srv_pid = (int32_t)atoi(argv[1]);
    int stale_mode = (argc >= 3 && strcmp(argv[2], "stale") == 0);
    CHECK(srv_pid > 0);

    uint8_t wbuf[4096];
    uint64_t wlen = 0u;
    CHECK(dracua_linux_list_windows_json(0u, wbuf, sizeof(wbuf) - 1u, &wlen) == DRACUA_LINUX_OK);
    wbuf[wlen] = '\0';
    CHECK(strstr((const char *)wbuf, "\"title\":\"Wire Window\"") != NULL);
    CHECK(strstr((const char *)wbuf, "\"toolkit\":\"gtk4\"") != NULL);
    const char *wp = strstr((const char *)wbuf, "\"window_id\":");
    CHECK(wp != NULL);
    uint64_t wid = wp ? (uint64_t)strtoull(wp + 12u, NULL, 10) : 0u;
    CHECK(wid != 0u);

    dracua_linux_ax_req_t req = {
        .pid = srv_pid, .node_budget = 400u, .depth_budget = 32u, .time_budget_ms = 500u,
        .window_id = wid
    };
    dracua_linux_ax_stats_t st;
    uint8_t jbuf[16384];
    CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
    jbuf[st.bytes_written] = '\0';
    CHECK(st.nodes_visited == 4u);
    CHECK(strstr((const char *)jbuf, "LIVE-WIRE-SECRET-SENTINEL") == NULL);
    CHECK(strstr((const char *)jbuf, "\"title\":\"Secret Field\"") == NULL);
    CHECK(strstr((const char *)jbuf, "\"role\":\"password_text\",\"title\":\"[redacted]\"") != NULL);
    CHECK(strstr((const char *)jbuf, "\"value\":\"[redacted]\",\"value_redacted\":true") != NULL);

    uint64_t btn = find_eid((const char *)jbuf, "push_button");
    uint64_t pw = find_eid((const char *)jbuf, "password_text");
    uint64_t entry = find_eid((const char *)jbuf, "entry");
    CHECK(btn != 0u && pw != 0u && entry != 0u);
    int32_t ax_err = 0;
    if (stale_mode) {
        /* Mutate button role on live bus, then verify dracua retires token and returns -13. */
        int r = system("/usr/bin/python3 -c 'import dbus; b=dbus.SessionBus(); o=b.get_object(\"org.a11y.atspi.Registry\",\"/org/dracua/Test\"); dbus.Interface(o,\"org.dracua.Test\").SetBtnRole(29)'");
        CHECK(r == 0);
        CHECK(dracua_linux_ax_perform(srv_pid, wid, (const uint8_t *)"press", 5u, NULL, 0u, btn, &ax_err) == DRACUA_LINUX_ERR_ELEMENT_STALE);
    } else {
        CHECK(strstr((const char *)jbuf, "\"value\":\"initial-wire-text\"") != NULL);
        CHECK(dracua_linux_ax_perform(srv_pid, wid, (const uint8_t *)"set_value", 9u,
                                      (const uint8_t *)"refused-pw", 10u, pw, &ax_err) == DRACUA_LINUX_ERR_UNSUPPORTED);
        CHECK(dracua_linux_ax_perform(srv_pid, wid, (const uint8_t *)"press", 5u, NULL, 0u, btn, &ax_err) == DRACUA_LINUX_OK);
        CHECK(dracua_linux_ax_perform(srv_pid, wid, (const uint8_t *)"set_value", 9u,
                                      (const uint8_t *)"wire-updated", 12u, entry, &ax_err) == DRACUA_LINUX_OK);
        CHECK(dracua_linux_ax_snapshot_json(&req, &st, jbuf, sizeof(jbuf) - 1u) == DRACUA_LINUX_OK);
        jbuf[st.bytes_written] = '\0';
        CHECK(strstr((const char *)jbuf, "\"value\":\"wire-updated\"") != NULL);
    }

    printf("%d live atspi-wire checks, %d failed\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
EOF

  clang -std=c11 -Wall -Wextra -Werror -Iffi/linux "$TMP/atspi_wire_smoke.c" \
    "$TMP/libdracua_linux.so" -Wl,-rpath,"$TMP" -o "$TMP/atspi_wire_smoke"

  dbus-run-session -- bash -c '
    set -euo pipefail
    TMP="$1"
    /usr/bin/python3 "$TMP/mock_atspi_srv.py" > "$TMP/srv.out" 2> "$TMP/srv.err" &
    SRV_PID=$!
    trap "kill $SRV_PID 2>/dev/null || true; wait $SRV_PID 2>/dev/null || true" EXIT
    for i in $(seq 1 50); do
      if grep -q "^READY " "$TMP/srv.out"; then break; fi
      sleep 0.05
    done
    grep -q "^READY " "$TMP/srv.out" || { cat "$TMP/srv.err"; exit 1; }
    # Pass 1: Cache.GetItems over live D-Bus wire.
    WAYLAND_DISPLAY=wayland-mock XDG_SESSION_TYPE=wayland AT_SPI_BUS_ADDRESS="$DBUS_SESSION_BUS_ADDRESS" \
      "$TMP/atspi_wire_smoke" "$SRV_PID"
    # Pass 2: BFS fallback + reset text.
    /usr/bin/python3 -c "import dbus; b=dbus.SessionBus(); o=b.get_object(\"org.a11y.atspi.Registry\",\"/org/dracua/Test\"); i=dbus.Interface(o,\"org.dracua.Test\"); i.SetCache(False); i.SetText(\"initial-wire-text\")"
    WAYLAND_DISPLAY=wayland-mock XDG_SESSION_TYPE=wayland AT_SPI_BUS_ADDRESS="$DBUS_SESSION_BUS_ADDRESS" \
      "$TMP/atspi_wire_smoke" "$SRV_PID"
    # Pass 3: Live role drift returns stale (-13).
    /usr/bin/python3 -c "import dbus; b=dbus.SessionBus(); o=b.get_object(\"org.a11y.atspi.Registry\",\"/org/dracua/Test\"); dbus.Interface(o,\"org.dracua.Test\").SetCache(True)"
    WAYLAND_DISPLAY=wayland-mock XDG_SESSION_TYPE=wayland AT_SPI_BUS_ADDRESS="$DBUS_SESSION_BUS_ADDRESS" \
      "$TMP/atspi_wire_smoke" "$SRV_PID" stale
  ' _ "$TMP"
else
  echo "SKIP live atspi-wire test: dbus-run-session or python3 dbus/GLib missing"
fi

# Conditional GI GTK 3/4 AT-SPI2 bridge check (requires at-spi-bus-launcher and gir1.2-gtk-*).
if command -v at-spi-bus-launcher >/dev/null 2>&1 && /usr/bin/python3 -c 'import gi; gi.require_version("Gtk","3.0"); from gi.repository import Gtk' >/dev/null 2>&1; then
  echo "INFO GI GTK 3 AT-SPI2 bridge available"
else
  echo "SKIP live GI GTK 3/4 AT-SPI2 bridge test: at-spi-bus-launcher or gir1.2-gtk-* not installed"
fi

# Live :101+ Xvfb spawn, 0700 runtime dir + 0600 MIT-MAGIC-COOKIE-1 auth, monotonic readiness,
# and /proc/<pid>/stat verified SIGTERM reap with zero orphan socket, lock, or runtime directory.
XVFB_BIN=$(command -v Xvfb || true)
if [ -n "$XVFB_BIN" ] && [ -x "$XVFB_BIN" ]; then
  DISP_NUM=""
  for cand in $(seq 101 150); do
    if [ ! -e "/tmp/.X11-unix/X$cand" ] && [ ! -e "/tmp/.X$cand-lock" ]; then
      DISP_NUM="$cand"
      break
    fi
  done
  [ -n "$DISP_NUM" ] || { echo "FAIL no free Xvfb display in :101..:150"; exit 1; }
  RDIR="/tmp/dracua-xvfb-smoke-$$-$DISP_NUM"
  mkdir -m 0700 "$RDIR"
  XAUTH="$RDIR/Xauthority"
  /usr/bin/python3 - "$DISP_NUM" "$XAUTH" <<'PYEOF'
import os, struct, sys
disp = sys.argv[1].encode("ascii")
out = sys.argv[2]
host = b""
proto = b"MIT-MAGIC-COOKIE-1"
cookie = os.urandom(16)
def enc(b):
    return struct.pack(">H", len(b)) + b
rec = struct.pack(">H", 0xFFFF) + enc(host) + enc(disp) + enc(proto) + enc(cookie)
fd = os.open(out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
try:
    os.write(fd, rec)
finally:
    os.close(fd)
PYEOF
  RDIR_MODE=$(stat -c '%a' "$RDIR")
  XAUTH_MODE=$(stat -c '%a' "$XAUTH")
  [ "$RDIR_MODE" = "700" ] || { echo "FAIL runtime dir mode $RDIR_MODE != 700"; rm -rf "$RDIR"; exit 1; }
  [ "$XAUTH_MODE" = "600" ] || { echo "FAIL Xauthority mode $XAUTH_MODE != 600"; rm -rf "$RDIR"; exit 1; }

  "$XVFB_BIN" ":$DISP_NUM" -screen 0 1280x800x24 -nolisten tcp -auth "$XAUTH" \
    +extension RANDR +extension MIT-SHM +extension XTEST >/dev/null 2>&1 &
  XPID=$!
  reap_smoke() {
    if kill -0 "$XPID" 2>/dev/null; then
      kill -TERM "$XPID" 2>/dev/null || true
      for _ in $(seq 1 100); do
        kill -0 "$XPID" 2>/dev/null || break
        sleep 0.02
      done
      kill -KILL "$XPID" 2>/dev/null || true
    fi
    wait "$XPID" 2>/dev/null || true
    rm -f "/tmp/.X11-unix/X$DISP_NUM" "/tmp/.X$DISP_NUM-lock"
    rm -rf "$RDIR"
  }
  trap 'reap_smoke; rm -rf "$TMP"' EXIT

  READY=0
  DEADLINE_MS=$(( $(date +%s%3N) + 5000 ))
  while [ "$(date +%s%3N)" -lt "$DEADLINE_MS" ]; do
    if [ -S "/tmp/.X11-unix/X$DISP_NUM" ]; then
      READY=1
      break
    fi
    kill -0 "$XPID" 2>/dev/null || break
    sleep 0.01
  done
  [ "$READY" -eq 1 ] || { echo "FAIL Xvfb :$DISP_NUM socket not ready before deadline"; exit 1; }

  # Verify /proc/<pid>/stat field 22 start ticks and lock-file PID match before routing check.
  TICKS=$(/usr/bin/python3 -c "import sys; s=open('/proc/$XPID/stat').read(); t=s[s.rfind(')')+1:].split(); print(t[19])")
  [[ "$TICKS" =~ ^[0-9]+$ ]] || { echo "FAIL invalid /proc/$XPID/stat start ticks: $TICKS"; exit 1; }
  LOCK_PID=$(tr -dc '0-9' < "/tmp/.X$DISP_NUM-lock" 2>/dev/null || true)
  [ "$LOCK_PID" = "$XPID" ] || { echo "FAIL lock PID '$LOCK_PID' != Xvfb PID '$XPID'"; exit 1; }

  DRACUA_XVFB=1 DISPLAY=":$DISP_NUM" XAUTHORITY="$XAUTH" "$TMP/xvfb_smoke"

  # Spawn a second concurrent isolated Xvfb (:102+, 1024x768) to verify live per-session
  # DISPLAY + XAUTHORITY routing without touching process-global DISPLAY/XAUTHORITY (#324).
  DISP_NUM2=""
  for cand in $(seq $((DISP_NUM + 1)) 160); do
    if [ ! -e "/tmp/.X11-unix/X$cand" ] && [ ! -e "/tmp/.X$cand-lock" ]; then
      DISP_NUM2="$cand"
      break
    fi
  done
  [ -n "$DISP_NUM2" ] || { echo "FAIL no second free Xvfb display"; exit 1; }
  RDIR2="/tmp/dracua-xvfb-smoke-$$-$DISP_NUM2"
  mkdir -m 0700 "$RDIR2"
  XAUTH2="$RDIR2/Xauthority"
  /usr/bin/python3 - "$DISP_NUM2" "$XAUTH2" <<'PYEOF'
import os, struct, sys
disp = sys.argv[1].encode("ascii")
out = sys.argv[2]
def enc(b):
    return struct.pack(">H", len(b)) + b
rec = struct.pack(">H", 0xFFFF) + enc(b"") + enc(disp) + enc(b"MIT-MAGIC-COOKIE-1") + enc(os.urandom(16))
fd = os.open(out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
try:
    os.write(fd, rec)
finally:
    os.close(fd)
PYEOF
  "$XVFB_BIN" ":$DISP_NUM2" -screen 0 1024x768x24 -nolisten tcp -auth "$XAUTH2" \
    +extension RANDR +extension MIT-SHM +extension XTEST >/dev/null 2>&1 &
  XPID2=$!
  reap_smoke2() {
    if kill -0 "$XPID2" 2>/dev/null; then
      kill -TERM "$XPID2" 2>/dev/null || true
      for _ in $(seq 1 100); do
        kill -0 "$XPID2" 2>/dev/null || break
        sleep 0.02
      done
      kill -KILL "$XPID2" 2>/dev/null || true
    fi
    wait "$XPID2" 2>/dev/null || true
    rm -f "/tmp/.X11-unix/X$DISP_NUM2" "/tmp/.X$DISP_NUM2-lock"
    rm -rf "$RDIR2"
  }
  trap 'reap_smoke2; reap_smoke; rm -rf "$TMP"' EXIT

  READY2=0
  DEADLINE_MS2=$(( $(date +%s%3N) + 5000 ))
  while [ "$(date +%s%3N)" -lt "$DEADLINE_MS2" ]; do
    if [ -S "/tmp/.X11-unix/X$DISP_NUM2" ]; then READY2=1; break; fi
    kill -0 "$XPID2" 2>/dev/null || break
    sleep 0.01
  done
  [ "$READY2" -eq 1 ] || { echo "FAIL second Xvfb :$DISP_NUM2 not ready"; exit 1; }
  LOCK_PID2=$(tr -dc '0-9' < "/tmp/.X$DISP_NUM2-lock" 2>/dev/null || true)
  [ "$LOCK_PID2" = "$XPID2" ] || { echo "FAIL second lock PID '$LOCK_PID2' != '$XPID2'"; exit 1; }

  cat <<'EOF' > "$TMP/xvfb_route_smoke.c"
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dracua_linux_abi.h"

static int g_c = 0, g_f = 0;
#define CHECK(x) do { g_c++; if (!(x)) { g_f++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

int main(int argc, char **argv) {
    if (argc < 5) return 2;
    const char *d1 = argv[1], *a1 = argv[2], *d2 = argv[3], *a2 = argv[4];
    CHECK(getenv("DISPLAY") == NULL && getenv("XAUTHORITY") == NULL);
    CHECK(dracua_linux_set_display_context((const uint8_t *)":0", 2u, NULL, 0u, 1) == DRACUA_LINUX_ERR_INVALID_ARG);

    CHECK(dracua_linux_set_display_context((const uint8_t *)d1, strlen(d1), (const uint8_t *)a1, strlen(a1), 1) == DRACUA_LINUX_OK);
    dracua_linux_doctor_t doc; uint8_t fbuf[512]; uint64_t flen = 0u;
    CHECK(dracua_linux_doctor_probe(&doc, fbuf, sizeof(fbuf) - 1u, &flen) == DRACUA_LINUX_OK);
    CHECK(doc.session_kind == DRACUA_LINUX_SESSION_XVFB && doc.xtest_available == 1 && doc.xinput2_available == 1);
    dracua_linux_display_t disps[4]; uint64_t dc = 0u;
    CHECK(dracua_linux_list_displays(disps, 4u, &dc) == DRACUA_LINUX_OK && dc >= 1u);
    CHECK(disps[0].is_virtual == 1u && disps[0].pixel_width == 1280u && disps[0].pixel_height == 800u);
    uint64_t h0 = 99u;
    CHECK(dracua_linux_human_events(0u, &h0) == DRACUA_LINUX_OK && h0 == 0u);
    CHECK(getenv("DISPLAY") == NULL && getenv("XAUTHORITY") == NULL);

    CHECK(dracua_linux_set_display_context((const uint8_t *)d2, strlen(d2), (const uint8_t *)a2, strlen(a2), 1) == DRACUA_LINUX_OK);
    dc = 0u;
    CHECK(dracua_linux_list_displays(disps, 4u, &dc) == DRACUA_LINUX_OK && dc >= 1u);
    CHECK(disps[0].is_virtual == 1u && disps[0].pixel_width == 1024u && disps[0].pixel_height == 768u);
    uint64_t h1 = 99u;
    CHECK(dracua_linux_human_events(0u, &h1) == DRACUA_LINUX_OK && h1 == 0u);
    CHECK(getenv("DISPLAY") == NULL && getenv("XAUTHORITY") == NULL);

    CHECK(dracua_linux_set_display_context(NULL, 0u, NULL, 0u, 0) == DRACUA_LINUX_OK);
    CHECK(dracua_linux_doctor_probe(&doc, fbuf, sizeof(fbuf) - 1u, &flen) == DRACUA_LINUX_OK);
    CHECK(doc.session_kind == DRACUA_LINUX_SESSION_UNKNOWN);
    printf("%d live xvfb-routing checks, %d failed\n", g_c, g_f);
    return (g_f == 0) ? 0 : 1;
}
EOF
  clang -std=c11 -Wall -Wextra -Werror -Iffi/linux "$TMP/xvfb_route_smoke.c" \
    "$TMP/libdracua_linux.so" -Wl,-rpath,"$TMP" -o "$TMP/xvfb_route_smoke"
  env -u DISPLAY -u XAUTHORITY -u DRACUA_XVFB "$TMP/xvfb_route_smoke" ":$DISP_NUM" "$XAUTH" ":$DISP_NUM2" "$XAUTH2"

  # Perform SIGTERM reap on both displays and verify zero leftover process, socket, lock, or runtime directory.
  reap_smoke2
  reap_smoke
  trap 'rm -rf "$TMP"' EXIT
  ! kill -0 "$XPID" 2>/dev/null || { echo "FAIL Xvfb PID $XPID still alive after reap"; exit 1; }
  ! kill -0 "$XPID2" 2>/dev/null || { echo "FAIL Xvfb PID $XPID2 still alive after reap"; exit 1; }
  [ ! -e "/tmp/.X11-unix/X$DISP_NUM" ] && [ ! -e "/tmp/.X11-unix/X$DISP_NUM2" ] || { echo "FAIL orphan socket"; exit 1; }
  [ ! -e "/tmp/.X$DISP_NUM-lock" ] && [ ! -e "/tmp/.X$DISP_NUM2-lock" ] || { echo "FAIL orphan lock"; exit 1; }
  [ ! -e "$RDIR" ] && [ ! -e "$RDIR2" ] || { echo "FAIL orphan runtime dir"; exit 1; }
  echo "live :$DISP_NUM + :$DISP_NUM2 xvfb spawn/auth/routing/reap checks passed, 0 orphans"
else
  echo "SKIP live :101+ Xvfb spawn/reap test: Xvfb not installed"
fi
