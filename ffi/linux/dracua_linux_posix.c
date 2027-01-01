/*
 * dracua Linux POSIX/runtime backend (compiled on __linux__ only).
 *
 * Links ONLY libc, libdl, and libpthread (-pthread, zero $ORIGIN).
 * Every optional desktop library loads lazily once via pthread_once + dlopen/dlsym:
 * - libdbus-1.so.3       : AT-SPI2 & XDG Portals
 * - libpipewire-0.3.so.0 : Wayland ScreenCast PipeWire MemFd frame probe/capture
 * - libei.so.1           : Wayland RemoteDesktop v2 EIS input channel
 * - libX11.so.6          : X11 / Xvfb windowing, geometry, and fallback image reads
 * - libXtst.so.6         : X11 / Xvfb XTest foreground/scoped input
 * - libXi.so.6           : XInput2 raw human input monitoring (excluding XTest slaves)
 * - libXrandr.so.2       : RandR display enumeration
 *
 * Missing shared libraries fail closed with DRACUA_LINUX_ERR_DLOPEN_MISSING (-45).
 * No doctor or read call ever prompts or activates D-Bus services.
 */
/* glibc hides clock_gettime, nanosleep, and pipe under strict -std=c11 unless POSIX is asked for. */
#if defined(__linux__) && !defined(_GNU_SOURCE) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "dracua_linux_runtime.h"

#if defined(__linux__) || defined(DRACUA_LINUX_TEST_POSIX_MOCK)

#ifndef DRACUA_LINUX_TEST_POSIX_MOCK
#include <dlfcn.h>
#endif
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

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
static int dracua_mock_setenv(const char *name, const char *value, int overwrite);
static int dracua_mock_unsetenv(const char *name);
#define dlopen dracua_mock_dlopen
#define dlsym dracua_mock_dlsym
#define getenv dracua_mock_getenv
#define setenv dracua_mock_setenv
#define unsetenv dracua_mock_unsetenv
#endif

#define DRACUA_X11_GENERIC_EVENT 35
#define DRACUA_XI_ALL_DEVICES 0
#define DRACUA_XI_ALL_MASTER_DEVICES 1
#define DRACUA_XI_SLAVE_POINTER 3
#define DRACUA_XI_SLAVE_KEYBOARD 4
#define DRACUA_XI_HIERARCHY_CHANGED 11
#define DRACUA_XI_RAW_KEY_PRESS 13
#define DRACUA_XI_RAW_BUTTON_PRESS 15

#define DRACUA_XI_SET_MASK(ptr, ev) \
    (((unsigned char *)(ptr))[(ev) >> 3] |= (unsigned char)(1u << ((ev) & 7)))

#define DRACUA_XTEST_EXCLUDE_CAP 64u
#define DRACUA_HUMAN_WIN_CAP 64u
#define DRACUA_X11_DRAG_STEPS 8
#define DRACUA_X11_FRAME_SETTLE_MS 250
#define DRACUA_X11_FRAME_POLL_MS 5

typedef struct dracua_display_ctx {
    int32_t active;
    int32_t is_xvfb;
    char display[64];
    char xauthority[512];
} dracua_display_ctx_t;

typedef struct dracua_human_win_slot {
    uint64_t window_id;
    uint64_t count;
    uint64_t stamp;
} dracua_human_win_slot_t;

typedef struct dracua_human_monitor {
    pthread_t thread;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int thread_running;
    int start_done;
    int start_ok;
    int wake_pipe[2];
    int xtest_ids[DRACUA_XTEST_EXCLUDE_CAP];
    size_t xtest_id_count;
} dracua_human_monitor_t;

static pthread_once_t g_dl_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_mon_lifecycle_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_x11_open_mu = PTHREAD_MUTEX_INITIALIZER;
DRACUA_LINUX_RUNTIME_INTERNAL pthread_mutex_t g_state_mu = PTHREAD_MUTEX_INITIALIZER;
DRACUA_LINUX_RUNTIME_INTERNAL dracua_dbus_api_t g_dbus;
DRACUA_LINUX_RUNTIME_INTERNAL dracua_x11_api_t g_x11;
DRACUA_LINUX_RUNTIME_INTERNAL dracua_pw_api_t g_pw;
DRACUA_LINUX_RUNTIME_INTERNAL dracua_linux_portal_lifecycle_t g_portal_lc;
DRACUA_LINUX_RUNTIME_INTERNAL dracua_linux_id_table_t g_id_table;
static dracua_display_ctx_t g_display_ctx;
static int32_t g_state_initialized = 0;
static int32_t g_human_monitor_active = 0;
static uint64_t g_human_event_counter = 0u;
static uint64_t g_unattributed_human_events = 0u;
static uint64_t g_human_win_evicted_base = 0u;
static uint64_t g_human_win_clock = 0u;
static dracua_human_win_slot_t g_human_win_slots[DRACUA_HUMAN_WIN_CAP];
static dracua_human_monitor_t g_mon = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
    .cv = PTHREAD_COND_INITIALIZER,
    .wake_pipe = {-1, -1},
};

/* Thread-local so background XInput2 monitor errors never race with caller-thread X11 calls. */
DRACUA_LINUX_RUNTIME_INTERNAL _Thread_local volatile int32_t g_x11_last_error = 0;

