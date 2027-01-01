/*
 * dracua Linux Wayland XDG Desktop Portal & EIS backend (ABI v2).
 *
 * - Operator-only dracua_linux_portal_open(): never called from doctor, read, or MCP calls.
 * - Subscribes to org.freedesktop.portal.Request.Response BEFORE sending CreateSession,
 *   SelectDevices, SelectSources, or Start.
 * - Handles wlroots ScreenCast-only compositors honestly: refuses RemoteDesktop-only with
 *   DRACUA_LINUX_ERR_UNSUPPORTED, opens ScreenCast-only when both are requested.
 * - Stores opaque restore tokens atomically under $XDG_STATE_HOME/dracua/portal_restore.token
 *   (0700 dir, 0600 file, O_CREAT|O_EXCL|O_NOFOLLOW, rejects "..", unlinks rejected tokens,
 *   wipes memory via dracua_secure_zero, and never exposes raw bytes across the ABI).
 * - Runtime-dlopen'ed libei.so.1 sender backend connects over RemoteDesktop.ConnectToEIS,
 *   binds pointer, button, scroll, and keyboard capabilities, dispatches synthetic input
 *   without stealing focus, surfaces EI_EVENT_DEVICE_PAUSED (7, -16) and EI_EVENT_DISCONNECT
 *   (2, close + portal_grant_required -40), and fails closed when libei, EIS fd, or a device
 *   capability is absent (verified via ASan+UBSan mocks; Untested on a live Wayland compositor).
 */
#if defined(__linux__) && !defined(_GNU_SOURCE) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "dracua_linux_runtime.h"

#if defined(__linux__) || defined(DRACUA_LINUX_TEST_POSIX_MOCK)

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef DRACUA_LINUX_TEST_POSIX_MOCK
#define getenv dracua_mock_getenv
#endif

#define DRACUA_PORTAL_BUS "org.freedesktop.portal.Desktop"
#define DRACUA_PORTAL_PATH "/org/freedesktop/portal/desktop"
#define DRACUA_PORTAL_IFACE_RD "org.freedesktop.portal.RemoteDesktop"
#define DRACUA_PORTAL_IFACE_SC "org.freedesktop.portal.ScreenCast"
#define DRACUA_PORTAL_IFACE_REQ "org.freedesktop.portal.Request"
#define DRACUA_PORTAL_TOKEN_MAX 512u

static uint64_t g_portal_req_seq = 0u;
static uint64_t g_eis_human_events = 0u;
static int32_t g_eis_paused = 0;
static int32_t g_eis_active = 0;
static DBusConnection *g_portal_conn = NULL;
static int g_portal_pw_fd = -1;
static uint32_t g_portal_pw_node_id = 0u;

static void dracua_ei_live_close(void);

static void dracua_dbus_release_conn(DBusConnection *conn) {
    if (conn != NULL && g_dbus.connection_close != NULL && g_dbus.connection_unref != NULL) {
        g_dbus.connection_close(conn);
        g_dbus.connection_unref(conn);
    }
}

DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_portal_dup_pw_stream(int *out_fd, uint32_t *out_node_id) {
    if (!out_fd || !out_node_id) return DRACUA_LINUX_ERR_INVALID_ARG;
    *out_fd = -1; *out_node_id = 0u;
    pthread_mutex_lock(&g_state_mu);
    uint32_t nid = g_portal_pw_node_id;
    int dup_fd = (g_portal_pw_fd >= 0 && nid != 0u) ? dup(g_portal_pw_fd) : -1;
    pthread_mutex_unlock(&g_state_mu);
    if (dup_fd < 0) return DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE;
    *out_fd = dup_fd; *out_node_id = nid;
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_RUNTIME_INTERNAL void dracua_portal_close_conn(void) {
    pthread_mutex_lock(&g_state_mu);
    DBusConnection *old_conn = g_portal_conn; int old_pw_fd = g_portal_pw_fd;
    g_portal_conn = NULL; g_portal_pw_fd = -1; g_portal_pw_node_id = 0u;
    g_eis_active = 0; g_eis_paused = 0;
    pthread_mutex_unlock(&g_state_mu);
    dracua_ei_live_close();
    if (old_pw_fd >= 0) close(old_pw_fd);
    dracua_dbus_release_conn(old_conn);
}

DRACUA_LINUX_RUNTIME_INTERNAL void dracua_portal_reset_state(void) {
    pthread_mutex_lock(&g_state_mu);
    g_portal_req_seq = 0u; g_eis_human_events = 0u;
    pthread_mutex_unlock(&g_state_mu);
    dracua_portal_close_conn();
}

static int dracua_has_dotdot(const char *path) {
    if (path == NULL) {
        return 1;
    }
    if (strcmp(path, "..") == 0 || strncmp(path, "../", 3u) == 0) {
        return 1;
    }
    if (strstr(path, "/../") != NULL) {
        return 1;
    }
    size_t len = strlen(path);
    if (len >= 3u && strcmp(path + len - 3u, "/..") == 0) {
        return 1;
    }
    return 0;
}

static int dracua_vault_paths(char *dir_out, size_t dir_cap, char *file_out, size_t file_cap) {
    const char *xdg = getenv("XDG_STATE_HOME");
    char base[512];
    if (xdg != NULL && xdg[0] != '\0') {
        if (xdg[0] != '/' || dracua_has_dotdot(xdg)) {
            return 0;
        }
        int n = snprintf(base, sizeof(base), "%s/dracua", xdg);
        if (n <= 0 || (size_t)n >= sizeof(base)) {
            return 0;
        }
    } else {
        const char *home = getenv("HOME");
        if (home == NULL || home[0] != '/' || dracua_has_dotdot(home)) {
            return 0;
        }
        int n = snprintf(base, sizeof(base), "%s/.local/state/dracua", home);
        if (n <= 0 || (size_t)n >= sizeof(base)) {
            return 0;
        }
    }
    if (dracua_has_dotdot(base)) {
        return 0;
    }
    int dn = snprintf(dir_out, dir_cap, "%s", base);
    int fn = snprintf(file_out, file_cap, "%s/portal_restore.token", base);
    return (dn > 0 && (size_t)dn < dir_cap && fn > 0 && (size_t)fn < file_cap);
}

static int dracua_mkdir_p_0700(const char *dir) {
    char tmp[640];
    size_t len = strlen(dir);
    if (len == 0u || len >= sizeof(tmp) || dir[0] != '/' || dracua_has_dotdot(dir)) {
        return 0;
    }
    memcpy(tmp, dir, len + 1u);
    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0700) != 0 && errno != EEXIST) {
                return 0;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0700) != 0 && errno != EEXIST) {
        return 0;
    }
    struct stat st;
    if (lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return 0;
    }
    (void)chmod(dir, 0700);
    return 1;
}

static size_t dracua_vault_load_token(uint8_t *out, size_t out_cap) {
    if (out != NULL && out_cap > 0u) {
        dracua_secure_zero(out, out_cap);
    }
    char dir[640];
    char path[704];
    if (!dracua_vault_paths(dir, sizeof(dir), path, sizeof(path))) {
        return 0u;
    }
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        (size_t)st.st_size > out_cap || (size_t)st.st_size > DRACUA_PORTAL_TOKEN_MAX) {
        return 0u;
    }
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        return 0u;
    }
    ssize_t n = read(fd, out, out_cap);
    close(fd);
    if (n <= 0) {
        dracua_secure_zero(out, out_cap);
        return 0u;
    }
    dracua_linux_restore_meta_t meta;
    if (dracua_linux_validate_restore_token_meta(out, (size_t)n, 2u, &meta) != DRACUA_LINUX_OK) {
        dracua_secure_zero(out, out_cap);
        return 0u;
    }
    return (size_t)n;
}

