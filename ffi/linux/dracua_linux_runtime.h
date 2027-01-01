/*
 * Internal runtime declarations shared across Linux translation units
 * (dracua_linux_posix.c, dracua_linux_atspi.c, and dracua_linux_capture.c).
 *
 * Not part of the public C ABI and never included by dracua_linux_abi.h.
 * Under DRACUA_LINUX_TEST_POSIX_MOCK all files concatenate into one TU with
 * static linkage; on real Linux builds symbols use hidden visibility.
 */
#ifndef DRACUA_LINUX_RUNTIME_H
#define DRACUA_LINUX_RUNTIME_H

#include "dracua_linux_internal.h"

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef DRACUA_LINUX_TEST_POSIX_MOCK
#define DRACUA_LINUX_RUNTIME_INTERNAL static
#else
#define DRACUA_LINUX_RUNTIME_INTERNAL __attribute__((visibility("hidden")))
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
#define DRACUA_DBUS_MESSAGE_TYPE_METHOD_RETURN 2
#define DRACUA_DBUS_MESSAGE_TYPE_ERROR 3
#define DRACUA_DBUS_MESSAGE_TYPE_SIGNAL 4

#define DRACUA_DBUS_TYPE_BYTE ((int)'y')
#define DRACUA_DBUS_TYPE_BOOLEAN ((int)'b')
#define DRACUA_DBUS_TYPE_INT32 ((int)'i')
#define DRACUA_DBUS_TYPE_UINT32 ((int)'u')
#define DRACUA_DBUS_TYPE_INT64 ((int)'x')
#define DRACUA_DBUS_TYPE_UINT64 ((int)'t')
#define DRACUA_DBUS_TYPE_STRING ((int)'s')
#define DRACUA_DBUS_TYPE_OBJECT_PATH ((int)'o')
#define DRACUA_DBUS_TYPE_VARIANT ((int)'v')
#define DRACUA_DBUS_TYPE_ARRAY ((int)'a')
#define DRACUA_DBUS_TYPE_STRUCT ((int)'r')
#define DRACUA_DBUS_TYPE_DICT_ENTRY ((int)'e')
#define DRACUA_DBUS_TYPE_UNIX_FD ((int)'h')
#define DRACUA_DBUS_TYPE_INVALID 0

typedef struct X11Display X11Display;
typedef unsigned long X11Window;
typedef unsigned long X11Pixmap;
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

typedef struct X11GenericEventCookie {
    int type;
    unsigned long serial;
    int send_event;
    X11Display *display;
    int extension;
    int evtype;
    unsigned int cookie;
    void *data;
} X11GenericEventCookie;

typedef union X11Event {
    int type;
    X11GenericEventCookie xcookie;
    long pad[24];
} X11Event;

typedef struct X11IDeviceInfo {
    int deviceid;
    char *name;
    int use;
    int attachment;
    int enabled;
    int num_classes;
    void **classes;
} X11IDeviceInfo;

typedef struct X11IEventMask {
    int deviceid;
    int mask_len;
    unsigned char *mask;
} X11IEventMask;

typedef struct X11IValuatorState {
    int mask_len;
    unsigned char *mask;
    double *values;
} X11IValuatorState;

typedef struct X11IRawEvent {
    int type;
    unsigned long serial;
    int send_event;
    X11Display *display;
    int extension;
    int evtype;
    unsigned long time;
    int deviceid;
    int sourceid;
    int detail;
    int flags;
    X11IValuatorState valuators;
    double *raw_values;
} X11IRawEvent;

/* Matches struct _XImage from X11/Xlib.h on Linux LP64. Never dlsym("XDestroyImage"). */
typedef struct X11Image {
    int width, height;
    int xoffset;
    int format;
    char *data;
    int byte_order;
    int bitmap_unit;
    int bitmap_bit_order;
    int bitmap_pad;
    int depth;
    int bytes_per_line;
    int bits_per_pixel;
    unsigned long red_mask;
    unsigned long green_mask;
    unsigned long blue_mask;
    char *obdata;
    struct {
        struct X11Image *(*create_image)(X11Display *, void *, unsigned int, int, int, char *,
                                         unsigned int, unsigned int, int, int);
        int (*destroy_image)(struct X11Image *);
        unsigned long (*get_pixel)(struct X11Image *, int, int);
        int (*put_pixel)(struct X11Image *, int, int, unsigned long);
        struct X11Image *(*sub_image)(struct X11Image *, int, int, unsigned int, unsigned int);
        int (*add_pixel)(struct X11Image *, long);
    } f;
} X11Image;

/* Matches XShmSegmentInfo from X11/extensions/XShm.h on Linux LP64. */
typedef struct X11ShmSegmentInfo {
    unsigned long shmseg;
    int shmid;
    char *shmaddr;
    int readOnly;
} X11ShmSegmentInfo;

#define DRACUA_X11_ZPIXMAP 2
#define DRACUA_X11_ALL_PLANES (~0UL)
#define DRACUA_X11_COMPOSITE_REDIRECT_AUTOMATIC 0