DRACUA_LINUX_RUNTIME_INTERNAL int dracua_x11_nonfatal_error_handler(X11Display *dpy, void *ev) {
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

static int dracua_ascii_contains_ci_local(const char *haystack, const char *needle) {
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

/* ---------------------------------------------------------------- dynamic string builder */

DRACUA_LINUX_RUNTIME_INTERNAL void dracua_secure_zero(void *ptr, size_t len) {
    if (ptr == NULL || len == 0u) {
        return;
    }
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static void dracua_sb_reserve(dracua_strbuf_t *sb, size_t extra) {
    if (sb->oom) {
        return;
    }
    if (extra > SIZE_MAX - sb->len - 1u) {
        sb->oom = 1;
        return;
    }
    size_t need = sb->len + extra + 1u;
    if (need <= sb->cap) {
        return;
    }
    size_t next = (sb->cap == 0u) ? 1024u : sb->cap;
    while (next < need) {
        if (next > SIZE_MAX / 2u) {
            next = need;
            break;
        }
        next *= 2u;
    }
    char *grown = (char *)realloc(sb->data, next);
    if (grown == NULL) {
        sb->oom = 1;
        return;
    }
    sb->data = grown;
    sb->cap = next;
}

DRACUA_LINUX_RUNTIME_INTERNAL void dracua_sb_append_len(dracua_strbuf_t *sb, const char *s,
                                                        size_t n) {
    if (n == 0u || sb->oom) {
        return;
    }
    dracua_sb_reserve(sb, n);
    if (sb->oom) {
        return;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

DRACUA_LINUX_RUNTIME_INTERNAL void dracua_sb_append(dracua_strbuf_t *sb, const char *s) {
    if (s != NULL) {
        dracua_sb_append_len(sb, s, strlen(s));
    }
}

DRACUA_LINUX_RUNTIME_INTERNAL void dracua_sb_append_char(dracua_strbuf_t *sb, char c) {
    dracua_sb_append_len(sb, &c, 1u);
}

/* ---------------------------------------------------------------- UTF-8 / Latin-1 helpers */

static size_t dracua_utf8_seq_len(const unsigned char *src, size_t n) {
    if (src == NULL || n == 0u) {
        return 0u;
    }
    unsigned char b0 = src[0];
    if (b0 < 0x80u) {
        return 1u;
    }
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        return (n >= 2u && (src[1] & 0xC0u) == 0x80u) ? 2u : 0u;
    }
    if (b0 == 0xE0u) {
        return (n >= 3u && src[1] >= 0xA0u && src[1] <= 0xBFu && (src[2] & 0xC0u) == 0x80u) ? 3u
                                                                                           : 0u;
    }
    if ((b0 >= 0xE1u && b0 <= 0xECu) || b0 == 0xEEu || b0 == 0xEFu) {
        return (n >= 3u && (src[1] & 0xC0u) == 0x80u && (src[2] & 0xC0u) == 0x80u) ? 3u : 0u;
    }
    if (b0 == 0xEDu) {
        return (n >= 3u && src[1] >= 0x80u && src[1] <= 0x9Fu && (src[2] & 0xC0u) == 0x80u) ? 3u
                                                                                           : 0u;
    }
    if (b0 == 0xF0u) {
        return (n >= 4u && src[1] >= 0x90u && src[1] <= 0xBFu && (src[2] & 0xC0u) == 0x80u &&
                (src[3] & 0xC0u) == 0x80u)
                   ? 4u
                   : 0u;
    }
    if (b0 >= 0xF1u && b0 <= 0xF3u) {
        return (n >= 4u && (src[1] & 0xC0u) == 0x80u && (src[2] & 0xC0u) == 0x80u &&
                (src[3] & 0xC0u) == 0x80u)
                   ? 4u
                   : 0u;
    }
    if (b0 == 0xF4u) {
        return (n >= 4u && src[1] >= 0x80u && src[1] <= 0x8Fu && (src[2] & 0xC0u) == 0x80u &&
                (src[3] & 0xC0u) == 0x80u)
                   ? 4u
                   : 0u;
    }
    return 0u;
}

static size_t dracua_copy_latin1_to_utf8(const unsigned char *src, size_t src_len, char *out,
                                         size_t cap) {
    if (out == NULL || cap == 0u) {
        return 0u;
    }
    size_t max_w = cap - 1u;
    size_t w = 0u;
    if (src != NULL) {
        for (size_t i = 0u; i < src_len; i++) {
            unsigned char b = src[i];
            if (b < 0x80u) {
                if (w + 1u > max_w) {
                    break;
                }
                out[w++] = (char)b;
            } else {
                if (w + 2u > max_w) {
                    break;
                }
                out[w++] = (char)(0xC0u | (b >> 6));
                out[w++] = (char)(0x80u | (b & 0x3Fu));
            }
        }
    }
    out[w] = '\0';
    return w;
}

static size_t dracua_trim_truncated_utf8_tail(const unsigned char *src, size_t len) {
    if (src == NULL || len == 0u) {
        return 0u;
    }
    size_t back = 0u;
    while (back < len && back < 3u && (src[len - 1u - back] & 0xC0u) == 0x80u) {
        back++;
    }
    if (back < len) {
        size_t start = len - 1u - back;
        unsigned char lead = src[start];
        size_t need = 0u;
        if (lead >= 0xC2u && lead <= 0xDFu) {
            need = 2u;
        } else if (lead >= 0xE0u && lead <= 0xEFu) {
            need = 3u;
        } else if (lead >= 0xF0u && lead <= 0xF4u) {
            need = 4u;
        }
        if (need > 0u && (len - start) < need) {
            int valid_prefix = 1;
            if (len - start >= 2u) {
                unsigned char b1 = src[start + 1u];
                if ((lead == 0xE0u && (b1 < 0xA0u || b1 > 0xBFu)) ||
                    (lead == 0xEDu && (b1 < 0x80u || b1 > 0x9Fu)) ||
                    (lead == 0xF0u && (b1 < 0x90u || b1 > 0xBFu)) ||
                    (lead == 0xF4u && (b1 < 0x80u || b1 > 0x8Fu))) {
                    valid_prefix = 0;
                }
            }
            if (valid_prefix) {
                return start;
            }
        }
    }
    return len;
}

static size_t dracua_copy_utf8_sanitized(const unsigned char *src, size_t src_len, char *out,
                                         size_t cap) {
    if (out == NULL || cap == 0u) {
        return 0u;
    }
    size_t max_w = cap - 1u;
    size_t w = 0u;
    size_t i = 0u;
    while (src != NULL && i < src_len) {
        size_t seq = dracua_utf8_seq_len(src + i, src_len - i);
        if (seq > 0u) {
            if (w + seq > max_w) {
                break;
            }
            memcpy(out + w, src + i, seq);
            w += seq;
            i += seq;
        } else {
            if (w + 3u > max_w) {
                break;
            }
            out[w++] = (char)0xEFu;
            out[w++] = (char)0xBFu;
            out[w++] = (char)0xBDu;
            i++;
        }
    }
    out[w] = '\0';
    return w;
}

DRACUA_LINUX_RUNTIME_INTERNAL void dracua_sb_append_json_str(dracua_strbuf_t *sb, const char *s,
                                                             size_t n) {
    dracua_sb_append_char(sb, '"');
    if (s != NULL) {
        size_t i = 0u;
        while (i < n && !sb->oom) {
            unsigned char c = (unsigned char)s[i];
            switch (c) {
                case '"': dracua_sb_append_len(sb, "\\\"", 2u); i++; break;
                case '\\': dracua_sb_append_len(sb, "\\\\", 2u); i++; break;
                case '\b': dracua_sb_append_len(sb, "\\b", 2u); i++; break;
                case '\f': dracua_sb_append_len(sb, "\\f", 2u); i++; break;
                case '\n': dracua_sb_append_len(sb, "\\n", 2u); i++; break;
                case '\r': dracua_sb_append_len(sb, "\\r", 2u); i++; break;
                case '\t': dracua_sb_append_len(sb, "\\t", 2u); i++; break;
                default:
                    if (c < 0x20u) {
                        char esc[7];
                        snprintf(esc, sizeof(esc), "\\u%04x", (unsigned int)c);
                        dracua_sb_append_len(sb, esc, 6u);
                        i++;
                    } else if (c < 0x80u) {
                        dracua_sb_append_char(sb, (char)c);
                        i++;
                    } else {
                        size_t seq = dracua_utf8_seq_len((const unsigned char *)s + i, n - i);
                        if (seq > 0u) {
                            dracua_sb_append_len(sb, s + i, seq);
                            i += seq;
                        } else {
                            dracua_sb_append_len(sb, "\xEF\xBF\xBD", 3u);
                            i++;
                        }
                    }
                    break;
            }
        }
    }
    dracua_sb_append_char(sb, '"');
}

DRACUA_LINUX_RUNTIME_INTERNAL void dracua_sb_free(dracua_strbuf_t *sb) {
    free(sb->data);
    sb->data = NULL;
    sb->len = 0u;
    sb->cap = 0u;
}

/* ---------------------------------------------------------------- library loader */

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
        *(void **)&g_dbus.message_get_type = dracua_sym(g_dbus.handle, "dbus_message_get_type");
        *(void **)&g_dbus.message_unref = dracua_sym(g_dbus.handle, "dbus_message_unref");
        *(void **)&g_dbus.message_iter_init = dracua_sym(g_dbus.handle, "dbus_message_iter_init");
        *(void **)&g_dbus.message_iter_get_arg_type =
            dracua_sym(g_dbus.handle, "dbus_message_iter_get_arg_type");
        *(void **)&g_dbus.message_iter_get_element_type =
            dracua_sym(g_dbus.handle, "dbus_message_iter_get_element_type");
        *(void **)&g_dbus.message_iter_get_basic =
            dracua_sym(g_dbus.handle, "dbus_message_iter_get_basic");
        *(void **)&g_dbus.message_iter_recurse =
            dracua_sym(g_dbus.handle, "dbus_message_iter_recurse");
        *(void **)&g_dbus.message_iter_next = dracua_sym(g_dbus.handle, "dbus_message_iter_next");
        *(void **)&g_dbus.message_iter_get_fixed_array =
            dracua_sym(g_dbus.handle, "dbus_message_iter_get_fixed_array");
        *(void **)&g_dbus.bus_add_match = dracua_sym(g_dbus.handle, "dbus_bus_add_match");
        *(void **)&g_dbus.connection_read_write =
            dracua_sym(g_dbus.handle, "dbus_connection_read_write");
        *(void **)&g_dbus.connection_pop_message =
            dracua_sym(g_dbus.handle, "dbus_connection_pop_message");
        *(void **)&g_dbus.message_is_signal = dracua_sym(g_dbus.handle, "dbus_message_is_signal");
        *(void **)&g_dbus.message_get_path = dracua_sym(g_dbus.handle, "dbus_message_get_path");
        *(void **)&g_dbus.message_iter_init_append =
            dracua_sym(g_dbus.handle, "dbus_message_iter_init_append");
        *(void **)&g_dbus.message_iter_open_container =
            dracua_sym(g_dbus.handle, "dbus_message_iter_open_container");
        *(void **)&g_dbus.message_iter_close_container =
            dracua_sym(g_dbus.handle, "dbus_message_iter_close_container");
        *(void **)&g_dbus.message_iter_append_basic =
            dracua_sym(g_dbus.handle, "dbus_message_iter_append_basic");

        if (g_dbus.error_init && g_dbus.error_free && g_dbus.error_is_set &&
            g_dbus.bus_get_private && g_dbus.connection_set_exit_on_disconnect &&
            g_dbus.connection_close && g_dbus.connection_unref &&
            g_dbus.message_new_method_call && g_dbus.message_set_auto_start &&
            g_dbus.message_append_args && g_dbus.connection_send_with_reply_and_block &&
            g_dbus.message_unref && g_dbus.message_iter_init && g_dbus.message_iter_get_arg_type &&
            g_dbus.message_iter_get_basic && g_dbus.message_iter_recurse &&
            g_dbus.message_iter_next) {
            g_dbus.loaded = 1;
        }
    }

    /* libX11.so.6 */
    g_x11.handle_x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
    if (g_x11.handle_x11 != NULL) {
        *(void **)&g_x11.init_threads = dracua_sym(g_x11.handle_x11, "XInitThreads");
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
        *(void **)&g_x11.query_tree = dracua_sym(g_x11.handle_x11, "XQueryTree");
        *(void **)&g_x11.query_extension = dracua_sym(g_x11.handle_x11, "XQueryExtension");
        *(void **)&g_x11.connection_number = dracua_sym(g_x11.handle_x11, "XConnectionNumber");
        *(void **)&g_x11.pending = dracua_sym(g_x11.handle_x11, "XPending");
        *(void **)&g_x11.next_event = dracua_sym(g_x11.handle_x11, "XNextEvent");
        *(void **)&g_x11.get_event_data = dracua_sym(g_x11.handle_x11, "XGetEventData");
        *(void **)&g_x11.free_event_data = dracua_sym(g_x11.handle_x11, "XFreeEventData");
        *(void **)&g_x11.display_keycodes = dracua_sym(g_x11.handle_x11, "XDisplayKeycodes");
        *(void **)&g_x11.get_keyboard_mapping =
            dracua_sym(g_x11.handle_x11, "XGetKeyboardMapping");
        *(void **)&g_x11.get_image = dracua_sym(g_x11.handle_x11, "XGetImage");
        *(void **)&g_x11.free_pixmap = dracua_sym(g_x11.handle_x11, "XFreePixmap");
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
            if (g_x11.init_threads != NULL) {
                (void)g_x11.init_threads();
            }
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
        *(void **)&g_x11.xi_query_device = dracua_sym(g_x11.handle_xi, "XIQueryDevice");
        *(void **)&g_x11.xi_free_device_info = dracua_sym(g_x11.handle_xi, "XIFreeDeviceInfo");
        *(void **)&g_x11.xi_select_events = dracua_sym(g_x11.handle_xi, "XISelectEvents");
        if (g_x11.xi_query_version != NULL) {
            g_x11.loaded_xi = 1;
        }
        if (g_x11.loaded_x11 && g_x11.xi_query_version && g_x11.xi_query_device &&
            g_x11.xi_free_device_info && g_x11.xi_select_events && g_x11.query_extension &&
            g_x11.connection_number && g_x11.pending && g_x11.next_event &&
            g_x11.get_event_data && g_x11.free_event_data) {
            g_x11.loaded_xi_monitor = 1;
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

    /* libXext.so.6 (MIT-SHM fast capture path) */
    g_x11.handle_xext = dlopen("libXext.so.6", RTLD_NOW | RTLD_LOCAL);
    if (g_x11.handle_xext != NULL) {
        *(void **)&g_x11.xshm_query_extension =
            dracua_sym(g_x11.handle_xext, "XShmQueryExtension");
        *(void **)&g_x11.xshm_create_image = dracua_sym(g_x11.handle_xext, "XShmCreateImage");
        *(void **)&g_x11.xshm_attach = dracua_sym(g_x11.handle_xext, "XShmAttach");
        *(void **)&g_x11.xshm_detach = dracua_sym(g_x11.handle_xext, "XShmDetach");
        *(void **)&g_x11.xshm_get_image = dracua_sym(g_x11.handle_xext, "XShmGetImage");
        if (g_x11.xshm_query_extension && g_x11.xshm_create_image && g_x11.xshm_attach &&
            g_x11.xshm_detach && g_x11.xshm_get_image) {
            g_x11.loaded_xshm = 1;
        }
    }

    /* libXcomposite.so.1 (offscreen window pixmap capture) */
    g_x11.handle_xcomp = dlopen("libXcomposite.so.1", RTLD_NOW | RTLD_LOCAL);
    if (g_x11.handle_xcomp != NULL) {
        *(void **)&g_x11.xcomp_query_extension =
            dracua_sym(g_x11.handle_xcomp, "XCompositeQueryExtension");
        *(void **)&g_x11.xcomp_redirect_window =
            dracua_sym(g_x11.handle_xcomp, "XCompositeRedirectWindow");
        *(void **)&g_x11.xcomp_unredirect_window =
            dracua_sym(g_x11.handle_xcomp, "XCompositeUnredirectWindow");
        *(void **)&g_x11.xcomp_name_window_pixmap =
            dracua_sym(g_x11.handle_xcomp, "XCompositeNameWindowPixmap");
        if (g_x11.xcomp_query_extension && g_x11.xcomp_redirect_window &&
            g_x11.xcomp_unredirect_window && g_x11.xcomp_name_window_pixmap) {
            g_x11.loaded_xcomp = 1;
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

static int32_t dracua_detect_session_kind_locked(void) {
    if (g_display_ctx.active != 0) {
        return dracua_linux_classify_session(NULL, g_display_ctx.display, "x11",
                                             g_display_ctx.is_xvfb);
    }
    const char *wl = getenv("WAYLAND_DISPLAY");
    const char *x11 = getenv("DISPLAY");
    const char *xdg = getenv("XDG_SESSION_TYPE");
    const char *xvfb_env = getenv("DRACUA_XVFB");
    int32_t is_xvfb = (xvfb_env != NULL && strcmp(xvfb_env, "1") == 0) ? 1 : 0;
    return dracua_linux_classify_session(wl, x11, xdg, is_xvfb);
}

DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_detect_session_kind(void) {
    pthread_mutex_lock(&g_state_mu);
    int32_t kind = dracua_detect_session_kind_locked();
    pthread_mutex_unlock(&g_state_mu);
    return kind;
}

DRACUA_LINUX_RUNTIME_INTERNAL X11Display *dracua_x11_open_display(void) {
    if (!g_x11.loaded_x11 || g_x11.open_display == NULL) {
        return NULL;
    }
    pthread_mutex_lock(&g_state_mu);
    dracua_display_ctx_t ctx = g_display_ctx;
    pthread_mutex_unlock(&g_state_mu);

    pthread_mutex_lock(&g_x11_open_mu);
    X11Display *dpy = NULL;
    if (ctx.active != 0) {
        if (ctx.xauthority[0] != '\0') {
            char saved_xauth[512];
            int had_saved = 0;
            const char *prev = getenv("XAUTHORITY");
            if (prev != NULL) {
                size_t plen = strlen(prev);
                if (plen < sizeof(saved_xauth)) {
                    memcpy(saved_xauth, prev, plen + 1u);
                    had_saved = 1;
                }
            }
            (void)setenv("XAUTHORITY", ctx.xauthority, 1);
            dpy = g_x11.open_display(ctx.display);
            if (had_saved) {
                (void)setenv("XAUTHORITY", saved_xauth, 1);
            } else {
                (void)unsetenv("XAUTHORITY");
            }
        } else {
            dpy = g_x11.open_display(ctx.display);
        }
    } else {
        dpy = g_x11.open_display(NULL);
    }
    pthread_mutex_unlock(&g_x11_open_mu);
    return dpy;
}

DRACUA_LINUX_RUNTIME_INTERNAL void dracua_ensure_runtime_init(void) {
    pthread_once(&g_dl_once, dracua_load_libs_once);
    pthread_mutex_lock(&g_state_mu);
    if (!g_state_initialized) {
        int32_t kind = dracua_detect_session_kind_locked();
        dracua_linux_portal_lifecycle_init(&g_portal_lc, kind);
        dracua_linux_id_table_init(&g_id_table);
        g_state_initialized = 1;
    }
    pthread_mutex_unlock(&g_state_mu);
}

/* ---------------------------------------------------------------- X11 property helpers */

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

static X11Window dracua_x11_active_window(X11Display *dpy, X11Window root) {
    X11Atom a_active = g_x11.intern_atom(dpy, "_NET_ACTIVE_WINDOW", 1);
    if (a_active == 0ul) {
        return 0ul;
    }
    X11Atom at = 0ul;
    int af = 0;
    unsigned long an = 0ul, aa = 0ul;
    unsigned char *ap = NULL;
    g_x11_last_error = 0;
    int arc =
        g_x11.get_window_property(dpy, root, a_active, 0l, 1l, 0, 0ul, &at, &af, &an, &aa, &ap);
    X11Window active = 0ul;
    if (arc == 0 && ap != NULL && af == 32 && an >= 1ul && g_x11_last_error == 0) {
        active = *(const X11Window *)ap;
    }
    if (ap != NULL) {
        g_x11.free_mem(ap);
    }
    return active;
}

/* Decode X11 text property bytes into valid UTF-8. Per ICCCM, STRING-typed properties
 * (such as WM_NAME when _NET_WM_NAME is absent) use Latin-1, so mislabeled UTF-8 bytes
 * stored inside a STRING-typed WM_NAME decode validly as Latin-1 (e.g., "cafÃ©"). */
static size_t dracua_decode_x11_prop_bytes(X11Display *dpy, X11Atom prop_type,
                                           const unsigned char *src, size_t src_len,
                                           unsigned long bytes_after, char *out, size_t cap) {
    if (out == NULL || cap == 0u) {
        return 0u;
    }
    out[0] = '\0';
    if (src == NULL || src_len == 0u) {
        return 0u;
    }
    X11Atom a_string = (dpy != NULL && g_x11.intern_atom != NULL)
                           ? g_x11.intern_atom(dpy, "STRING", 1)
                           : 0ul;
    if (prop_type == 31ul || (a_string != 0ul && prop_type == a_string)) {
        return dracua_copy_latin1_to_utf8(src, src_len, out, cap);
    }
    size_t effective_len =
        (bytes_after > 0ul) ? dracua_trim_truncated_utf8_tail(src, src_len) : src_len;
    return dracua_copy_utf8_sanitized(src, effective_len, out, cap);
}

static size_t dracua_x11_read_text_prop(X11Display *dpy, X11Window win, const char *atom_name,
                                        char *out, size_t cap) {
    if (out == NULL || cap == 0u) {
        return 0u;
    }
    out[0] = '\0';
    X11Atom atom = g_x11.intern_atom(dpy, atom_name, 1);
    if (atom == 0ul) {
        return 0u;
    }
    X11Atom pt = 0ul;
    int pf = 0;
    unsigned long pn = 0ul, pa = 0ul;
    unsigned char *pp = NULL;
    g_x11_last_error = 0;
    int rc = g_x11.get_window_property(dpy, win, atom, 0l, 1024l, 0, 0ul, &pt, &pf, &pn, &pa, &pp);
    size_t len = 0u;
    if (rc == 0 && pp != NULL && pf == 8 && pn > 0ul && g_x11_last_error == 0) {
        size_t raw_len = (size_t)pn;
        while (raw_len > 0u && pp[raw_len - 1u] == '\0') {
            raw_len--;
        }
        if (raw_len > 0u) {
            unsigned long eff_after = (raw_len == (size_t)pn) ? pa : 0ul;
            len = dracua_decode_x11_prop_bytes(dpy, pt, pp, raw_len, eff_after, out, cap);
        }
    }
    if (pp != NULL) {
        g_x11.free_mem(pp);
    }
    return len;
}

/*
 * Reads a 32-bit 4-cardinal extents property [left, right, top, bottom] such as
 * _NET_FRAME_EXTENTS or _GTK_FRAME_EXTENTS without over-reading non-32-bit buffers.
 */
static int dracua_x11_read_cardinal4_extents(X11Display *dpy, X11Window win,
                                             const char *atom_name, long out[4]) {
    out[0] = 0;
    out[1] = 0;
    out[2] = 0;
    out[3] = 0;
    X11Atom a_ext = g_x11.intern_atom(dpy, atom_name, 1);
    if (a_ext == 0ul) {
        return 0;
    }
    X11Atom et = 0ul;
    int ef = 0;
    unsigned long en = 0ul, ea = 0ul;
    unsigned char *ep = NULL;
    g_x11_last_error = 0;
    int erc = g_x11.get_window_property(dpy, win, a_ext, 0l, 4l, 0, 0ul, &et, &ef, &en, &ea, &ep);
    int ok = 0;
    if (erc == 0 && ep != NULL && ef == 32 && en >= 4ul && g_x11_last_error == 0) {
        const long *vals = (const long *)ep;
        if (vals[0] >= 0 && vals[1] >= 0 && vals[2] >= 0 && vals[3] >= 0 &&
            vals[0] <= INT_MAX && vals[1] <= INT_MAX && vals[2] <= INT_MAX &&
            vals[3] <= INT_MAX) {
            out[0] = vals[0];
            out[1] = vals[1];
            out[2] = vals[2];
            out[3] = vals[3];
            ok = 1;
        }
    }
    if (ep != NULL) {
        g_x11.free_mem(ep);
    }
    return ok;
}

DRACUA_LINUX_RUNTIME_INTERNAL int dracua_x11_window_info(uint64_t window_id, long *out_pid, int *ox,
                                                         int *oy, int *ow, int *oh,
                                                         int out_gtk_ext[4], int *out_has_gtk_ext,
                                                         char *title, size_t title_cap) {
    if (out_pid != NULL) *out_pid = 0;
    if (ox != NULL) *ox = 0;
    if (oy != NULL) *oy = 0;
    if (ow != NULL) *ow = 0;
    if (oh != NULL) *oh = 0;
    if (out_gtk_ext != NULL) {
        out_gtk_ext[0] = 0;
        out_gtk_ext[1] = 0;
        out_gtk_ext[2] = 0;
        out_gtk_ext[3] = 0;
    }
    if (out_has_gtk_ext != NULL) *out_has_gtk_ext = 0;
    if (title != NULL && title_cap > 0u) title[0] = '\0';

    if (window_id == 0u || !g_x11.loaded_x11) {
        return 0;
    }
    X11Display *dpy = dracua_x11_open_display();
    if (dpy == NULL) {
        return 0;
    }
    g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);

    X11Window win = (X11Window)window_id;
    X11Window root = g_x11.default_root_window(dpy);
    X11WindowAttributes attrs;
    memset(&attrs, 0, sizeof(attrs));
    g_x11_last_error = 0;
    if (g_x11.get_window_attributes(dpy, win, &attrs) == 0 || g_x11_last_error != 0) {
        g_x11.close_display(dpy);
        return 0;
    }

    int rx = 0;
    int ry = 0;
    X11Window child = 0ul;
    g_x11_last_error = 0;
    if (g_x11.translate_coordinates(dpy, win, root, 0, 0, &rx, &ry, &child) == 0 ||
        g_x11_last_error != 0) {
        g_x11.close_display(dpy);
        return 0;
    }

    long pid_val = dracua_x11_window_pid(dpy, win);
    long gext[4] = {0, 0, 0, 0};
    int has_gext = dracua_x11_read_cardinal4_extents(dpy, win, "_GTK_FRAME_EXTENTS", gext);
    if (title != NULL && title_cap > 0u) {
        size_t tlen = dracua_x11_read_text_prop(dpy, win, "_NET_WM_NAME", title, title_cap);
        if (tlen == 0u) {
            (void)dracua_x11_read_text_prop(dpy, win, "WM_NAME", title, title_cap);
        }
    }
    g_x11.close_display(dpy);

    if (out_pid != NULL) *out_pid = pid_val;
    if (ox != NULL) *ox = rx;
    if (oy != NULL) *oy = ry;
    if (ow != NULL) *ow = attrs.width;
    if (oh != NULL) *oh = attrs.height;
    if (has_gext && out_gtk_ext != NULL) {
        out_gtk_ext[0] = (int)gext[0];
        out_gtk_ext[1] = (int)gext[1];
        out_gtk_ext[2] = (int)gext[2];
        out_gtk_ext[3] = (int)gext[3];
    }
    if (out_has_gtk_ext != NULL) *out_has_gtk_ext = has_gext;
    return 1;
}

static size_t dracua_x11_read_wm_class(X11Display *dpy, X11Window win, char *out, size_t cap) {
    if (out == NULL || cap == 0u) {
        return 0u;
    }
    out[0] = '\0';
    X11Atom atom = g_x11.intern_atom(dpy, "WM_CLASS", 1);
    if (atom == 0ul) {
        return 0u;
    }
    X11Atom pt = 0ul;
    int pf = 0;
    unsigned long pn = 0ul, pa = 0ul;
    unsigned char *pp = NULL;
    g_x11_last_error = 0;
    int rc = g_x11.get_window_property(dpy, win, atom, 0l, 512l, 0, 0ul, &pt, &pf, &pn, &pa, &pp);
    size_t len = 0u;
    if (rc == 0 && pp != NULL && pf == 8 && pn > 0ul && g_x11_last_error == 0) {
        /* WM_CLASS stores "<instance>\0<class>\0"; prefer class, falling back to instance. */
        size_t first_len = 0u;
        while (first_len < pn && pp[first_len] != '\0') {
            first_len++;
        }
        const unsigned char *chosen = pp;
        size_t chosen_len = first_len;
        unsigned long chosen_after = (first_len == (size_t)pn) ? pa : 0ul;
        if (first_len + 1u < pn) {
            size_t second_start = first_len + 1u;
            size_t second_len = 0u;
            while (second_start + second_len < pn && pp[second_start + second_len] != '\0') {
                second_len++;
            }
            if (second_len > 0u) {
                chosen = pp + second_start;
                chosen_len = second_len;
                chosen_after = (second_start + second_len == (size_t)pn) ? pa : 0ul;
            }
        }
        if (chosen_len > 0u) {
            len = dracua_decode_x11_prop_bytes(dpy, pt, chosen, chosen_len, chosen_after, out, cap);
        }
    }
    if (pp != NULL) {
        g_x11.free_mem(pp);
    }
    return len;
}

static const char *dracua_infer_x11_toolkit(const char *gtk_app_id, const char *bundle_id) {
    if (dracua_ascii_contains_ci_local(bundle_id, "chromium") ||
        dracua_ascii_contains_ci_local(bundle_id, "google-chrome") ||
        dracua_ascii_contains_ci_local(bundle_id, "chrome") ||
        dracua_ascii_contains_ci_local(bundle_id, "brave")) {
        return "chromium";
    }
    if (dracua_ascii_contains_ci_local(bundle_id, "electron") ||
        dracua_ascii_contains_ci_local(bundle_id, "vscode") ||
        dracua_ascii_contains_ci_local(bundle_id, "slack") ||
        dracua_ascii_contains_ci_local(bundle_id, "discord")) {
        return "electron";
    }
    if (gtk_app_id != NULL && gtk_app_id[0] != '\0') {
        if (dracua_ascii_contains_ci_local(gtk_app_id, "gtk4") ||
            dracua_ascii_contains_ci_local(bundle_id, "gtk4")) {
            return "gtk4";
        }
        if (dracua_ascii_contains_ci_local(gtk_app_id, "gtk3") ||
            dracua_ascii_contains_ci_local(bundle_id, "gtk3")) {
            return "gtk3";
        }
        return "gtk";
    }
    if (dracua_ascii_contains_ci_local(bundle_id, "qt")) {
        return "qt";
    }
    return NULL;
}

static uint32_t dracua_pick_display_id(const X11RRMonitorInfo *mons, int nmon, int x, int y,
                                       int w, int h) {
    if (mons == NULL || nmon <= 0) {
        return 1u;
    }
    int64_t cx = (int64_t)x + (int64_t)(w > 0 ? w / 2 : 0);
    int64_t cy = (int64_t)y + (int64_t)(h > 0 ? h / 2 : 0);
    for (int i = 0; i < nmon; i++) {
        int64_t mx0 = mons[i].x;
        int64_t my0 = mons[i].y;
        int64_t mx1 = mx0 + mons[i].width;
        int64_t my1 = my0 + mons[i].height;
        if (cx >= mx0 && cx < mx1 && cy >= my0 && cy < my1) {
            return (uint32_t)(i + 1);
        }
    }
    /* Fallback to largest intersection area. */
    int64_t best_area = 0;
    uint32_t best_id = 1u;
    int64_t wx0 = x;
    int64_t wy0 = y;
    int64_t wx1 = wx0 + (w > 0 ? w : 0);
    int64_t wy1 = wy0 + (h > 0 ? h : 0);
    for (int i = 0; i < nmon; i++) {
        int64_t ix0 = (wx0 > mons[i].x) ? wx0 : mons[i].x;
        int64_t iy0 = (wy0 > mons[i].y) ? wy0 : mons[i].y;
        int64_t mx1 = (int64_t)mons[i].x + mons[i].width;
        int64_t my1 = (int64_t)mons[i].y + mons[i].height;
        int64_t ix1 = (wx1 < mx1) ? wx1 : mx1;
        int64_t iy1 = (wy1 < my1) ? wy1 : my1;
        if (ix1 > ix0 && iy1 > iy0) {
            int64_t area = (ix1 - ix0) * (iy1 - iy0);
            if (area > best_area) {
                best_area = area;
                best_id = (uint32_t)(i + 1);
            }
        }
    }
    return best_id;
}

/* ---------------------------------------------------------------- XInput2 human monitor */

static int dracua_mon_refresh_xtest_ids(X11Display *mon_dpy) {
    int ndevices = 0;
    X11IDeviceInfo *devs = g_x11.xi_query_device(mon_dpy, DRACUA_XI_ALL_DEVICES, &ndevices);
    if (devs == NULL) {
        return 0;
    }
    int ids[DRACUA_XTEST_EXCLUDE_CAP];
    size_t count = 0u;
    if (ndevices > 0) {
        for (int i = 0; i < ndevices && count < DRACUA_XTEST_EXCLUDE_CAP; i++) {
            int is_slave = (devs[i].use == DRACUA_XI_SLAVE_POINTER ||
                            devs[i].use == DRACUA_XI_SLAVE_KEYBOARD);
            if (devs[i].name != NULL &&
                (dracua_ascii_contains_ci_local(devs[i].name, "xtest") ||
                 (is_slave && dracua_ascii_contains_ci_local(devs[i].name, "virtual") &&
                  dracua_ascii_contains_ci_local(devs[i].name, "test")))) {
                ids[count++] = devs[i].deviceid;
            }
        }
    }
    g_x11.xi_free_device_info(devs);
    pthread_mutex_lock(&g_state_mu);
    g_mon.xtest_id_count = count;
    if (count > 0u) {
        memcpy(g_mon.xtest_ids, ids, count * sizeof(int));
    }
    pthread_mutex_unlock(&g_state_mu);
    return 1;
}

static int dracua_mon_is_xtest_device(int deviceid, int sourceid) {
    int excluded = 0;
    pthread_mutex_lock(&g_state_mu);
    for (size_t i = 0; i < g_mon.xtest_id_count; i++) {
        if (g_mon.xtest_ids[i] == sourceid || g_mon.xtest_ids[i] == deviceid) {
            excluded = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_state_mu);
    return excluded;
}

static void dracua_record_human_event_locked(uint64_t active_win) {
    g_human_event_counter++;
    if (active_win == 0u) {
        g_unattributed_human_events++;
        return;
    }
    g_human_win_clock++;
    size_t empty_idx = DRACUA_HUMAN_WIN_CAP;
    size_t lru_idx = 0u;
    uint64_t lru_stamp = UINT64_MAX;
    for (size_t i = 0; i < DRACUA_HUMAN_WIN_CAP; i++) {
        if (g_human_win_slots[i].window_id == active_win) {
            g_human_win_slots[i].count++;
            g_human_win_slots[i].stamp = g_human_win_clock;
            return;
        }
        if (g_human_win_slots[i].window_id == 0u && empty_idx == DRACUA_HUMAN_WIN_CAP) {
            empty_idx = i;
        }
        if (g_human_win_slots[i].stamp < lru_stamp) {
            lru_stamp = g_human_win_slots[i].stamp;
            lru_idx = i;
        }
    }
    size_t slot = empty_idx;
    if (slot == DRACUA_HUMAN_WIN_CAP) {
        slot = lru_idx;
        if (g_human_win_slots[slot].count > g_human_win_evicted_base) {
            g_human_win_evicted_base = g_human_win_slots[slot].count;
        }
    }
    g_human_win_slots[slot].window_id = active_win;
    g_human_win_slots[slot].count = g_human_win_evicted_base + 1u;
    g_human_win_slots[slot].stamp = g_human_win_clock;
}

static uint64_t dracua_read_human_event_count_locked(uint64_t window_id) {
    if (window_id == 0u) {
        return g_human_event_counter;
    }
    for (size_t i = 0; i < DRACUA_HUMAN_WIN_CAP; i++) {
        if (g_human_win_slots[i].window_id == window_id) {
            return g_human_win_slots[i].count + g_unattributed_human_events;
        }
    }
    return g_human_win_evicted_base + g_unattributed_human_events;
}

static void dracua_mon_signal_start(int ok) {
    pthread_mutex_lock(&g_mon.mu);
    g_mon.start_ok = ok;
    g_mon.start_done = 1;
    pthread_cond_broadcast(&g_mon.cv);
    pthread_mutex_unlock(&g_mon.mu);
}

static void *dracua_xi2_monitor_thread(void *arg) {
    (void)arg;
    X11Display *mon_dpy = dracua_x11_open_display();
    if (mon_dpy == NULL) {
        dracua_mon_signal_start(0);
        return NULL;
    }
    g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);

    int xi_opcode = 0;
    int first_ev = 0;
    int first_err = 0;
    if (g_x11.query_extension(mon_dpy, "XInputExtension", &xi_opcode, &first_ev, &first_err) == 0) {
        g_x11.close_display(mon_dpy);
        dracua_mon_signal_start(0);
        return NULL;
    }

    /* Request XInput 2.1+ so raw input events continue during active pointer/keyboard grabs. */
    int maj = 2;
    int min = 1;
    if (g_x11.xi_query_version(mon_dpy, &maj, &min) != 0 || maj < 2 || (maj == 2 && min < 1)) {
        g_x11.close_display(mon_dpy);
        dracua_mon_signal_start(0);
        return NULL;
    }

    if (!dracua_mon_refresh_xtest_ids(mon_dpy)) {
        g_x11.close_display(mon_dpy);
        dracua_mon_signal_start(0);
        return NULL;
    }

    X11Window root = g_x11.default_root_window(mon_dpy);
    unsigned char raw_mask[4] = {0, 0, 0, 0};
    DRACUA_XI_SET_MASK(raw_mask, DRACUA_XI_RAW_KEY_PRESS);
    DRACUA_XI_SET_MASK(raw_mask, DRACUA_XI_RAW_BUTTON_PRESS);

    unsigned char hier_mask[4] = {0, 0, 0, 0};
    DRACUA_XI_SET_MASK(hier_mask, DRACUA_XI_HIERARCHY_CHANGED);

    X11IEventMask masks[2];
    masks[0].deviceid = DRACUA_XI_ALL_MASTER_DEVICES;
    masks[0].mask_len = (int)sizeof(raw_mask);
    masks[0].mask = raw_mask;
    masks[1].deviceid = DRACUA_XI_ALL_DEVICES;
    masks[1].mask_len = (int)sizeof(hier_mask);
    masks[1].mask = hier_mask;

    g_x11_last_error = 0;
    int sel_rc = g_x11.xi_select_events(mon_dpy, root, masks, 2);
    g_x11.sync(mon_dpy, 0);
    if (sel_rc != 0 || g_x11_last_error != 0) {
        g_x11.close_display(mon_dpy);
        dracua_mon_signal_start(0);
        return NULL;
    }

    int mon_fd = g_x11.connection_number(mon_dpy);
    int wake_fd = g_mon.wake_pipe[0];
    if (mon_fd < 0 || wake_fd < 0) {
        g_x11.close_display(mon_dpy);
        dracua_mon_signal_start(0);
        return NULL;
    }

    pthread_mutex_lock(&g_state_mu);
    g_human_monitor_active = 1;
    pthread_mutex_unlock(&g_state_mu);
    dracua_mon_signal_start(1);

    struct pollfd fds[2];
    fds[0].fd = mon_fd;
    fds[0].events = POLLIN;
    fds[1].fd = wake_fd;
    fds[1].events = POLLIN;

    for (;;) {
        fds[0].revents = 0;
        fds[1].revents = 0;
        int prc = poll(fds, 2u, -1);
        if (prc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if ((fds[1].revents & (POLLIN | POLLERR | POLLHUP)) != 0) {
            break;
        }
        if ((fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            break;
        }
        while (g_x11.pending(mon_dpy) > 0) {
            X11Event ev;
            memset(&ev, 0, sizeof(ev));
            g_x11.next_event(mon_dpy, &ev);
            if (ev.type == DRACUA_X11_GENERIC_EVENT && ev.xcookie.extension == xi_opcode) {
                if (g_x11.get_event_data(mon_dpy, &ev.xcookie) != 0) {
                    int evtype = ev.xcookie.evtype;
                    if (evtype == DRACUA_XI_HIERARCHY_CHANGED) {
                        (void)dracua_mon_refresh_xtest_ids(mon_dpy);
                    } else if ((evtype == DRACUA_XI_RAW_KEY_PRESS ||
                                evtype == DRACUA_XI_RAW_BUTTON_PRESS) &&
                               ev.xcookie.data != NULL) {
                        const X11IRawEvent *raw = (const X11IRawEvent *)ev.xcookie.data;
                        if (!dracua_mon_is_xtest_device(raw->deviceid, raw->sourceid)) {
                            X11Window active = dracua_x11_active_window(mon_dpy, root);
                            pthread_mutex_lock(&g_state_mu);
                            dracua_record_human_event_locked((uint64_t)active);
                            pthread_mutex_unlock(&g_state_mu);
                        }
                    }
                    g_x11.free_event_data(mon_dpy, &ev.xcookie);
                }
            }
        }
    }

    pthread_mutex_lock(&g_state_mu);
    g_human_monitor_active = 0;
    pthread_mutex_unlock(&g_state_mu);
    g_x11.close_display(mon_dpy);
    return NULL;
}

static void dracua_stop_human_monitor_locked(void) {
    pthread_mutex_lock(&g_mon.mu);
    int running = g_mon.thread_running;
    pthread_t th = g_mon.thread;
    int wfd = g_mon.wake_pipe[1];
    if (running && wfd >= 0) {
        uint8_t byte = 1u;
        ssize_t ignored = write(wfd, &byte, 1u);
        (void)ignored;
    }
    pthread_mutex_unlock(&g_mon.mu);

    if (running) {
        pthread_join(th, NULL);
    }

    pthread_mutex_lock(&g_mon.mu);
    g_mon.thread_running = 0;
    g_mon.start_done = 0;
    g_mon.start_ok = 0;
    if (g_mon.wake_pipe[0] >= 0) {
        close(g_mon.wake_pipe[0]);
        g_mon.wake_pipe[0] = -1;
    }
    if (g_mon.wake_pipe[1] >= 0) {
        close(g_mon.wake_pipe[1]);
        g_mon.wake_pipe[1] = -1;
    }
    pthread_mutex_unlock(&g_mon.mu);

    pthread_mutex_lock(&g_state_mu);
    g_human_monitor_active = 0;
    g_mon.xtest_id_count = 0u;
    pthread_mutex_unlock(&g_state_mu);
}

static void dracua_stop_human_monitor(void) {
    pthread_mutex_lock(&g_mon_lifecycle_mu);
    dracua_stop_human_monitor_locked();
    pthread_mutex_unlock(&g_mon_lifecycle_mu);
}

static int32_t dracua_ensure_human_monitor_started(void) {
    pthread_mutex_lock(&g_state_mu);
    int32_t active = g_human_monitor_active;
    pthread_mutex_unlock(&g_state_mu);
    if (active) {
        return DRACUA_LINUX_OK;
    }

    int32_t session_kind = dracua_detect_session_kind();
    if (session_kind != DRACUA_LINUX_SESSION_X11 && session_kind != DRACUA_LINUX_SESSION_XVFB) {
        return DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE;
    }
    if (!g_x11.loaded_x11 || !g_x11.loaded_xi_monitor) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }

    pthread_mutex_lock(&g_mon_lifecycle_mu);

    pthread_mutex_lock(&g_state_mu);
    active = g_human_monitor_active;
    pthread_mutex_unlock(&g_state_mu);
    if (active) {
        pthread_mutex_unlock(&g_mon_lifecycle_mu);
        return DRACUA_LINUX_OK;
    }

    pthread_mutex_lock(&g_mon.mu);
    int running = g_mon.thread_running;
    pthread_mutex_unlock(&g_mon.mu);
    if (running) {
        dracua_stop_human_monitor_locked();
    }

    pthread_mutex_lock(&g_mon.mu);
    if (pipe(g_mon.wake_pipe) != 0) {
        g_mon.wake_pipe[0] = -1;
        g_mon.wake_pipe[1] = -1;
        pthread_mutex_unlock(&g_mon.mu);
        pthread_mutex_unlock(&g_mon_lifecycle_mu);
        return DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE;
    }
    g_mon.start_done = 0;
    g_mon.start_ok = 0;
    if (pthread_create(&g_mon.thread, NULL, dracua_xi2_monitor_thread, NULL) != 0) {
        close(g_mon.wake_pipe[0]);
        close(g_mon.wake_pipe[1]);
        g_mon.wake_pipe[0] = -1;
        g_mon.wake_pipe[1] = -1;
        pthread_mutex_unlock(&g_mon.mu);
        pthread_mutex_unlock(&g_mon_lifecycle_mu);
        return DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE;
    }
    g_mon.thread_running = 1;
    while (!g_mon.start_done) {
        pthread_cond_wait(&g_mon.cv, &g_mon.mu);
    }
    int ok = g_mon.start_ok;
    pthread_mutex_unlock(&g_mon.mu);

    if (!ok) {
        dracua_stop_human_monitor_locked();
        pthread_mutex_unlock(&g_mon_lifecycle_mu);
        return DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE;
    }
    pthread_mutex_unlock(&g_mon_lifecycle_mu);
    return DRACUA_LINUX_OK;
}

/* ---------------------------------------------------------------- non-activating D-Bus probes */

DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_dbus_name_has_owner(DBusConnection *conn,
                                                                 const char *bus_name) {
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
        X11Display *dpy = dracua_x11_open_display();
        if (dpy != NULL) {
            g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);
            if (g_x11.loaded_xtst) {
                int ev = 0, er = 0, maj = 0, min = 0;
                if (g_x11.xtest_query_extension(dpy, &ev, &er, &maj, &min) != 0) {
                    out->xtest_available = 1;
                }
            }
            if (g_x11.loaded_xi) {
                int maj = 2, min = 1;
                if (g_x11.xi_query_version(dpy, &maj, &min) == 0 &&
                    (maj > 2 || (maj == 2 && min >= 1))) {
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

    X11Display *dpy = dracua_x11_open_display();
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
        return dracua_atspi_list_wayland_windows_json(json_buf, json_cap, bytes_written);
    }
    if (!g_x11.loaded_x11) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }
    X11Display *dpy = dracua_x11_open_display();
    if (dpy == NULL) {
        return DRACUA_LINUX_ERR_X11_UNAVAILABLE;
    }
    g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);

    X11Window root = g_x11.default_root_window(dpy);
    X11Atom a_list = g_x11.intern_atom(dpy, "_NET_CLIENT_LIST_STACKING", 1);

    X11Window *wins = NULL;
    unsigned long nitems = 0ul;
    int wins_from_prop = 0;

    if (a_list != 0ul) {
        X11Atom actual_type = 0ul;
        int actual_fmt = 0;
        unsigned long bytes_after = 0ul;
        unsigned char *prop = NULL;
        int rc = g_x11.get_window_property(dpy, root, a_list, 0l, 4096l, 0, 0ul, &actual_type,
                                           &actual_fmt, &nitems, &bytes_after, &prop);
        if (rc == 0 && prop != NULL && actual_fmt == 32 && nitems > 0ul) {
            wins = (X11Window *)prop;
            wins_from_prop = 1;
        } else if (prop != NULL) {
            g_x11.free_mem(prop);
        }
    }

    if (wins == NULL && g_x11.query_tree != NULL) {
        X11Window root_ret = 0ul;
        X11Window parent_ret = 0ul;
        X11Window *children = NULL;
        unsigned int nchildren = 0u;
        g_x11_last_error = 0;
        if (g_x11.query_tree(dpy, root, &root_ret, &parent_ret, &children, &nchildren) != 0 &&
            children != NULL && nchildren > 0u && g_x11_last_error == 0) {
            wins = children;
            nitems = (unsigned long)nchildren;
            wins_from_prop = 0;
        } else if (children != NULL) {
            g_x11.free_mem(children);
        }
    }

    if (wins == NULL || nitems == 0ul) {
        if (wins != NULL) {
            g_x11.free_mem(wins);
        }
        g_x11.close_display(dpy);
        const char *empty = "[]";
        return dracua_linux_copy_out((const uint8_t *)empty, 2u, json_buf, json_cap,
                                     bytes_written);
    }

    int nmon = 0;
    X11RRMonitorInfo *mons = NULL;
    if (g_x11.loaded_xrandr) {
        mons = g_x11.xrr_get_monitors(dpy, root, 1, &nmon);
    }

    dracua_strbuf_t sb;
    memset(&sb, 0, sizeof(sb));
    dracua_sb_append_char(&sb, '[');
    int first = 1;

    for (unsigned long i = 0; i < nitems && !sb.oom; i++) {
        X11Window win = wins[nitems - 1ul - i]; /* front to back */
        g_x11_last_error = 0;
        X11WindowAttributes attrs;
        memset(&attrs, 0, sizeof(attrs));
        if (g_x11.get_window_attributes(dpy, win, &attrs) == 0 || g_x11_last_error != 0) {
            continue;
        }
        if (!wins_from_prop && (attrs.map_state != 2 || attrs.override_redirect != 0)) {
            continue;
        }
        if (include_offscreen == 0u && !wins_from_prop && (attrs.width <= 0 || attrs.height <= 0)) {
            continue;
        }
        long pid_val = dracua_x11_window_pid(dpy, win);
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

        char title[1024];
        size_t title_len = dracua_x11_read_text_prop(dpy, win, "_NET_WM_NAME", title, sizeof(title));
        if (title_len == 0u) {
            title_len = dracua_x11_read_text_prop(dpy, win, "WM_NAME", title, sizeof(title));
        }

        char gtk_app_id[256];
        size_t gtk_len =
            dracua_x11_read_text_prop(dpy, win, "_GTK_APPLICATION_ID", gtk_app_id, sizeof(gtk_app_id));
        char bundle_id[256];
        size_t bundle_len = 0u;
        if (gtk_len > 0u) {
            bundle_len = (gtk_len < sizeof(bundle_id) - 1u) ? gtk_len : (sizeof(bundle_id) - 1u);
            memcpy(bundle_id, gtk_app_id, bundle_len);
            bundle_id[bundle_len] = '\0';
        } else {
            bundle_len = dracua_x11_read_wm_class(dpy, win, bundle_id, sizeof(bundle_id));
        }

        uint32_t display_id =
            dracua_pick_display_id(mons, nmon, root_x, root_y, attrs.width, attrs.height);
        const char *toolkit = dracua_infer_x11_toolkit(gtk_app_id, bundle_id);

        char head[256];
        int hn = snprintf(
            head, sizeof(head),
            "%s{\"window_id\":%llu,\"pid\":%ld,\"layer\":0,\"display_id\":%u,"
            "\"is_on_screen\":%s,\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d,\"bundle_id\":",
            first ? "" : ",", (unsigned long long)win, pid_val, (unsigned int)display_id,
            (attrs.map_state == 2) ? "true" : "false", root_x, root_y, attrs.width, attrs.height);
        if (hn <= 0 || (size_t)hn >= sizeof(head)) {
            continue;
        }
        dracua_sb_append_len(&sb, head, (size_t)hn);
        dracua_sb_append_json_str(&sb, bundle_id, bundle_len);
        dracua_sb_append(&sb, ",\"title\":");
        dracua_sb_append_json_str(&sb, title, title_len);
        if (toolkit != NULL) {
            dracua_sb_append(&sb, ",\"toolkit\":");
            dracua_sb_append_json_str(&sb, toolkit, strlen(toolkit));
        }
        dracua_sb_append_char(&sb, '}');
        first = 0;
    }
    dracua_sb_append_char(&sb, ']');

    if (mons != NULL) {
        g_x11.xrr_free_monitors(mons);
    }
    g_x11.free_mem(wins);
    g_x11.close_display(dpy);

    if (sb.oom) {
        dracua_sb_free(&sb);
        return DRACUA_LINUX_ERR_INTERNAL;
    }
    int32_t copy_rc =
        dracua_linux_copy_out((const uint8_t *)sb.data, sb.len, json_buf, json_cap, bytes_written);
    dracua_sb_free(&sb);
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
    X11Display *dpy = dracua_x11_open_display();
    if (dpy == NULL) {
        return DRACUA_LINUX_ERR_X11_UNAVAILABLE;
    }
    g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);
    X11Window root = g_x11.default_root_window(dpy);
    X11Window active_win = dracua_x11_active_window(dpy, root);
    if (active_win == 0ul) {
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }
    long pid_val = dracua_x11_window_pid(dpy, active_win);
    g_x11.close_display(dpy);
    if (pid_val <= 0) {
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }
    *out_pid = (int32_t)pid_val;
    return DRACUA_LINUX_OK;
}

/* ---------------------------------------------------------------- X11 XTest dispatch */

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

static int32_t dracua_utf8_next(const uint8_t *buf, size_t len, size_t *io_pos, uint32_t *out_cp) {
    size_t pos = *io_pos;
    if (pos >= len) {
        return 0;
    }
    uint8_t b0 = buf[pos];
    if (b0 < 0x80u) {
        *out_cp = (uint32_t)b0;
        *io_pos = pos + 1u;
        return 1;
    }
    if ((b0 & 0xE0u) == 0xC0u) {
        if (pos + 1u >= len) {
            return -1;
        }
        uint8_t b1 = buf[pos + 1u];
        if ((b1 & 0xC0u) != 0x80u) {
            return -1;
        }
        uint32_t cp = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(b1 & 0x3Fu);
        if (cp < 0x80u) {
            return -1;
        }
        *out_cp = cp;
        *io_pos = pos + 2u;
        return 1;
    }
    if ((b0 & 0xF0u) == 0xE0u) {
        if (pos + 2u >= len) {
            return -1;
        }
        uint8_t b1 = buf[pos + 1u];
        uint8_t b2 = buf[pos + 2u];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) {
            return -1;
        }
        uint32_t cp = ((uint32_t)(b0 & 0x0Fu) << 12) | ((uint32_t)(b1 & 0x3Fu) << 6) |
                      (uint32_t)(b2 & 0x3Fu);
        if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            return -1;
        }
        *out_cp = cp;
        *io_pos = pos + 3u;
        return 1;
    }
    if ((b0 & 0xF8u) == 0xF0u) {
        if (pos + 3u >= len) {
            return -1;
        }
        uint8_t b1 = buf[pos + 1u];
        uint8_t b2 = buf[pos + 2u];
        uint8_t b3 = buf[pos + 3u];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) {
            return -1;
        }
        uint32_t cp = ((uint32_t)(b0 & 0x07u) << 18) | ((uint32_t)(b1 & 0x3Fu) << 12) |
                      ((uint32_t)(b2 & 0x3Fu) << 6) | (uint32_t)(b3 & 0x3Fu);
        if (cp < 0x10000u || cp > 0x10FFFFu) {
            return -1;
        }
        *out_cp = cp;
        *io_pos = pos + 4u;
        return 1;
    }
    return -1;
}

static unsigned long dracua_codepoint_to_keysym(uint32_t cp) {
    if (cp == '\n' || cp == '\r') {
        return 0xFF0Dul; /* XK_Return */
    }
    if (cp == '\t') {
        return 0xFF09ul; /* XK_Tab */
    }
    if (cp < 0x20u || (cp >= 0x7Fu && cp < 0xA0u)) {
        return 0ul;
    }
    if (cp <= 0xFFu) {
        return (unsigned long)cp;
    }
    if (cp <= 0x10FFFFu) {
        return 0x01000000ul | (unsigned long)cp;
    }
    return 0ul;
}

static int dracua_ascii_needs_shift(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') {
        return 1;
    }
    return (cp < 128u && strchr("~!@#$%^&*()_+{}|:\"<>?", (int)cp) != NULL) ? 1 : 0;
}

typedef struct dracua_resolved_key {
    unsigned int keycode;
    int needs_shift;
    uint8_t altgr_kind; /* 0 = none, 1 = Mode_switch (cols 2..3), 2 = ISO_Level3_Shift (cols 4..5) */
} dracua_resolved_key_t;

static unsigned int dracua_x11_lookup_sym_kc(X11Display *dpy, const char *name) {
    unsigned long ks = g_x11.string_to_keysym(name);
    return (ks != 0ul) ? g_x11.keysym_to_keycode(dpy, ks) : 0u;
}

static int32_t dracua_resolve_unicode_keys(X11Display *dpy, const uint8_t *text_utf8,
                                           size_t text_len, dracua_resolved_key_t **out_keys,
                                           size_t *out_count, unsigned int *out_shift_kc,
                                           unsigned int *out_modesw_kc,
                                           unsigned int *out_level3_kc) {
    *out_keys = NULL;
    *out_count = 0u;
    *out_shift_kc = 0u;
    *out_modesw_kc = 0u;
    *out_level3_kc = 0u;

    dracua_resolved_key_t *keys =
        (dracua_resolved_key_t *)calloc(text_len, sizeof(dracua_resolved_key_t));
    if (keys == NULL) {
        return DRACUA_LINUX_ERR_INTERNAL;
    }

    int min_kc = 0;
    int max_kc = 0;
    int syms_per_kc = 0;
    unsigned long *keymap = NULL;
    if (g_x11.display_keycodes != NULL && g_x11.get_keyboard_mapping != NULL) {
        if (g_x11.display_keycodes(dpy, &min_kc, &max_kc) != 0 && min_kc >= 0 && max_kc >= min_kc) {
            keymap = g_x11.get_keyboard_mapping(dpy, (unsigned int)min_kc, max_kc - min_kc + 1,
                                                &syms_per_kc);
            if (keymap != NULL && syms_per_kc <= 0) {
                g_x11.free_mem(keymap);
                keymap = NULL;
            }
        }
    }

    size_t pos = 0u;
    size_t count = 0u;
    int need_any_shift = 0;
    int need_modesw = 0;
    int need_level3 = 0;
    int32_t rc = DRACUA_LINUX_OK;

    while (pos < text_len) {
        uint32_t cp = 0u;
        int drc = dracua_utf8_next(text_utf8, text_len, &pos, &cp);
        if (drc < 0) {
            rc = DRACUA_LINUX_ERR_INVALID_ARG;
            break;
        }
        if (drc == 0) {
            break;
        }
        unsigned long ks = dracua_codepoint_to_keysym(cp);
        if (ks == 0ul) {
            rc = DRACUA_LINUX_ERR_UNSUPPORTED;
            break;
        }
        unsigned int kc = 0u;
        int shift = 0;
        uint8_t altgr = 0u;
        if (keymap != NULL) {
            int nkc = max_kc - min_kc + 1;
            int max_col = (syms_per_kc < 6) ? syms_per_kc : 6;
            for (int col = 0; col < max_col && kc == 0u; col++) {
                for (int k = 0; k < nkc; k++) {
                    if (keymap[k * syms_per_kc + col] == ks) {
                        kc = (unsigned int)(min_kc + k);
                        shift = (col & 1);
                        altgr = (col >= 4) ? 2u : ((col >= 2) ? 1u : 0u);
                        break;
                    }
                }
            }
        } else {
            kc = g_x11.keysym_to_keycode(dpy, ks);
            shift = dracua_ascii_needs_shift(cp);
        }
        if (kc == 0u) {
            rc = DRACUA_LINUX_ERR_UNSUPPORTED;
            break;
        }
        keys[count].keycode = kc;
        keys[count].needs_shift = shift;
        keys[count].altgr_kind = altgr;
        if (shift) {
            need_any_shift = 1;
        }
        if (altgr == 1u) {
            need_modesw = 1;
        } else if (altgr == 2u) {
            need_level3 = 1;
        }
        count++;
    }

    if (keymap != NULL) {
        g_x11.free_mem(keymap);
    }
    if (rc == DRACUA_LINUX_OK && need_any_shift) {
        unsigned int shift_kc = dracua_x11_lookup_sym_kc(dpy, "Shift_L");
        if (shift_kc == 0u) {
            rc = DRACUA_LINUX_ERR_UNSUPPORTED;
        } else {
            *out_shift_kc = shift_kc;
        }
    }
    if (rc == DRACUA_LINUX_OK && need_modesw) {
        unsigned int m_kc = dracua_x11_lookup_sym_kc(dpy, "Mode_switch");
        if (m_kc == 0u) {
            rc = DRACUA_LINUX_ERR_UNSUPPORTED;
        } else {
            *out_modesw_kc = m_kc;
        }
    }
    if (rc == DRACUA_LINUX_OK && need_level3) {
        unsigned int l3_kc = dracua_x11_lookup_sym_kc(dpy, "ISO_Level3_Shift");
        if (l3_kc == 0u) {
            rc = DRACUA_LINUX_ERR_UNSUPPORTED;
        } else {
            *out_level3_kc = l3_kc;
        }
    }
    if (rc != DRACUA_LINUX_OK) {
        free(keys);
        return rc;
    }
    *out_keys = keys;
    *out_count = count;
    return DRACUA_LINUX_OK;
}

static int32_t dracua_x11_dispatch_xtest(const dracua_linux_event_t *event,
                                         const uint8_t *text_utf8, size_t text_len) {
    if (!g_x11.loaded_x11 || !g_x11.loaded_xtst) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }
    X11Display *dpy = dracua_x11_open_display();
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

    /* Pre-resolve coordinates, drag/scroll targets, and keycodes BEFORE pressing modifiers. */
    int root_x = 0;
    int root_y = 0;
    double drag_end_x = 0.0;
    double drag_end_y = 0.0;
    uint32_t sec_scroll_btn = 0u;
    uint32_t sec_scroll_notches = 0u;
    unsigned int target_kc = 0u;
    dracua_resolved_key_t *text_keys = NULL;
    size_t text_key_count = 0u;
    unsigned int text_shift_kc = 0u;
    unsigned int text_modesw_kc = 0u;
    unsigned int text_level3_kc = 0u;

    int needs_origin = (event->kind == DRACUA_LINUX_EVENT_MOUSE_CLICK ||
                        event->kind == DRACUA_LINUX_EVENT_MOUSE_MOVE ||
                        event->kind == DRACUA_LINUX_EVENT_MOUSE_SCROLL ||
                        event->kind == DRACUA_LINUX_EVENT_MOUSE_DRAG);
    if (needs_origin) {
        X11Window child = 0ul;
        g_x11_last_error = 0;
        if (g_x11.translate_coordinates(dpy, target, root, 0, 0, &root_x, &root_y, &child) == 0 ||
            g_x11_last_error != 0) {
            g_x11.close_display(dpy);
            return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
        }
        if (event->kind == DRACUA_LINUX_EVENT_MOUSE_DRAG) {
            int32_t drc = dracua_linux_parse_drag_target(text_utf8, text_len, &drag_end_x, &drag_end_y);
            if (drc != DRACUA_LINUX_OK) {
                g_x11.close_display(dpy);
                return drc;
            }
        } else if (event->kind == DRACUA_LINUX_EVENT_MOUSE_SCROLL && text_len > 0u) {
            int32_t src = dracua_linux_parse_scroll_secondary(
                text_utf8, text_len, event->button, &sec_scroll_btn, &sec_scroll_notches);
            if (src != DRACUA_LINUX_OK) {
                g_x11.close_display(dpy);
                return src;
            }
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
    } else if (event->kind == DRACUA_LINUX_EVENT_TEXT_UNICODE) {
        int32_t krc = dracua_resolve_unicode_keys(dpy, text_utf8, text_len, &text_keys,
                                                  &text_key_count, &text_shift_kc, &text_modesw_kc,
                                                  &text_level3_kc);
        if (krc != DRACUA_LINUX_OK) {
            g_x11.close_display(dpy);
            return krc;
        }
    } else {
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_UNSUPPORTED;
    }

    unsigned int mod_kcs[4];
    int mod_count = 0;
    int32_t mod_rc = dracua_x11_resolve_modifiers(dpy, event->modifiers, mod_kcs, &mod_count);
    if (mod_rc != DRACUA_LINUX_OK) {
        free(text_keys);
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
    } else if (event->kind == DRACUA_LINUX_EVENT_MOUSE_MOVE) {
        int abs_x = root_x + (int)event->local_x;
        int abs_y = root_y + (int)event->local_y;
        g_x11.xtest_fake_motion_event(dpy, -1, abs_x, abs_y, 0ul);
    } else if (event->kind == DRACUA_LINUX_EVENT_MOUSE_SCROLL) {
        static const unsigned int SCROLL_BTNS[4] = {4u, 5u, 6u, 7u};
        unsigned int xbtn = SCROLL_BTNS[event->button & 3u];
        int abs_x = root_x + (int)event->local_x;
        int abs_y = root_y + (int)event->local_y;
        g_x11.xtest_fake_motion_event(dpy, -1, abs_x, abs_y, 0ul);
        for (uint32_t i = 0; i < event->click_count; i++) {
            g_x11.xtest_fake_button_event(dpy, xbtn, 1, 0ul);
            g_x11.xtest_fake_button_event(dpy, xbtn, 0, 0ul);
        }
        if (sec_scroll_notches > 0u) {
            unsigned int sec_xbtn = SCROLL_BTNS[sec_scroll_btn & 3u];
            for (uint32_t i = 0; i < sec_scroll_notches; i++) {
                g_x11.xtest_fake_button_event(dpy, sec_xbtn, 1, 0ul);
                g_x11.xtest_fake_button_event(dpy, sec_xbtn, 0, 0ul);
            }
        }
    } else if (event->kind == DRACUA_LINUX_EVENT_MOUSE_DRAG) {
        unsigned int xbtn = (event->button == 0u) ? 1u : (event->button == 1u ? 3u : 2u);
        int start_x = root_x + (int)event->local_x;
        int start_y = root_y + (int)event->local_y;
        int end_x = root_x + (int)drag_end_x;
        int end_y = root_y + (int)drag_end_y;
        g_x11.xtest_fake_motion_event(dpy, -1, start_x, start_y, 0ul);
        g_x11.xtest_fake_button_event(dpy, xbtn, 1, 0ul);
        for (int step = 1; step <= DRACUA_X11_DRAG_STEPS; step++) {
            int ix = start_x + (int)(((int64_t)(end_x - start_x) * step) / DRACUA_X11_DRAG_STEPS);
            int iy = start_y + (int)(((int64_t)(end_y - start_y) * step) / DRACUA_X11_DRAG_STEPS);
            g_x11.xtest_fake_motion_event(dpy, -1, ix, iy, 0ul);
        }
        g_x11.xtest_fake_button_event(dpy, xbtn, 0, 0ul);
    } else if (event->kind == DRACUA_LINUX_EVENT_TEXT_UNICODE) {
        for (size_t i = 0; i < text_key_count; i++) {
            unsigned int ag_kc = (text_keys[i].altgr_kind == 2u)
                                     ? text_level3_kc
                                     : ((text_keys[i].altgr_kind == 1u) ? text_modesw_kc : 0u);
            if (ag_kc != 0u) {
                g_x11.xtest_fake_key_event(dpy, ag_kc, 1, 0ul);
            }
            if (text_keys[i].needs_shift) {
                g_x11.xtest_fake_key_event(dpy, text_shift_kc, 1, 0ul);
            }
            g_x11.xtest_fake_key_event(dpy, text_keys[i].keycode, 1, 0ul);
            g_x11.xtest_fake_key_event(dpy, text_keys[i].keycode, 0, 0ul);
            if (text_keys[i].needs_shift) {
                g_x11.xtest_fake_key_event(dpy, text_shift_kc, 0, 0ul);
            }
            if (ag_kc != 0u) {
                g_x11.xtest_fake_key_event(dpy, ag_kc, 0, 0ul);
            }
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
    free(text_keys);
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
    pthread_mutex_unlock(&g_state_mu);

    int32_t rrc = dracua_linux_select_input_route(session_kind, 1, 0, 0, &pstate, &route);
    if (rrc != DRACUA_LINUX_OK) {
        return rrc;
    }
    int32_t start_rc = dracua_ensure_human_monitor_started();
    if (start_rc != DRACUA_LINUX_OK) {
        return start_rc;
    }
    pthread_mutex_lock(&g_state_mu);
    int32_t monitor_active = g_human_monitor_active;
    pthread_mutex_unlock(&g_state_mu);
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
    pthread_mutex_unlock(&g_state_mu);

    int32_t rrc = dracua_linux_select_input_route(session_kind, 0, 0, 1, &pstate, &route);
    if (rrc != DRACUA_LINUX_OK) {
        return rrc;
    }
    if (route == DRACUA_LINUX_ROUTE_PORTAL_EIS) {
        return dracua_portal_dispatch_eis(event, text_utf8, text_len);
    }
    if (route == DRACUA_LINUX_ROUTE_X11_XTEST) {
        int32_t start_rc = dracua_ensure_human_monitor_started();
        if (start_rc != DRACUA_LINUX_OK) {
            return start_rc;
        }
        pthread_mutex_lock(&g_state_mu);
        int32_t monitor_active = g_human_monitor_active;
        pthread_mutex_unlock(&g_state_mu);
        int32_t mrc = dracua_linux_check_human_monitor(monitor_active);
        if (mrc != DRACUA_LINUX_OK) {
            return mrc;
        }
        return dracua_x11_dispatch_xtest(event, text_utf8, text_len);
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

DRACUA_LINUX_RUNTIME_INTERNAL int64_t dracua_mono_ms(void) {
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
            vals[0] <= INT_MAX && vals[1] <= INT_MAX && vals[2] <= INT_MAX &&
            vals[3] <= INT_MAX) {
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
    int32_t start_rc = dracua_ensure_human_monitor_started();
    if (start_rc != DRACUA_LINUX_OK) {
        return start_rc;
    }
    pthread_mutex_lock(&g_state_mu);
    int32_t monitor_active = g_human_monitor_active;
    pthread_mutex_unlock(&g_state_mu);
    int32_t mrc = dracua_linux_check_human_monitor(monitor_active);
    if (mrc != DRACUA_LINUX_OK) {
        return mrc;
    }
    X11Display *dpy = dracua_x11_open_display();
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
    dracua_ensure_runtime_init();
    if (out_count == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_count = 0u;

    int32_t session_kind = dracua_detect_session_kind();
    if (session_kind == DRACUA_LINUX_SESSION_X11 || session_kind == DRACUA_LINUX_SESSION_XVFB) {
        if (!g_x11.loaded_xi) {
            return DRACUA_LINUX_ERR_DLOPEN_MISSING;
        }
        int32_t start_rc = dracua_ensure_human_monitor_started();
        pthread_mutex_lock(&g_state_mu);
        int32_t monitor_active = g_human_monitor_active;
        uint64_t count = dracua_read_human_event_count_locked(window_id);
        pthread_mutex_unlock(&g_state_mu);
        if (monitor_active) {
            *out_count = count;
            return DRACUA_LINUX_OK;
        }
        return (start_rc != DRACUA_LINUX_OK) ? start_rc : DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE;
    }

    if (session_kind == DRACUA_LINUX_SESSION_WAYLAND ||
        session_kind == DRACUA_LINUX_SESSION_HEADLESS_WAYLAND) {
        if (dracua_portal_poll_human_events(out_count) == DRACUA_LINUX_OK) {
            return DRACUA_LINUX_OK;
        }
    }

    pthread_mutex_lock(&g_state_mu);
    int32_t monitor_active = g_human_monitor_active;
    uint64_t count = dracua_read_human_event_count_locked(window_id);
    pthread_mutex_unlock(&g_state_mu);

    if (monitor_active) {
        *out_count = count;
        return DRACUA_LINUX_OK;
    }
    return DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE;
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
    void (*ei_close_fn)(void) = (rc == DRACUA_LINUX_OK) ? g_pw.ei_close : NULL;
    pthread_mutex_unlock(&g_state_mu);
    if (rc == DRACUA_LINUX_OK) {
        dracua_portal_close_conn();
    }
    if (ei_close_fn != NULL) {
        ei_close_fn();
    }
    return rc;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_set_display_context(const uint8_t *display_utf8,
                                                             size_t display_len,
                                                             const uint8_t *xauthority_utf8,
                                                             size_t xauthority_len,
                                                             int32_t is_xvfb) {
    dracua_ensure_runtime_init();
    int32_t vrc = dracua_linux_validate_display_context(display_utf8, display_len, xauthority_utf8,
                                                        xauthority_len, is_xvfb);
    if (vrc != DRACUA_LINUX_OK) {
        return vrc;
    }

    dracua_display_ctx_t next;
    memset(&next, 0, sizeof(next));
    if (display_len > 0u) {
        next.active = 1;
        next.is_xvfb = (is_xvfb != 0) ? 1 : 0;
        memcpy(next.display, display_utf8, display_len);
        next.display[display_len] = '\0';
        if (xauthority_len > 0u) {
            memcpy(next.xauthority, xauthority_utf8, xauthority_len);
            next.xauthority[xauthority_len] = '\0';
        }
    }

    int changed = 0;
    pthread_mutex_lock(&g_state_mu);
    if (memcmp(&g_display_ctx, &next, sizeof(next)) != 0) {
        g_display_ctx = next;
        changed = 1;
    }
    pthread_mutex_unlock(&g_state_mu);

    /* Stop any active XInput2 monitor on display switch so events never mix across displays. */
    if (changed) {
        dracua_stop_human_monitor();
    }
    return DRACUA_LINUX_OK;
}

#ifdef DRACUA_LINUX_TEST_POSIX_MOCK
static void dracua_posix_test_reset(void) {
    dracua_stop_human_monitor();
    dracua_atspi_reset_cache();
    dracua_portal_reset_state();
    g_dl_once = (pthread_once_t)PTHREAD_ONCE_INIT;
    pthread_mutex_lock(&g_state_mu);
    memset(&g_dbus, 0, sizeof(g_dbus));
    memset(&g_x11, 0, sizeof(g_x11));
    memset(&g_pw, 0, sizeof(g_pw));
    memset(&g_display_ctx, 0, sizeof(g_display_ctx));
    g_state_initialized = 0;
    g_human_monitor_active = 0;
    g_human_event_counter = 0u;
    g_unattributed_human_events = 0u;
    g_human_win_evicted_base = 0u;
    g_human_win_clock = 0u;
    memset(g_human_win_slots, 0, sizeof(g_human_win_slots));
    g_x11_last_error = 0;
    pthread_mutex_unlock(&g_state_mu);
}

static void dracua_posix_test_set_human_monitor(int32_t active, uint64_t count) {
    pthread_mutex_lock(&g_state_mu);
    g_human_monitor_active = (active != 0) ? 1 : 0;
    g_human_event_counter = count;
    g_unattributed_human_events = 0u;
    pthread_mutex_unlock(&g_state_mu);
}
#endif

#else
/* Non-Linux builds compile dracua_linux_core.c only; keep this TU valid ISO C11. */
typedef int dracua_linux_posix_nonlinux_unused_t;
#endif /* __linux__ || DRACUA_LINUX_TEST_POSIX_MOCK */