static int dracua_vault_save_token(const uint8_t *raw, size_t raw_len, uint32_t persist_mode) {
    if (raw == NULL || raw_len == 0u || raw_len > DRACUA_PORTAL_TOKEN_MAX || persist_mode == 0u) {
        return 0;
    }
    dracua_linux_restore_meta_t meta;
    if (dracua_linux_validate_restore_token_meta(raw, raw_len, persist_mode, &meta) !=
        DRACUA_LINUX_OK) {
        return 0;
    }
    char dir[640];
    char path[704];
    char tmp_path[768];
    if (!dracua_vault_paths(dir, sizeof(dir), path, sizeof(path))) {
        return 0;
    }
    if (!dracua_mkdir_p_0700(dir)) {
        return 0;
    }
    pthread_mutex_lock(&g_state_mu);
    uint64_t seq = ++g_portal_req_seq;
    pthread_mutex_unlock(&g_state_mu);
    int tn = snprintf(tmp_path, sizeof(tmp_path), "%s/.portal_restore.tmp.%ld.%llu", dir,
                      (long)getpid(), (unsigned long long)seq);
    if (tn <= 0 || (size_t)tn >= sizeof(tmp_path)) {
        return 0;
    }
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) {
        return 0;
    }
    size_t off = 0u;
    int ok = 1;
    while (off < raw_len) {
        ssize_t w = write(fd, raw + off, raw_len - off);
        if (w <= 0) {
            ok = 0;
            break;
        }
        off += (size_t)w;
    }
    if (ok && fsync(fd) != 0) {
        ok = 0;
    }
    if (close(fd) != 0) {
        ok = 0;
    }
    if (!ok || rename(tmp_path, path) != 0) {
        unlink(tmp_path);
        return 0;
    }
    return 1;
}

static void dracua_vault_delete_token(void) {
    char dir[640];
    char path[704];
    if (dracua_vault_paths(dir, sizeof(dir), path, sizeof(path))) {
        (void)unlink(path);
    }
}

/* ---------------------------------------------------------------- portal D-Bus handshake */

static int32_t dracua_portal_iface_version(DBusConnection *conn, const char *iface_name) {
    if (!g_dbus.loaded || conn == NULL || iface_name == NULL) {
        return 0;
    }
    const char *prop = "version";
    DBusMessage *msg = g_dbus.message_new_method_call(
        DRACUA_PORTAL_BUS, DRACUA_PORTAL_PATH, "org.freedesktop.DBus.Properties", "Get");
    if (msg == NULL) {
        return 0;
    }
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
    uint32_t ver = 0u;
    DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) &&
        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_VARIANT) {
        DBusMessageIter sub;
        g_dbus.message_iter_recurse(&it, &sub);
        if (g_dbus.message_iter_get_arg_type(&sub) == DRACUA_DBUS_TYPE_UINT32) {
            g_dbus.message_iter_get_basic(&sub, &ver);
        }
    }
    g_dbus.message_unref(reply);
    return (int32_t)ver;
}

/* Subscribes to Request.Response before sending any mutating portal call. */
static int dracua_portal_subscribe_response(DBusConnection *conn) {
    if (g_dbus.bus_add_match == NULL) {
        return 1; /* mock harness without match rule API handles inline replies */
    }
    const char *rule = "type='signal',interface='org.freedesktop.portal.Request',member='Response'";
    DBusError err;
    g_dbus.error_init(&err);
    g_dbus.bus_add_match(conn, rule, &err);
    if (g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        return 0;
    }
    return 1;
}

static int dracua_portal_wait_response(DBusConnection *conn, const char *req_path,
                                       int64_t deadline_ms, uint32_t *out_status,
                                       char *out_session, size_t sess_cap,
                                       uint8_t *out_token, size_t token_cap,
                                       size_t *out_token_len, uint32_t *out_pw_node_id) {
    *out_status = 2u;
    if (out_session != NULL && sess_cap > 0u) {
        out_session[0] = '\0';
    }
    if (out_token_len != NULL) {
        *out_token_len = 0u;
    }
    if (out_pw_node_id != NULL) {
        *out_pw_node_id = 0u;
    }
    if (g_dbus.connection_read_write == NULL || g_dbus.connection_pop_message == NULL ||
        g_dbus.message_is_signal == NULL || g_dbus.message_get_path == NULL) {
        return 0;
    }

    for (;;) {
        int64_t now = dracua_mono_ms();
        if (deadline_ms > 0 && now >= deadline_ms) {
            return -1;
        }
        int slice = 100;
        if (deadline_ms > 0 && now >= 0) {
            int64_t rem = deadline_ms - now;
            if (rem < slice) {
                slice = (int)rem;
            }
            if (slice < 1) {
                slice = 1;
            }
        }
        (void)g_dbus.connection_read_write(conn, slice);
        for (;;) {
            DBusMessage *msg = g_dbus.connection_pop_message(conn);
            if (msg == NULL) {
                break;
            }
            const char *mpath = g_dbus.message_get_path(msg);
            if (g_dbus.message_is_signal(msg, DRACUA_PORTAL_IFACE_REQ, "Response") &&
                (req_path == NULL || req_path[0] == '\0' ||
                 (mpath != NULL && strcmp(mpath, req_path) == 0))) {
                DBusMessageIter it;
                if (g_dbus.message_iter_init(msg, &it) &&
                    g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_UINT32) {
                    g_dbus.message_iter_get_basic(&it, out_status);
                    if (g_dbus.message_iter_next(&it) &&
                        g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_ARRAY) {
                        DBusMessageIter entry;
                        g_dbus.message_iter_recurse(&it, &entry);
                        while (g_dbus.message_iter_get_arg_type(&entry) ==
                               DRACUA_DBUS_TYPE_DICT_ENTRY) {
                            DBusMessageIter kv;
                            g_dbus.message_iter_recurse(&entry, &kv);
                            const char *key = NULL;
                            if (g_dbus.message_iter_get_arg_type(&kv) == DRACUA_DBUS_TYPE_STRING) {
                                g_dbus.message_iter_get_basic(&kv, &key);
                                if (key != NULL && g_dbus.message_iter_next(&kv) &&
                                    g_dbus.message_iter_get_arg_type(&kv) ==
                                        DRACUA_DBUS_TYPE_VARIANT) {
                                    DBusMessageIter vv;
                                    g_dbus.message_iter_recurse(&kv, &vv);
                                    int vtype = g_dbus.message_iter_get_arg_type(&vv);
                                    if (vtype == DRACUA_DBUS_TYPE_STRING) {
                                        const char *val = NULL;
                                        g_dbus.message_iter_get_basic(&vv, &val);
                                        if (val != NULL && strcmp(key, "session_handle") == 0 &&
                                            out_session != NULL && sess_cap > 0u) {
                                            snprintf(out_session, sess_cap, "%s", val);
                                        } else if (val != NULL &&
                                                   strcmp(key, "restore_token") == 0 &&
                                                   out_token != NULL && out_token_len != NULL) {
                                            size_t vlen = strlen(val);
                                            if (vlen > 0u && vlen <= token_cap) {
                                                memcpy(out_token, val, vlen);
                                                *out_token_len = vlen;
                                            }
                                        }
                                    } else if (vtype == DRACUA_DBUS_TYPE_ARRAY && strcmp(key, "streams") == 0 &&
                                               out_pw_node_id && !*out_pw_node_id) {
                                        DBusMessageIter sa, st; uint32_t nid = 0u;
                                        g_dbus.message_iter_recurse(&vv, &sa);
                                        if (g_dbus.message_iter_get_arg_type(&sa) == DRACUA_DBUS_TYPE_STRUCT) {
                                            g_dbus.message_iter_recurse(&sa, &st);
                                            if (g_dbus.message_iter_get_arg_type(&st) == DRACUA_DBUS_TYPE_UINT32) {
                                                g_dbus.message_iter_get_basic(&st, &nid);
                                                if (nid) *out_pw_node_id = nid;
                                            }
                                        }
                                    }
                                }
                            }
                            if (!g_dbus.message_iter_next(&entry)) {
                                break;
                            }
                        }
                    }
                }
                g_dbus.message_unref(msg);
                return 1;
            }
            g_dbus.message_unref(msg);
        }
    }
}