/* ---------------------------------------------------------------- dlopen function tables */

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
    int (*message_get_type)(DBusMessage *);
    void (*message_unref)(DBusMessage *);
    int (*message_iter_init)(DBusMessage *, DBusMessageIter *);
    int (*message_iter_get_arg_type)(DBusMessageIter *);
    int (*message_iter_get_element_type)(DBusMessageIter *);
    void (*message_iter_get_basic)(DBusMessageIter *, void *);
    void (*message_iter_recurse)(DBusMessageIter *, DBusMessageIter *);
    int (*message_iter_next)(DBusMessageIter *);
    int (*message_iter_get_fixed_array)(DBusMessageIter *, void *, int *);
    void (*bus_add_match)(DBusConnection *, const char *, DBusError *);
    int (*connection_read_write)(DBusConnection *, int);
    DBusMessage *(*connection_pop_message)(DBusConnection *);
    int (*message_is_signal)(DBusMessage *, const char *, const char *);
    const char *(*message_get_path)(DBusMessage *);
    int (*message_iter_open_container)(DBusMessageIter *, int, const char *, DBusMessageIter *);
    int (*message_iter_close_container)(DBusMessageIter *, DBusMessageIter *);
    int (*message_iter_append_basic)(DBusMessageIter *, int, const void *);
    void (*message_iter_init_append)(DBusMessage *, DBusMessageIter *);
} dracua_dbus_api_t;

typedef struct dracua_x11_api {
    void *handle_x11;
    void *handle_xtst;
    void *handle_xi;
    void *handle_xrandr;
    void *handle_xext;
    void *handle_xcomp;
    int32_t loaded_x11;
    int32_t loaded_xtst;
    int32_t loaded_xi;
    int32_t loaded_xi_monitor;
    int32_t loaded_xrandr;
    int32_t loaded_xshm;
    int32_t loaded_xcomp;

    int (*init_threads)(void);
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
    int (*query_tree)(X11Display *, X11Window, X11Window *, X11Window *, X11Window **,
                      unsigned int *);
    int (*query_extension)(X11Display *, const char *, int *, int *, int *);
    int (*connection_number)(X11Display *);
    int (*pending)(X11Display *);
    int (*next_event)(X11Display *, X11Event *);
    int (*get_event_data)(X11Display *, X11GenericEventCookie *);
    void (*free_event_data)(X11Display *, X11GenericEventCookie *);
    int (*display_keycodes)(X11Display *, int *, int *);
    unsigned long *(*get_keyboard_mapping)(X11Display *, unsigned int, int, int *);
    X11Image *(*get_image)(X11Display *, unsigned long, int, int, unsigned int, unsigned int,
                           unsigned long, int);
    int (*free_pixmap)(X11Display *, X11Pixmap);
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
    X11IDeviceInfo *(*xi_query_device)(X11Display *, int, int *);
    void (*xi_free_device_info)(X11IDeviceInfo *);
    int (*xi_select_events)(X11Display *, X11Window, X11IEventMask *, int);

    X11RRMonitorInfo *(*xrr_get_monitors)(X11Display *, X11Window, int, int *);
    void (*xrr_free_monitors)(X11RRMonitorInfo *);

    int (*xshm_query_extension)(X11Display *);
    X11Image *(*xshm_create_image)(X11Display *, void *, unsigned int, int, char *,
                                   X11ShmSegmentInfo *, unsigned int, unsigned int);
    int (*xshm_attach)(X11Display *, X11ShmSegmentInfo *);
    int (*xshm_detach)(X11Display *, X11ShmSegmentInfo *);
    int (*xshm_get_image)(X11Display *, unsigned long, X11Image *, int, int, unsigned long);

    int (*xcomp_query_extension)(X11Display *, int *, int *);
    void (*xcomp_redirect_window)(X11Display *, X11Window, int);
    void (*xcomp_unredirect_window)(X11Display *, X11Window, int);
    X11Pixmap (*xcomp_name_window_pixmap)(X11Display *, X11Window);
} dracua_x11_api_t;

/* PipeWire MemFd frame descriptor used for DMA-BUF-free ScreenCast capture. */
#define DRACUA_PW_DATA_MEMFD 2u
#define DRACUA_PW_DATA_DMABUF 3u
#define DRACUA_PW_FMT_BGRX 1u
#define DRACUA_PW_FMT_RGBX 2u
#define DRACUA_PW_FMT_BGRA 3u
#define DRACUA_PW_FMT_RGBA 4u

typedef struct dracua_pw_frame_info {
    uint64_t window_id; /* Stream-bound window_id verified before capture */
    uint32_t data_type; /* DRACUA_PW_DATA_* */
    uint32_t pixel_fmt; /* DRACUA_PW_FMT_* */
    int fd;
    uint32_t offset;
    uint32_t stride;
    uint32_t width;
    uint32_t height;
    size_t map_size;
} dracua_pw_frame_info_t;