static int dracua_portal_send_step(DBusConnection *conn, const char *iface, const char *method,
                                   const char *session_handle, const char *req_token,
                                   const uint8_t *restore_token, size_t restore_len,
                                   uint32_t persist_mode, int64_t deadline_ms,
                                   uint32_t *out_status, char *out_session, size_t sess_cap,
                                   uint8_t *out_token, size_t token_cap, size_t *out_token_len,
                                   uint32_t *out_pw_node_id) {
    DBusMessage *msg = g_dbus.message_new_method_call(DRACUA_PORTAL_BUS, DRACUA_PORTAL_PATH,
                                                      iface, method);
    if (msg == NULL) {
        return 0;
    }
    g_dbus.message_set_auto_start(msg, 0);

    /* Record options cleanly when libdbus iter append helpers are available. */
    if (g_dbus.message_iter_init_append != NULL && g_dbus.message_iter_open_container != NULL &&
        g_dbus.message_iter_close_container != NULL && g_dbus.message_iter_append_basic != NULL) {
        DBusMessageIter iter;
        g_dbus.message_iter_init_append(msg, &iter);
        if (session_handle != NULL && session_handle[0] != '\0') {
            (void)g_dbus.message_iter_append_basic(&iter, DRACUA_DBUS_TYPE_OBJECT_PATH,
                                                   &session_handle);
        }
        if (strcmp(method, "Start") == 0) {
            const char *parent_window = "";
            (void)g_dbus.message_iter_append_basic(&iter, DRACUA_DBUS_TYPE_STRING,
                                                   &parent_window);
        }
        DBusMessageIter dict;
        if (g_dbus.message_iter_open_container(&iter, DRACUA_DBUS_TYPE_ARRAY, "{sv}", &dict)) {
            if (req_token != NULL && req_token[0] != '\0') {
                DBusMessageIter ent, var;
                const char *k = "handle_token";
                if (g_dbus.message_iter_open_container(&dict, DRACUA_DBUS_TYPE_DICT_ENTRY, NULL,
                                                       &ent)) {
                    (void)g_dbus.message_iter_append_basic(&ent, DRACUA_DBUS_TYPE_STRING, &k);
                    if (g_dbus.message_iter_open_container(&ent, DRACUA_DBUS_TYPE_VARIANT, "s",
                                                           &var)) {
                        (void)g_dbus.message_iter_append_basic(&var, DRACUA_DBUS_TYPE_STRING,
                                                               &req_token);
                        (void)g_dbus.message_iter_close_container(&ent, &var);
                    }
                    (void)g_dbus.message_iter_close_container(&dict, &ent);
                }
            }
            if (strcmp(method, "CreateSession") == 0) {
                DBusMessageIter ent, var;
                const char *k = "session_handle_token";
                const char *sess_tok = "dracua_session";
                if (g_dbus.message_iter_open_container(&dict, DRACUA_DBUS_TYPE_DICT_ENTRY, NULL,
                                                       &ent)) {
                    (void)g_dbus.message_iter_append_basic(&ent, DRACUA_DBUS_TYPE_STRING, &k);
                    if (g_dbus.message_iter_open_container(&ent, DRACUA_DBUS_TYPE_VARIANT, "s",
                                                           &var)) {
                        (void)g_dbus.message_iter_append_basic(&var, DRACUA_DBUS_TYPE_STRING,
                                                               &sess_tok);
                        (void)g_dbus.message_iter_close_container(&ent, &var);
                    }
                    (void)g_dbus.message_iter_close_container(&dict, &ent);
                }
            }
            if (persist_mode > 0u) {
                DBusMessageIter ent, var;
                const char *k = "persist_mode";
                if (g_dbus.message_iter_open_container(&dict, DRACUA_DBUS_TYPE_DICT_ENTRY, NULL,
                                                       &ent)) {
                    (void)g_dbus.message_iter_append_basic(&ent, DRACUA_DBUS_TYPE_STRING, &k);
                    if (g_dbus.message_iter_open_container(&ent, DRACUA_DBUS_TYPE_VARIANT, "u",
                                                           &var)) {
                        (void)g_dbus.message_iter_append_basic(&var, DRACUA_DBUS_TYPE_UINT32,
                                                               &persist_mode);
                        (void)g_dbus.message_iter_close_container(&ent, &var);
                    }
                    (void)g_dbus.message_iter_close_container(&dict, &ent);
                }
            }
            if (restore_token != NULL && restore_len > 0u && restore_len <= DRACUA_PORTAL_TOKEN_MAX) {
                char rt_cstr[DRACUA_PORTAL_TOKEN_MAX + 1u];
                memcpy(rt_cstr, restore_token, restore_len);
                rt_cstr[restore_len] = '\0';
                const char *rtp = rt_cstr;
                const char *k = "restore_token";
                DBusMessageIter ent, var;
                if (g_dbus.message_iter_open_container(&dict, DRACUA_DBUS_TYPE_DICT_ENTRY, NULL,
                                                       &ent)) {
                    (void)g_dbus.message_iter_append_basic(&ent, DRACUA_DBUS_TYPE_STRING, &k);
                    if (g_dbus.message_iter_open_container(&ent, DRACUA_DBUS_TYPE_VARIANT, "s",
                                                           &var)) {
                        (void)g_dbus.message_iter_append_basic(&var, DRACUA_DBUS_TYPE_STRING, &rtp);
                        (void)g_dbus.message_iter_close_container(&ent, &var);
                    }
                    (void)g_dbus.message_iter_close_container(&dict, &ent);
                }
                dracua_secure_zero(rt_cstr, sizeof(rt_cstr));
            }
            (void)g_dbus.message_iter_close_container(&iter, &dict);
        }
    }

    DBusError err;
    g_dbus.error_init(&err);
    DBusMessage *reply = g_dbus.connection_send_with_reply_and_block(conn, msg, 1500, &err);
    g_dbus.message_unref(msg);
    if (reply == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        if (reply != NULL) {
            g_dbus.message_unref(reply);
        }
        return 0;
    }
    char req_path[256];
    req_path[0] = '\0';
    DBusMessageIter rit;
    if (g_dbus.message_iter_init(reply, &rit)) {
        int t = g_dbus.message_iter_get_arg_type(&rit);
        if (t == DRACUA_DBUS_TYPE_OBJECT_PATH || t == DRACUA_DBUS_TYPE_STRING) {
            const char *p = NULL;
            g_dbus.message_iter_get_basic(&rit, &p);
            if (p != NULL) {
                snprintf(req_path, sizeof(req_path), "%s", p);
            }
        }
    }
    g_dbus.message_unref(reply);

    return dracua_portal_wait_response(conn, req_path, deadline_ms, out_status, out_session,
                                       sess_cap, out_token, token_cap, out_token_len,
                                       out_pw_node_id);
}