/* EIS event kinds matching upstream libei.h enum ei_event_type (zero libei header link). */
#define DRACUA_EI_EVENT_NONE 0
#define DRACUA_EI_EVENT_CONNECT 1
#define DRACUA_EI_EVENT_DISCONNECT 2
#define DRACUA_EI_EVENT_SEAT_ADDED 3
#define DRACUA_EI_EVENT_SEAT_REMOVED 4
#define DRACUA_EI_EVENT_DEVICE_ADDED 5
#define DRACUA_EI_EVENT_DEVICE_REMOVED 6
#define DRACUA_EI_EVENT_DEVICE_PAUSED 7
#define DRACUA_EI_EVENT_DEVICE_RESUMED 8

typedef struct dracua_pw_api {
    void *handle_pw;
    void *handle_ei;
    int32_t loaded_pw;
    int32_t loaded_ei;
    void (*pw_init)(int *, char ***);
    const char *(*pw_get_library_version)(void);
    /* Mock-only single-frame grab hook (production PipeWire MemFd capture is Not implemented and fails closed). */
    int32_t (*grab_memfd_frame)(uint64_t window_id, uint32_t timeout_ms,
                                dracua_pw_frame_info_t *out_frame);
    /* Mock-only seal query hook for non-Linux test hosts where Linux F_GET_SEALS is absent. */
    int (*get_memfd_seals)(int fd);
    /* Mock-only EIS hooks; production libei EIS input sending is Not implemented (dlopen checks library presence only and fails closed). */
    int32_t (*ei_attach_fd)(int fd);
    int32_t (*ei_poll_event)(void);
    int32_t (*ei_send_event)(const dracua_linux_event_t *event, const uint8_t *text_utf8,
                             size_t text_len);
    void (*ei_close)(void);
} dracua_pw_api_t;

typedef struct dracua_strbuf {
    char *data;
    size_t len;
    size_t cap;
    int oom;
} dracua_strbuf_t;

/* Shared runtime globals & helpers defined in dracua_linux_posix.c. */
#ifndef DRACUA_LINUX_TEST_POSIX_MOCK
extern pthread_mutex_t g_state_mu;
extern dracua_dbus_api_t g_dbus;
extern dracua_x11_api_t g_x11;
extern dracua_pw_api_t g_pw;
extern dracua_linux_portal_lifecycle_t g_portal_lc;
extern dracua_linux_id_table_t g_id_table;
extern _Thread_local volatile int32_t g_x11_last_error;

DRACUA_LINUX_RUNTIME_INTERNAL void dracua_ensure_runtime_init(void);
DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_detect_session_kind(void);
DRACUA_LINUX_RUNTIME_INTERNAL int64_t dracua_mono_ms(void);
DRACUA_LINUX_RUNTIME_INTERNAL int dracua_x11_nonfatal_error_handler(X11Display *dpy, void *ev);
DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_dbus_name_has_owner(DBusConnection *conn,
                                                                 const char *bus_name);
DRACUA_LINUX_RUNTIME_INTERNAL void dracua_sb_append_len(dracua_strbuf_t *sb, const char *s,
                                                        size_t n);
DRACUA_LINUX_RUNTIME_INTERNAL void dracua_sb_append(dracua_strbuf_t *sb, const char *s);
DRACUA_LINUX_RUNTIME_INTERNAL void dracua_sb_append_char(dracua_strbuf_t *sb, char c);
DRACUA_LINUX_RUNTIME_INTERNAL void dracua_sb_append_json_str(dracua_strbuf_t *sb, const char *s,
                                                             size_t n);
DRACUA_LINUX_RUNTIME_INTERNAL void dracua_sb_free(dracua_strbuf_t *sb);
DRACUA_LINUX_RUNTIME_INTERNAL void dracua_secure_zero(void *ptr, size_t len);
DRACUA_LINUX_RUNTIME_INTERNAL X11Display *dracua_x11_open_display(void);
DRACUA_LINUX_RUNTIME_INTERNAL int dracua_x11_window_info(uint64_t window_id, long *out_pid, int *ox,
                                                         int *oy, int *ow, int *oh,
                                                         int out_gtk_ext[4], int *out_has_gtk_ext,
                                                         char *title, size_t title_cap);
#endif

DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_atspi_list_wayland_windows_json(
    uint8_t *json_buf, size_t json_cap, uint64_t *bytes_written);
DRACUA_LINUX_RUNTIME_INTERNAL void dracua_atspi_reset_cache(void);
DRACUA_LINUX_RUNTIME_INTERNAL void dracua_portal_reset_state(void);
DRACUA_LINUX_RUNTIME_INTERNAL void dracua_portal_close_conn(void);
DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_portal_dispatch_eis(const dracua_linux_event_t *event,
                                                                 const uint8_t *text_utf8,
                                                                 size_t text_len);
DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_portal_poll_human_events(uint64_t *out_count);

#endif /* DRACUA_LINUX_RUNTIME_H */