/* Shared helper for portal methods taking (o session_handle, a{sv} options) -> h fd. */
static int dracua_portal_call_fd(DBusConnection *conn, const char *iface, const char *method,
                                 const char *session_handle) {
    if (!conn || !session_handle || !session_handle[0]) return -1;
    DBusMessage *msg = g_dbus.message_new_method_call(DRACUA_PORTAL_BUS, DRACUA_PORTAL_PATH, iface, method);
    if (!msg) return -1;
    g_dbus.message_set_auto_start(msg, 0);
    if (g_dbus.message_iter_init_append && g_dbus.message_iter_open_container &&
        g_dbus.message_iter_close_container && g_dbus.message_iter_append_basic) {
        DBusMessageIter iter, dict;
        g_dbus.message_iter_init_append(msg, &iter);
        (void)g_dbus.message_iter_append_basic(&iter, DRACUA_DBUS_TYPE_OBJECT_PATH, &session_handle);
        if (g_dbus.message_iter_open_container(&iter, DRACUA_DBUS_TYPE_ARRAY, "{sv}", &dict))
            (void)g_dbus.message_iter_close_container(&iter, &dict);
    }
    DBusError err; g_dbus.error_init(&err);
    DBusMessage *reply = g_dbus.connection_send_with_reply_and_block(conn, msg, 1500, &err);
    g_dbus.message_unref(msg);
    if (!reply || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err); if (reply) g_dbus.message_unref(reply); return -1;
    }
    int fd = -1; DBusMessageIter it;
    if (g_dbus.message_iter_init(reply, &it) && g_dbus.message_iter_get_arg_type(&it) == DRACUA_DBUS_TYPE_UNIX_FD)
        g_dbus.message_iter_get_basic(&it, &fd);
    g_dbus.message_unref(reply);
    return fd;
}

/* ---------------------------------------------------------------- runtime libei.so.1 sender */
enum { EI_PTR = 0, EI_BTN = 1, EI_SCR = 2, EI_KBD = 3 };
typedef struct {
    dracua_ei_t *ei; dracua_ei_device_t *dev[4]; int emul[4], ptr_is_abs, seat_bound; uint32_t seq;
} dracua_ei_client_t;
static pthread_mutex_t g_ei_mu = PTHREAD_MUTEX_INITIALIZER;
static dracua_ei_client_t g_ei_cli;

static void dracua_ei_clear_locked(void) {
    if (g_ei_cli.ei) {
        for (int i = 0; i < 4; i++) {
            dracua_ei_device_t *d = g_ei_cli.dev[i];
            if (d && g_ei_cli.emul[i] && g_pw.ei_device_stop_emulating) {
                g_pw.ei_device_stop_emulating(d);
                for (int j = i; j < 4; j++) if (g_ei_cli.dev[j] == d) g_ei_cli.emul[j] = 0;
            }
        }
        if (g_pw.ei_device_unref) for (int i = 0; i < 4; i++) if (g_ei_cli.dev[i]) (void)g_pw.ei_device_unref(g_ei_cli.dev[i]);
        if (g_pw.ei_get_event && g_pw.ei_event_unref)
            for (dracua_ei_event_t *ev; (ev = g_pw.ei_get_event(g_ei_cli.ei)) != NULL; ) (void)g_pw.ei_event_unref(ev);
        if (g_pw.ei_disconnect) g_pw.ei_disconnect(g_ei_cli.ei);
        if (g_pw.ei_unref) (void)g_pw.ei_unref(g_ei_cli.ei);
    }
    memset(&g_ei_cli, 0, sizeof(g_ei_cli));
}
static void dracua_ei_live_close(void) { pthread_mutex_lock(&g_ei_mu); dracua_ei_clear_locked(); pthread_mutex_unlock(&g_ei_mu); }
static void dracua_ei_set_slot_locked(int s, dracua_ei_device_t *d) {
    if (g_ei_cli.dev[s]) (void)g_pw.ei_device_unref(g_ei_cli.dev[s]);
    g_ei_cli.dev[s] = d ? g_pw.ei_device_ref(d) : NULL; g_ei_cli.emul[s] = 0;
}

static int32_t dracua_ei_drain_locked(int *out_saw) {
    static const int SEATS[5] = {DRACUA_EI_CAP_POINTER_ABSOLUTE, DRACUA_EI_CAP_POINTER, DRACUA_EI_CAP_BUTTON, DRACUA_EI_CAP_SCROLL, DRACUA_EI_CAP_KEYBOARD};
    static const int DEVS[3] = {DRACUA_EI_CAP_BUTTON, DRACUA_EI_CAP_SCROLL, DRACUA_EI_CAP_KEYBOARD};
    int32_t surfaced = DRACUA_EI_EVENT_NONE;
    for (dracua_ei_event_t *ev; (ev = g_pw.ei_get_event(g_ei_cli.ei)) != NULL; ) {
        if (out_saw) *out_saw = 1;
        int t = g_pw.ei_event_get_type(ev);
        if (t == DRACUA_EI_EVENT_SEAT_ADDED) {
            dracua_ei_seat_t *seat = g_pw.ei_event_get_seat(ev);
            for (int i = 0; seat && i < 5; i++)
                if (g_pw.ei_seat_has_capability(seat, SEATS[i])) g_pw.ei_seat_bind_capabilities(seat, SEATS[i], 0);
            if (seat) g_ei_cli.seat_bound = 1;
        } else if (t == DRACUA_EI_EVENT_DEVICE_ADDED) {
            dracua_ei_device_t *d = g_pw.ei_event_get_device(ev);
            if (d) {
                if (g_pw.ei_device_has_capability(d, DRACUA_EI_CAP_POINTER_ABSOLUTE) && (!g_ei_cli.dev[EI_PTR] || !g_ei_cli.ptr_is_abs)) {
                    dracua_ei_set_slot_locked(EI_PTR, d); g_ei_cli.ptr_is_abs = 1;
                } else if (g_pw.ei_device_has_capability(d, DRACUA_EI_CAP_POINTER) && !g_ei_cli.dev[EI_PTR]) {
                    dracua_ei_set_slot_locked(EI_PTR, d); g_ei_cli.ptr_is_abs = 0;
                }
                for (int i = 0; i < 3; i++)
                    if (!g_ei_cli.dev[i + 1] && g_pw.ei_device_has_capability(d, DEVS[i])) dracua_ei_set_slot_locked(i + 1, d);
            }
        } else if (t == DRACUA_EI_EVENT_DEVICE_REMOVED) {
            dracua_ei_device_t *d = g_pw.ei_event_get_device(ev);
            for (int i = 0; d && i < 4; i++) if (g_ei_cli.dev[i] == d) { dracua_ei_set_slot_locked(i, NULL); if (i == EI_PTR) g_ei_cli.ptr_is_abs = 0; }
        } else if (t == DRACUA_EI_EVENT_DEVICE_PAUSED) memset(g_ei_cli.emul, 0, sizeof(g_ei_cli.emul));
        (void)g_pw.ei_event_unref(ev);
        if (t == DRACUA_EI_EVENT_DISCONNECT ||
            (t == DRACUA_EI_EVENT_DEVICE_PAUSED && surfaced != DRACUA_EI_EVENT_DISCONNECT) ||
            (t == DRACUA_EI_EVENT_DEVICE_RESUMED && surfaced == DRACUA_EI_EVENT_NONE)) surfaced = t;
    }
    return surfaced;
}

static int32_t dracua_ei_live_attach_fd(int fd) {
    dracua_ei_live_close();
    if (!g_pw.loaded_ei_client || fd < 0) { if (fd >= 0) close(fd); return DRACUA_LINUX_ERR_UNSUPPORTED; }
    pthread_mutex_lock(&g_ei_mu);
    dracua_ei_t *ei = g_pw.ei_new_sender(NULL);
    if (!ei) { pthread_mutex_unlock(&g_ei_mu); close(fd); return DRACUA_LINUX_ERR_INTERNAL; }
    g_pw.ei_configure_name(ei, "dracua");
    if (g_pw.ei_setup_backend_fd(ei, fd) != 0) {
        (void)g_pw.ei_unref(ei); pthread_mutex_unlock(&g_ei_mu); close(fd); return DRACUA_LINUX_ERR_PERMISSION_MISSING;
    }
    g_ei_cli.ei = ei;
    int64_t start_ms = dracua_mono_ms(), deadline_ms = (start_ms >= 0) ? (start_ms + 500) : 0;
    for (int iter = 0; iter < 32; iter++) {
        int ei_fd = g_pw.ei_get_fd(ei);
        if (ei_fd >= 0) {
            struct pollfd pfd = {ei_fd, POLLIN, 0};
            int tmo = (g_ei_cli.seat_bound && (g_ei_cli.dev[EI_PTR] || g_ei_cli.dev[EI_KBD])) ? 0 : 25;
            if (poll(&pfd, 1, tmo) <= 0) {
                if (g_ei_cli.seat_bound || (deadline_ms > 0 && dracua_mono_ms() >= deadline_ms)) break;
                continue;
            }
        }
        g_pw.ei_dispatch(ei);
        int saw = 0;
        if (dracua_ei_drain_locked(&saw) == DRACUA_EI_EVENT_DISCONNECT) {
            dracua_ei_clear_locked(); pthread_mutex_unlock(&g_ei_mu); return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
        }
        if ((!saw && ei_fd < 0) || (deadline_ms > 0 && dracua_mono_ms() >= deadline_ms)) break;
    }
    pthread_mutex_unlock(&g_ei_mu);
    return DRACUA_LINUX_OK;
}

static int32_t dracua_ei_live_poll_event(void) {
    pthread_mutex_lock(&g_ei_mu);
    if (!g_pw.loaded_ei_client || !g_ei_cli.ei) { pthread_mutex_unlock(&g_ei_mu); return DRACUA_EI_EVENT_NONE; }
    int ei_fd = g_pw.ei_get_fd(g_ei_cli.ei); struct pollfd pfd = {ei_fd, POLLIN, 0};
    if (ei_fd < 0 || (poll(&pfd, 1, 0) > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)))) g_pw.ei_dispatch(g_ei_cli.ei);
    int32_t ev = dracua_ei_drain_locked(NULL);
    pthread_mutex_unlock(&g_ei_mu);
    return ev;
}

static void dracua_ei_emul_locked(int slot) {
    dracua_ei_device_t *d = g_ei_cli.dev[slot];
    if (!d || g_ei_cli.emul[slot]) return;
    int already = 0;
    for (int i = 0; i < 4; i++) if (g_ei_cli.dev[i] == d && g_ei_cli.emul[i]) already = 1;
    if (!already) g_pw.ei_device_start_emulating(d, ++g_ei_cli.seq);
    g_ei_cli.emul[slot] = 1;
}
static void dracua_ei_frame_locked(int s) { g_pw.ei_device_frame(g_ei_cli.dev[s], g_pw.ei_now(g_ei_cli.ei)); }
static void dracua_ei_move_locked(double x, double y) { dracua_ei_emul_locked(EI_PTR); g_pw.ei_device_pointer_motion_absolute(g_ei_cli.dev[EI_PTR], x, y); dracua_ei_frame_locked(EI_PTR); }
static void dracua_ei_btn_locked(uint32_t b, bool p) { dracua_ei_emul_locked(EI_BTN); g_pw.ei_device_button_button(g_ei_cli.dev[EI_BTN], b, p); dracua_ei_frame_locked(EI_BTN); }

static int dracua_ascii_to_evdev(unsigned char ch, uint32_t *out_code, int *out_shift) {
    static const char *UN = "1234567890-=\tqwertyuiop[]\nasdfghjkl;'`\\zxcvbnm,./ ";
    static const char *SH = "!@#$%^&*()_+\tQWERTYUIOP{}\nASDFGHJKL:\"~|ZXCVBNM<>? ";
    static const uint32_t CODE[50] = {2,3,4,5,6,7,8,9,10,11,12,13,15,16,17,18,19,20,21,22,23,24,25,26,27,28,30,31,32,33,34,35,36,37,38,39,40,41,43,44,45,46,47,48,49,50,51,52,53,57};
    for (size_t i = 0u; i < 50u; i++) {
        if ((unsigned char)UN[i] == ch) { *out_code = CODE[i]; *out_shift = 0; return 1; }
        if ((unsigned char)SH[i] == ch && ch != '\t' && ch != '\n' && ch != ' ') { *out_code = CODE[i]; *out_shift = 1; return 1; }
    }
    return 0;
}

static void dracua_ei_mods_locked(uint32_t mods, bool press) {
    if (!mods || !g_ei_cli.dev[EI_KBD]) return;
    dracua_ei_emul_locked(EI_KBD);
    static const uint32_t B[4] = {DRACUA_LINUX_MODIFIER_CONTROL, DRACUA_LINUX_MODIFIER_SHIFT, DRACUA_LINUX_MODIFIER_ALT, DRACUA_LINUX_MODIFIER_SUPER}, C[4] = {29u, 42u, 56u, 125u};
    for (int i = 0; i < 4; i++) { int k = press ? i : (3 - i); if (mods & B[k]) g_pw.ei_device_keyboard_key(g_ei_cli.dev[EI_KBD], C[k], press); }
    dracua_ei_frame_locked(EI_KBD);
}

static int32_t dracua_ei_live_send_event(const dracua_linux_event_t *ev, const uint8_t *txt, size_t len) {
    pthread_mutex_lock(&g_ei_mu);
    if (!g_pw.loaded_ei_client || !g_ei_cli.ei) { pthread_mutex_unlock(&g_ei_mu); return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED; }
    if (ev->modifiers && !g_ei_cli.dev[EI_KBD]) { pthread_mutex_unlock(&g_ei_mu); return DRACUA_LINUX_ERR_PERMISSION_MISSING; }
    int32_t rc = DRACUA_LINUX_OK;
    if (ev->kind == DRACUA_LINUX_EVENT_MOUSE_MOVE) {
        if (!g_ei_cli.dev[EI_PTR] || !g_ei_cli.ptr_is_abs) rc = DRACUA_LINUX_ERR_PERMISSION_MISSING;
        else dracua_ei_move_locked(ev->local_x, ev->local_y);
    } else if (ev->kind == DRACUA_LINUX_EVENT_MOUSE_CLICK || ev->kind == DRACUA_LINUX_EVENT_MOUSE_DRAG) {
        uint32_t btn = (ev->button == 0u) ? 0x110u : (ev->button == 1u ? 0x111u : 0x112u); double tx = 0.0, ty = 0.0;
        if (ev->button > 2u || (ev->kind == DRACUA_LINUX_EVENT_MOUSE_DRAG && dracua_linux_parse_drag_target(txt, len, &tx, &ty) != DRACUA_LINUX_OK)) rc = DRACUA_LINUX_ERR_INVALID_ARG;
        else if (!g_ei_cli.dev[EI_PTR] || !g_ei_cli.ptr_is_abs || !g_ei_cli.dev[EI_BTN]) rc = DRACUA_LINUX_ERR_PERMISSION_MISSING;
        else {
            dracua_ei_mods_locked(ev->modifiers, true); dracua_ei_move_locked(ev->local_x, ev->local_y);
            if (ev->kind == DRACUA_LINUX_EVENT_MOUSE_DRAG) { dracua_ei_btn_locked(btn, true); dracua_ei_move_locked(tx, ty); dracua_ei_btn_locked(btn, false); }
            else for (uint32_t i = 0u, n = ev->click_count ? ev->click_count : 1u; i < n; i++) { dracua_ei_btn_locked(btn, true); dracua_ei_btn_locked(btn, false); }
            dracua_ei_mods_locked(ev->modifiers, false);
        }
    } else if (ev->kind == DRACUA_LINUX_EVENT_MOUSE_SCROLL) {
        if (!g_ei_cli.dev[EI_SCR]) rc = DRACUA_LINUX_ERR_PERMISSION_MISSING;
        else {
            if (g_ei_cli.dev[EI_PTR] && g_ei_cli.ptr_is_abs) dracua_ei_move_locked(ev->local_x, ev->local_y);
            int32_t s = (int32_t)(ev->click_count ? ev->click_count : 1u) * 120;
            dracua_ei_emul_locked(EI_SCR);
            g_pw.ei_device_scroll_discrete(g_ei_cli.dev[EI_SCR], ev->button == 2u ? -s : (ev->button == 3u ? s : 0), ev->button == 0u ? -s : (ev->button == 1u ? s : 0));
            dracua_ei_frame_locked(EI_SCR);
        }
    } else if (ev->kind == DRACUA_LINUX_EVENT_KEY_CODE || ev->kind == DRACUA_LINUX_EVENT_KEY_NAME) {
        uint32_t code = ev->button; int sh = 0;
        if (!g_ei_cli.dev[EI_KBD]) rc = DRACUA_LINUX_ERR_PERMISSION_MISSING;
        else if (ev->kind == DRACUA_LINUX_EVENT_KEY_NAME && (!txt || len != 1u || !dracua_ascii_to_evdev(txt[0], &code, &sh))) rc = DRACUA_LINUX_ERR_UNSUPPORTED;
        else {
            uint32_t mods = ev->modifiers | (sh ? DRACUA_LINUX_MODIFIER_SHIFT : 0u);
            dracua_ei_emul_locked(EI_KBD); dracua_ei_mods_locked(mods, true);
            for (uint32_t i = 0u, n = ev->click_count ? ev->click_count : 1u; i < n; i++) {
                g_pw.ei_device_keyboard_key(g_ei_cli.dev[EI_KBD], code, true); dracua_ei_frame_locked(EI_KBD);
                g_pw.ei_device_keyboard_key(g_ei_cli.dev[EI_KBD], code, false); dracua_ei_frame_locked(EI_KBD);
            }
            dracua_ei_mods_locked(mods, false);
        }
    } else if (ev->kind == DRACUA_LINUX_EVENT_TEXT_UNICODE) {
        if (!g_ei_cli.dev[EI_KBD]) rc = DRACUA_LINUX_ERR_PERMISSION_MISSING;
        else {
            for (size_t i = 0u; i < len; i++) { uint32_t c = 0u; int sh = 0; if (!txt || !dracua_ascii_to_evdev(txt[i], &c, &sh)) { rc = DRACUA_LINUX_ERR_UNSUPPORTED; break; } }
            if (rc == DRACUA_LINUX_OK) {
                dracua_ei_emul_locked(EI_KBD);
                for (size_t i = 0u; i < len; i++) {
                    uint32_t c = 0u; int sh = 0; (void)dracua_ascii_to_evdev(txt[i], &c, &sh);
                    if (sh) g_pw.ei_device_keyboard_key(g_ei_cli.dev[EI_KBD], 42u, true);
                    g_pw.ei_device_keyboard_key(g_ei_cli.dev[EI_KBD], c, true); dracua_ei_frame_locked(EI_KBD);
                    g_pw.ei_device_keyboard_key(g_ei_cli.dev[EI_KBD], c, false);
                    if (sh) g_pw.ei_device_keyboard_key(g_ei_cli.dev[EI_KBD], 42u, false);
                    dracua_ei_frame_locked(EI_KBD);
                }
            }
        }
    } else rc = DRACUA_LINUX_ERR_UNSUPPORTED;
    pthread_mutex_unlock(&g_ei_mu);
    return rc;
}

static int dracua_portal_connect_eis(DBusConnection *conn, const char *session_handle) {
    if (!g_pw.loaded_ei || !session_handle || !session_handle[0]) return 0;
    int fd = dracua_portal_call_fd(conn, DRACUA_PORTAL_IFACE_RD, "ConnectToEIS", session_handle);
    if (fd < 0) return 0;
    int32_t arc = g_pw.ei_attach_fd ? g_pw.ei_attach_fd(fd) : (g_pw.loaded_ei_client ? dracua_ei_live_attach_fd(fd) : (close(fd), DRACUA_LINUX_ERR_UNSUPPORTED));
    if (arc != DRACUA_LINUX_OK) return 0;
    pthread_mutex_lock(&g_state_mu); g_eis_active = 1; g_eis_paused = 0; pthread_mutex_unlock(&g_state_mu);
    return 1;
}

/* ---------------------------------------------------------------- ABI entrypoint & EIS */

static void dracua_portal_record_denial(dracua_linux_portal_state_t *out_state) {
    void (*ei_close_fn)(void) = NULL;
    pthread_mutex_lock(&g_state_mu);
    DBusConnection *old_conn = g_portal_conn;
    int old_pw_fd = g_portal_pw_fd;
    g_portal_conn = NULL;
    g_portal_pw_fd = -1;
    g_portal_pw_node_id = 0u;
    if (g_eis_active != 0 || g_portal_lc.state.eis_connected != 0) {
        ei_close_fn = g_pw.ei_close;
    }
    g_eis_active = 0;
    g_eis_paused = 0;
    g_portal_lc.active_handle = 0u;
    g_portal_lc.state.remote_desktop_active = 0;
    g_portal_lc.state.screencast_active = 0;
    g_portal_lc.state.eis_connected = 0;
    g_portal_lc.state.has_restore_token = 0;
    g_portal_lc.state.persist_mode = 0u;
    memset(&g_portal_lc.restore_meta, 0, sizeof(g_portal_lc.restore_meta));
    g_portal_lc.state.portal_grant_state = DRACUA_LINUX_PORTAL_DENIED;
    if (out_state != NULL) {
        *out_state = g_portal_lc.state;
    }
    pthread_mutex_unlock(&g_state_mu);
    dracua_ei_live_close();
    if (old_pw_fd >= 0) close(old_pw_fd);
    dracua_dbus_release_conn(old_conn);
    if (ei_close_fn != NULL) {
        ei_close_fn();
    }
    dracua_vault_delete_token();
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_portal_open(uint32_t want_flags, uint32_t persist_mode,
                                                     uint32_t timeout_ms,
                                                     uint64_t *out_session_handle,
                                                     dracua_linux_portal_state_t *out_state) {
    dracua_ensure_runtime_init();
    if (out_session_handle == NULL || out_state == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_session_handle = 0u;
    memset(out_state, 0, sizeof(*out_state));

    uint32_t allowed = DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP | DRACUA_LINUX_PORTAL_WANT_SCREENCAST;
    if (want_flags == 0u || (want_flags & ~allowed) != 0u || persist_mode > 2u ||
        timeout_ms == 0u || timeout_ms > 120000u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }

    int32_t session_kind = dracua_detect_session_kind();
    out_state->session_kind = session_kind;
    if (session_kind != DRACUA_LINUX_SESSION_WAYLAND &&
        session_kind != DRACUA_LINUX_SESSION_HEADLESS_WAYLAND) {
        out_state->portal_grant_state = DRACUA_LINUX_PORTAL_NOT_APPLICABLE;
        return DRACUA_LINUX_ERR_UNSUPPORTED;
    }
    if (!g_dbus.loaded) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }

    DBusError err;
    g_dbus.error_init(&err);
    DBusConnection *conn = g_dbus.bus_get_private(DRACUA_DBUS_BUS_SESSION, &err);
    if (conn == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        if (conn != NULL) {
            g_dbus.connection_close(conn);
            g_dbus.connection_unref(conn);
        }
        return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
    }
    g_dbus.connection_set_exit_on_disconnect(conn, 0);

    if (!dracua_dbus_name_has_owner(conn, DRACUA_PORTAL_BUS)) {
        g_dbus.connection_close(conn);
        g_dbus.connection_unref(conn);
        return DRACUA_LINUX_ERR_COMPOSITOR_UNSUPPORTED;
    }

    int32_t rd_ver = dracua_portal_iface_version(conn, DRACUA_PORTAL_IFACE_RD);
    int32_t sc_ver = dracua_portal_iface_version(conn, DRACUA_PORTAL_IFACE_SC);
    int want_rd = ((want_flags & DRACUA_LINUX_PORTAL_WANT_REMOTE_DESKTOP) != 0u);
    int want_sc = ((want_flags & DRACUA_LINUX_PORTAL_WANT_SCREENCAST) != 0u);

    /* wlroots ScreenCast-only handling: refuse RemoteDesktop-only, downgrade when both asked. */
    if (want_rd && rd_ver == 0) {
        if (!want_sc || sc_ver == 0) {
            g_dbus.connection_close(conn);
            g_dbus.connection_unref(conn);
            return DRACUA_LINUX_ERR_UNSUPPORTED;
        }
        want_rd = 0;
    }
    if (want_sc && sc_ver == 0 && !want_rd) {
        g_dbus.connection_close(conn);
        g_dbus.connection_unref(conn);
        return DRACUA_LINUX_ERR_UNSUPPORTED;
    }
    if (want_sc && sc_ver == 0) {
        want_sc = 0;
    }

    /* Subscribe to Request.Response BEFORE sending any portal method call. */
    if (!dracua_portal_subscribe_response(conn)) {
        g_dbus.connection_close(conn);
        g_dbus.connection_unref(conn);
        return DRACUA_LINUX_ERR_INTERNAL;
    }

    int64_t start_ms = dracua_mono_ms();
    int64_t deadline_ms = (start_ms >= 0) ? (start_ms + (int64_t)timeout_ms) : 0;
    const char *primary_iface = want_rd ? DRACUA_PORTAL_IFACE_RD : DRACUA_PORTAL_IFACE_SC;

    uint8_t saved_token[DRACUA_PORTAL_TOKEN_MAX];
    memset(saved_token, 0, sizeof(saved_token));
    size_t saved_len = (persist_mode > 0u) ? dracua_vault_load_token(saved_token, sizeof(saved_token))
                                           : 0u;
    uint8_t new_token[DRACUA_PORTAL_TOKEN_MAX];
    memset(new_token, 0, sizeof(new_token));
    size_t new_token_len = 0u;
    char session_handle[256];
    session_handle[0] = '\0';
    uint32_t resp = 2u;
    uint32_t pw_node_id = 0u;

    int step_rc = dracua_portal_send_step(conn, primary_iface, "CreateSession", NULL, "dracua_create",
                                          NULL, 0u, 0u, deadline_ms, &resp, session_handle,
                                          sizeof(session_handle), NULL, 0u, NULL, NULL);
    if (step_rc != 1 || resp != 0u || session_handle[0] == '\0') {
        dracua_secure_zero(saved_token, sizeof(saved_token));
        dracua_secure_zero(new_token, sizeof(new_token));
        dracua_dbus_release_conn(conn);
        if (step_rc == 1 && resp == 1u) {
            dracua_portal_record_denial(out_state);
        } else {
            pthread_mutex_lock(&g_state_mu);
            *out_state = g_portal_lc.state;
            pthread_mutex_unlock(&g_state_mu);
        }
        return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
    }

    if (want_rd) {
        step_rc = dracua_portal_send_step(conn, DRACUA_PORTAL_IFACE_RD, "SelectDevices",
                                          session_handle, "dracua_devices",
                                          saved_len ? saved_token : NULL, saved_len, persist_mode,
                                          deadline_ms, &resp, NULL, 0u, NULL, 0u, NULL, NULL);
        if (step_rc != 1 || resp != 0u) {
            dracua_secure_zero(saved_token, sizeof(saved_token));
            dracua_secure_zero(new_token, sizeof(new_token));
            dracua_dbus_release_conn(conn);
            if (step_rc == 1 && resp == 1u) {
                dracua_portal_record_denial(out_state);
            } else {
                pthread_mutex_lock(&g_state_mu);
                *out_state = g_portal_lc.state;
                pthread_mutex_unlock(&g_state_mu);
            }
            return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
        }
    }

    if (want_sc) {
        step_rc = dracua_portal_send_step(conn, DRACUA_PORTAL_IFACE_SC, "SelectSources",
                                          session_handle, "dracua_sources",
                                          (!want_rd && saved_len) ? saved_token : NULL,
                                          (!want_rd) ? saved_len : 0u,
                                          (!want_rd) ? persist_mode : 0u, deadline_ms, &resp, NULL,
                                          0u, NULL, 0u, NULL, NULL);
        if (step_rc != 1 || resp != 0u) {
            dracua_secure_zero(saved_token, sizeof(saved_token));
            dracua_secure_zero(new_token, sizeof(new_token));
            dracua_dbus_release_conn(conn);
            if (step_rc == 1 && resp == 1u) {
                dracua_portal_record_denial(out_state);
            } else {
                pthread_mutex_lock(&g_state_mu);
                *out_state = g_portal_lc.state;
                pthread_mutex_unlock(&g_state_mu);
            }
            return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
        }
    }

    step_rc = dracua_portal_send_step(conn, primary_iface, "Start", session_handle, "dracua_start",
                                      NULL, 0u, 0u, deadline_ms, &resp, NULL, 0u, new_token,
                                      sizeof(new_token), &new_token_len, &pw_node_id);
    dracua_secure_zero(saved_token, sizeof(saved_token));
    if (step_rc != 1 || resp != 0u) {
        dracua_secure_zero(new_token, sizeof(new_token));
        dracua_dbus_release_conn(conn);
        if (step_rc == 1 && resp == 1u) {
            dracua_portal_record_denial(out_state);
        } else {
            /* Only an explicit non-zero portal response invalidates a saved restore token;
             * Start timeouts (step_rc == -1) preserve the token and do not record DENIED. */
            if (step_rc == 1 && saved_len > 0u) {
                dracua_vault_delete_token();
            }
            pthread_mutex_lock(&g_state_mu);
            *out_state = g_portal_lc.state;
            pthread_mutex_unlock(&g_state_mu);
        }
        return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
    }

    int eis_ok = 0;
    if (want_rd) {
        eis_ok = dracua_portal_connect_eis(conn, session_handle);
    }
    int pw_fd = -1;
    if (want_sc && pw_node_id != 0u) {
        pw_fd = dracua_portal_call_fd(conn, DRACUA_PORTAL_IFACE_SC, "OpenPipeWireRemote",
                                      session_handle);
    }

    dracua_linux_restore_meta_t rmeta;
    memset(&rmeta, 0, sizeof(rmeta));
    if (new_token_len > 0u && persist_mode > 0u) {
        if (dracua_vault_save_token(new_token, new_token_len, persist_mode)) {
            (void)dracua_linux_validate_restore_token_meta(new_token, new_token_len, persist_mode,
                                                           &rmeta);
        }
    }
    dracua_secure_zero(new_token, sizeof(new_token));

    DBusConnection *old_conn = NULL;
    int old_pw_fd = -1;
    pthread_mutex_lock(&g_state_mu);
    int32_t arc = dracua_linux_portal_lifecycle_activate(&g_portal_lc, want_rd, want_sc, eis_ok,
                                                         rmeta.valid ? &rmeta : NULL,
                                                         out_session_handle);
    if (arc == DRACUA_LINUX_OK) {
        old_conn = g_portal_conn;
        old_pw_fd = g_portal_pw_fd;
        g_portal_conn = conn;
        g_portal_pw_fd = pw_fd;
        g_portal_pw_node_id = (pw_fd >= 0) ? pw_node_id : 0u;
        *out_state = g_portal_lc.state;
    }
    pthread_mutex_unlock(&g_state_mu);
    if (arc == DRACUA_LINUX_OK) {
        if (old_pw_fd >= 0) close(old_pw_fd);
        dracua_dbus_release_conn(old_conn);
    } else {
        if (pw_fd >= 0) close(pw_fd);
        dracua_dbus_release_conn(conn);
    }
    return arc;
}

static int32_t dracua_portal_poll_eis_once(void) {
    int32_t ev = (g_pw.ei_poll_event != NULL) ? g_pw.ei_poll_event() : dracua_ei_live_poll_event();
    if (ev == DRACUA_EI_EVENT_DEVICE_PAUSED) {
        pthread_mutex_lock(&g_state_mu);
        g_eis_paused = 1;
        g_eis_human_events++;
        pthread_mutex_unlock(&g_state_mu);
        return DRACUA_EI_EVENT_DEVICE_PAUSED;
    }
    if (ev == DRACUA_EI_EVENT_DEVICE_RESUMED) {
        pthread_mutex_lock(&g_state_mu);
        g_eis_paused = 0;
        pthread_mutex_unlock(&g_state_mu);
        return DRACUA_EI_EVENT_DEVICE_RESUMED;
    }
    if (ev == DRACUA_EI_EVENT_DISCONNECT) {
        pthread_mutex_lock(&g_state_mu);
        DBusConnection *old_conn = g_portal_conn;
        int old_pw_fd = g_portal_pw_fd;
        g_portal_conn = NULL;
        g_portal_pw_fd = -1;
        g_portal_pw_node_id = 0u;
        g_eis_active = 0;
        g_eis_paused = 0;
        if (g_portal_lc.active_handle != 0u) {
            (void)dracua_linux_portal_lifecycle_close(&g_portal_lc, g_portal_lc.active_handle);
        } else {
            g_portal_lc.state.eis_connected = 0;
            g_portal_lc.state.remote_desktop_active = 0;
            g_portal_lc.state.portal_grant_state = DRACUA_LINUX_PORTAL_REQUIRED;
        }
        pthread_mutex_unlock(&g_state_mu);
        dracua_ei_live_close();
        if (old_pw_fd >= 0) close(old_pw_fd);
        dracua_dbus_release_conn(old_conn);
        if (g_pw.ei_close != NULL) {
            g_pw.ei_close();
        }
        return DRACUA_EI_EVENT_DISCONNECT;
    }
    return ev;
}

DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_portal_poll_human_events(uint64_t *out_count) {
    if (!g_pw.loaded_ei) {
        return DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE;
    }
    int32_t ev = dracua_portal_poll_eis_once();
    pthread_mutex_lock(&g_state_mu);
    int active = (g_eis_active != 0 || g_portal_lc.state.eis_connected != 0);
    uint64_t count = g_eis_human_events;
    pthread_mutex_unlock(&g_state_mu);
    if (ev == DRACUA_EI_EVENT_DISCONNECT || !active) {
        return DRACUA_LINUX_ERR_MONITOR_UNAVAILABLE;
    }
    *out_count = count;
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_portal_dispatch_eis(const dracua_linux_event_t *event,
                                                                 const uint8_t *text_utf8,
                                                                 size_t text_len) {
    if (!g_pw.loaded_ei) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }
    int32_t ev = dracua_portal_poll_eis_once();
    if (ev == DRACUA_EI_EVENT_DEVICE_PAUSED) {
        return DRACUA_LINUX_ERR_USER_INTERFERENCE;
    }
    if (ev == DRACUA_EI_EVENT_DISCONNECT) {
        return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
    }
    pthread_mutex_lock(&g_state_mu);
    int paused = g_eis_paused;
    int active = (g_eis_active != 0 || g_portal_lc.state.eis_connected != 0);
    pthread_mutex_unlock(&g_state_mu);
    if (paused) {
        return DRACUA_LINUX_ERR_USER_INTERFERENCE;
    }
    if (!active) {
        return DRACUA_LINUX_ERR_PORTAL_GRANT_REQUIRED;
    }
    if (g_pw.ei_send_event != NULL) {
        return g_pw.ei_send_event(event, text_utf8, text_len);
    }
    if (g_pw.loaded_ei_client) {
        return dracua_ei_live_send_event(event, text_utf8, text_len);
    }
    return DRACUA_LINUX_ERR_UNSUPPORTED;
}

#else
typedef int dracua_linux_portal_nonlinux_unused_t;
#endif /* __linux__ || DRACUA_LINUX_TEST_POSIX_MOCK */
