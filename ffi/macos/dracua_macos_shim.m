// dracua macOS shim. Every OS type stays inside this file; see dracua_macos_abi.h.
//
// This file uses no block literals and defines no classes. Clang gives both of them external
// symbols, and row G2 allows only dracua_macos_* names. Queues use the function-pointer
// ("_f") dispatch calls, and the two ScreenCaptureKit completion handlers use
// completion_block below.
#import "dracua_macos_abi.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <Security/Security.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <Vision/Vision.h>

#include <Block.h>
#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <os/lock.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xlocale.h>

#define AX_TIMEOUT_SECONDS 0.75f
#define TEXT_CAP_BYTES 512
#define MAX_DISPLAYS 64
#define SNAPSHOT_SLOTS 64 // losing a slot renews every id, so one must outlast any single step
#define HUMAN_SLOTS 16
#define KNOWN_ELEMENTS_LIMIT 20000
#define ELEMENT_ID_MASK ((1ull << 53) - 1) // every JSON reader keeps these numbers exactly
#define UNRESPONSIVE_LIMIT 3
#define WINDOW_DEADLINE_MS 2000 // for finding, moving, or raising one window
#define FRONT_POLL_US 5000      // between two looks at whether a window has come to the front
#define EVENT_PACE_US 5000      // 5 ms between successive live events (4-8 ms range)
#define DRAG_STEPS 8            // interpolated drag motion steps between mouse down and up
#define OWN_PRESS_WAIT_MS 500   // how late macOS may count a press that dracua sent
#define MANUAL_AX_PIDS_CAP 32   // cached PIDs that already received AXManualAccessibility
#define CAPTURE_FILTER_CACHE_CAP 16
#define CAPTURE_FILTER_TTL_MS 30000
#define OCR_DEFAULT_MAX_BOXES 200u
#define OCR_MAX_BOXES_CAP 2000u
#define OCR_MAX_JSON_BYTES 262144u

// ---------------------------------------------------------------- shared state

typedef void (*post_to_pid_fn)(pid_t, CGEventRef);
typedef void (*set_window_location_fn)(CGEventRef, CGPoint);
typedef CGPoint (*get_window_location_fn)(CGEventRef);
typedef AXError (*ax_get_window_fn)(AXUIElementRef, CGWindowID *);

static struct {
    post_to_pid_fn skylight_post;
    post_to_pid_fn public_post;
    set_window_location_fn set_window_location; // set only if the round trip below passed
    ax_get_window_fn ax_get_window;             // private _AXUIElementGetWindow if resolved
    CFStringRef ax_target_option;               // macOS 27.3 and later
    CFStringRef ax_target_all_apps;             // macOS 27.3 and later
    dispatch_queue_t ax_queue;
    dispatch_queue_t capture_queue;
    dispatch_queue_t deadline_queue;
    int32_t manual_ax_pids[MANUAL_AX_PIDS_CAP]; // guarded by ax_queue
    size_t manual_ax_next;                      // guarded by ax_queue
} g_shim;

static CFStringRef string_symbol(const char *name) {
    CFStringRef *symbol = (CFStringRef *)dlsym(RTLD_DEFAULT, name);
    return symbol ? *symbol : NULL;
}

// The window-location calls are exported but have no public header. Prove the signatures on
// an event that is never posted before trusting them with a real one.
static set_window_location_fn probe_window_location(void) {
    set_window_location_fn set = (set_window_location_fn)dlsym(RTLD_DEFAULT, "CGEventSetWindowLocation");
    get_window_location_fn get = (get_window_location_fn)dlsym(RTLD_DEFAULT, "CGEventGetWindowLocation");
    if (!set || !get) return NULL;
    CGPoint global = CGPointMake(300, 200), local = CGPointMake(12.5, 34.25);
    CGEventRef event = CGEventCreateMouseEvent(NULL, kCGEventLeftMouseDown, global, kCGMouseButtonLeft);
    if (!event) return NULL;
    set(event, local);
    bool ok = CGPointEqualToPoint(get(event), local) && CGPointEqualToPoint(CGEventGetLocation(event), global);
    CFRelease(event);
    return ok ? set : NULL;
}

static void shim_init_once(void *unused) {
    (void)unused;
    void *skylight = dlopen("/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight", RTLD_LAZY | RTLD_LOCAL);
    if (skylight) g_shim.skylight_post = (post_to_pid_fn)dlsym(skylight, "SLEventPostToPid");
    g_shim.public_post = (post_to_pid_fn)dlsym(RTLD_DEFAULT, "CGEventPostToPid");
    g_shim.set_window_location = probe_window_location();
    g_shim.ax_get_window = (ax_get_window_fn)dlsym(RTLD_DEFAULT, "_AXUIElementGetWindow");
    g_shim.ax_target_option = string_symbol("kAXTrustedCheckOptionTargetBundleIdentifier");
    g_shim.ax_target_all_apps = string_symbol("kAXTrustedCheckTargetAllApplications");
    g_shim.ax_queue = dispatch_queue_create("com.dracua.macos.accessibility", DISPATCH_QUEUE_SERIAL);
    g_shim.capture_queue = dispatch_queue_create("com.dracua.macos.capture", DISPATCH_QUEUE_SERIAL);
    g_shim.deadline_queue = dispatch_queue_create("com.dracua.macos.deadline", DISPATCH_QUEUE_SERIAL);
}

static void shim_init(void) {
    static dispatch_once_t once;
    dispatch_once_f(&once, NULL, shim_init_once);
}

static uint64_t now_ms(void) { return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000000u; }

static bool process_exists(int32_t pid) { return pid > 0 && (kill(pid, 0) == 0 || errno != ESRCH); }

static NSString *text_from(const uint8_t *bytes, size_t len) {
    if (len == 0) return @"";
    return bytes ? [[NSString alloc] initWithBytes:bytes length:len encoding:NSUTF8StringEncoding] : nil;
}

static uint32_t clamp_u32(uint64_t n) { return n > UINT32_MAX ? UINT32_MAX : (uint32_t)n; }

static int32_t copy_out(NSData *data, uint8_t *buf, size_t cap) {
    if (data.length > cap) return DRACUA_MACOS_ERR_BUFFER_TOO_SMALL;
    if (data.length > 0) memcpy(buf, data.bytes, data.length);
    return DRACUA_MACOS_OK;
}

// ---------------------------------------------------------------- JSON

static void put(NSMutableData *out, const char *text) { [out appendBytes:text length:strlen(text)]; }

// Writes a JSON string of at most `cap` UTF-8 bytes before escaping, cut between characters.
// Unpaired surrogates become U+FFFD. Returns true if the text was cut.
static bool put_string(NSMutableData *out, NSString *text, size_t cap) {
    NSUInteger length = text.length;
    size_t used = 0;
    bool cut = false;
    put(out, "\"");
    for (NSUInteger i = 0; i < length; i++) {
        uint32_t c = [text characterAtIndex:i];
        if (c >= 0xD800 && c <= 0xDFFF) {
            uint32_t low = (c < 0xDC00 && i + 1 < length) ? [text characterAtIndex:i + 1] : 0;
            if (low >= 0xDC00 && low <= 0xDFFF) {
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                i++;
            } else {
                c = 0xFFFD;
            }
        }
        size_t size = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if (used + size > cap) {
            cut = true;
            break;
        }
        used += size;
        if (c == '"' || c == '\\') {
            char escaped[2] = {'\\', (char)c};
            [out appendBytes:escaped length:2];
        } else if (c < 0x20 || c == 0x7F) {
            char escaped[8];
            snprintf(escaped, sizeof escaped, "\\u%04x", c);
            put(out, escaped);
        } else {
            uint8_t utf8[4];
            if (size == 1) {
                utf8[0] = (uint8_t)c;
            } else {
                static const uint8_t lead[5] = {0, 0, 0xC0, 0xE0, 0xF0};
                for (size_t k = size - 1; k > 0; k--, c >>= 6) utf8[k] = (uint8_t)(0x80 | (c & 0x3F));
                utf8[0] = (uint8_t)(lead[size] | c);
            }
            [out appendBytes:utf8 length:size];
        }
    }
    put(out, "\"");
    return cut;
}

static void put_int(NSMutableData *out, const char *key, int64_t n) {
    char text[96];
    snprintf(text, sizeof text, "\"%s\":%lld", key, (long long)n);
    put(out, text);
}

static void put_bool(NSMutableData *out, const char *key, bool b) {
    char text[96];
    snprintf(text, sizeof text, "\"%s\":%s", key, b ? "true" : "false");
    put(out, text);
}

// JSON has no NaN or infinity, and a process locale could change the decimal point.
static void put_double(NSMutableData *out, const char *key, double n) {
    char text[96];
    snprintf_l(text, sizeof text, NULL, "\"%s\":%.10g", key, isfinite(n) ? n : 0.0);
    put(out, text);
}

static void put_rect(NSMutableData *out, CGRect r) {
    put_double(out, "x", r.origin.x);
    put(out, ",");
    put_double(out, "y", r.origin.y);
    put(out, ",");
    put_double(out, "width", r.size.width);
    put(out, ",");
    put_double(out, "height", r.size.height);
}

static bool put_text(NSMutableData *out, const char *key, NSString *text) {
    put(out, ",\"");
    put(out, key);
    put(out, "\":");
    return put_string(out, text, TEXT_CAP_BYTES);
}

// ---------------------------------------------------------------- version and doctor

int32_t dracua_macos_abi_version(void) { return DRACUA_MACOS_ABI_VERSION; }

static bool trusted_for(CFStringRef target) {
    NSDictionary *options = @{
        (__bridge NSString *)kAXTrustedCheckOptionPrompt : @NO,
        (__bridge NSString *)g_shim.ax_target_option : (__bridge NSString *)target,
    };
    return AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)options);
}

// From macOS 27.3, AXIsProcessTrusted is true when even one app is allowed. Older releases
// grant every app at once, and the scoped names do not exist there.
static int32_t accessibility_scope(void) {
    if (g_shim.ax_target_option && g_shim.ax_target_all_apps && trusted_for(g_shim.ax_target_all_apps)) return 2;
    if (!AXIsProcessTrusted()) return 0;
    return g_shim.ax_target_option || g_shim.ax_target_all_apps ? 1 : 2;
}

static int32_t codesign_kind(NSString **identifier) {
    int32_t kind = 0;
    SecCodeRef code = NULL;
    SecStaticCodeRef file = NULL;
    SecRequirementRef requirement = NULL;
    CFDictionaryRef info = NULL;
    CFStringRef text = NULL;
    if (SecCodeCopySelf(kSecCSDefaultFlags, &code) != errSecSuccess) return 0;
    if (SecCodeCopyStaticCode(code, kSecCSDefaultFlags, &file) == errSecSuccess) {
        if (SecCodeCopySigningInformation(file, kSecCSSigningInformation, &info) == errSecSuccess) {
            NSString *name = ((__bridge NSDictionary *)info)[(__bridge NSString *)kSecCodeInfoIdentifier];
            if (name) *identifier = name;
        }
        OSStatus status = SecCodeCopyDesignatedRequirement(file, kSecCSDefaultFlags, &requirement);
        if (status == errSecCSUnsigned) {
            kind = 1;
        } else if (status == errSecSuccess &&
                   SecRequirementCopyString(requirement, kSecCSDefaultFlags, &text) == errSecSuccess) {
            NSString *rule = (__bridge NSString *)text;
            // This certificate field marks a Developer ID Application certificate.
            if ([rule containsString:@"1.2.840.113635.100.6.1.13"]) kind = 4;
            else if ([rule containsString:@"cdhash"]) kind = 2;
            else if ([rule containsString:@"certificate leaf"]) kind = 3;
        }
    }
    if (text) CFRelease(text);
    if (info) CFRelease(info);
    if (requirement) CFRelease(requirement);
    if (file) CFRelease(file);
    CFRelease(code);
    return kind;
}

int32_t dracua_macos_doctor_probe(dracua_macos_doctor_t *out, uint8_t *bundle_buf, size_t bundle_cap,
                                  uint64_t *bundle_len) {
    if (!out || !bundle_len || (!bundle_buf && bundle_cap > 0)) return DRACUA_MACOS_ERR_INVALID_ARG;
    @autoreleasepool {
        shim_init();
        memset(out, 0, sizeof *out);
        NSString *signing_identifier = nil;
        out->accessibility_scope = accessibility_scope();
        out->screen_recording = CGPreflightScreenCaptureAccess() ? 1 : 0;
        out->codesign_kind = codesign_kind(&signing_identifier);
        out->skylight_event_post = g_shim.skylight_post != NULL;
        out->cg_event_post_fallback = g_shim.public_post != NULL;
        out->virtual_display_avail = NSClassFromString(@"CGVirtualDisplay") != nil;
        out->post_event_access = CGPreflightPostEventAccess() ? 1 : 0;

        NSString *name = NSBundle.mainBundle.bundleIdentifier ?: signing_identifier ?: @"";
        NSData *utf8 = [name dataUsingEncoding:NSUTF8StringEncoding] ?: [NSData data];
        *bundle_len = utf8.length;
        return copy_out(utf8, bundle_buf, bundle_cap);
    }
}

// ---------------------------------------------------------------- displays and windows

static double display_scale(CGDirectDisplayID display, uint32_t *pixel_width, uint32_t *pixel_height) {
    // CGDisplayPixelsWide reports logical points in a HiDPI mode, so the mode comes first.
    *pixel_width = (uint32_t)CGDisplayPixelsWide(display);
    *pixel_height = (uint32_t)CGDisplayPixelsHigh(display);
    double scale = 1.0;
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(display);
    if (!mode) return scale;
    size_t logical = CGDisplayModeGetWidth(mode), wide = CGDisplayModeGetPixelWidth(mode);
    size_t high = CGDisplayModeGetPixelHeight(mode);
    if (logical > 0 && wide > 0 && high > 0) {
        scale = (double)wide / (double)logical;
        // Bounds are rotated with the display, but the mode is not.
        CGRect bounds = CGDisplayBounds(display);
        bool turned = (bounds.size.width > bounds.size.height) != (wide > high) && wide != high;
        *pixel_width = (uint32_t)(turned ? high : wide);
        *pixel_height = (uint32_t)(turned ? wide : high);
    }
    CGDisplayModeRelease(mode);
    return scale;
}

int32_t dracua_macos_list_displays(dracua_macos_display_t *out, size_t cap, uint64_t *out_count) {
    if (!out_count || (!out && cap > 0)) return DRACUA_MACOS_ERR_INVALID_ARG;
    *out_count = 0;
    CGDirectDisplayID ids[MAX_DISPLAYS];
    uint32_t count = 0;
    if (CGGetOnlineDisplayList(MAX_DISPLAYS, ids, &count) != kCGErrorSuccess) return DRACUA_MACOS_ERR_INTERNAL;
    *out_count = count;
    for (uint32_t i = 0; i < count && i < cap; i++) {
        CGRect bounds = CGDisplayBounds(ids[i]);
        dracua_macos_display_t display = {
            .display_id = ids[i],
            .is_main = CGDisplayIsMain(ids[i]) ? 1 : 0,
            .x = bounds.origin.x,
            .y = bounds.origin.y,
            .width = bounds.size.width,
            .height = bounds.size.height,
        };
        display.scale_factor = display_scale(ids[i], &display.pixel_width, &display.pixel_height);
        out[i] = display;
    }
    return count > cap ? DRACUA_MACOS_ERR_BUFFER_TOO_SMALL : DRACUA_MACOS_OK;
}

static CGRect window_bounds(NSDictionary *window) {
    CGRect bounds = CGRectZero;
    NSDictionary *raw = window[(__bridge NSString *)kCGWindowBounds];
    if (raw) CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)raw, &bounds);
    return bounds;
}

static uint32_t display_for(CGRect window, const CGDirectDisplayID *ids, uint32_t count) {
    uint32_t best = 0;
    double best_area = 0;
    for (uint32_t i = 0; i < count; i++) {
        CGRect shared = CGRectIntersection(window, CGDisplayBounds(ids[i]));
        double area = CGRectIsNull(shared) ? 0 : shared.size.width * shared.size.height;
        if (area > best_area) {
            best_area = area;
            best = ids[i];
        }
    }
    return best;
}

static void append_window_json(NSMutableData *out, NSDictionary *window, const CGDirectDisplayID *ids,
                               uint32_t display_count, NSMutableDictionary<NSNumber *, NSString *> *bundles) {
    int layer = [window[(__bridge NSString *)kCGWindowLayer] intValue];
    NSNumber *pid = window[(__bridge NSString *)kCGWindowOwnerPID] ?: @0;
    NSString *bundle = bundles ? bundles[pid] : nil;
    if (!bundle) {
        bundle = [NSRunningApplication runningApplicationWithProcessIdentifier:pid.intValue].bundleIdentifier ?: @"";
        if (bundles) bundles[pid] = bundle;
    }
    CGRect bounds = window_bounds(window);
    put(out, out.length > 1 ? ",{" : "{");
    put_int(out, "window_id", [window[(__bridge NSString *)kCGWindowNumber] unsignedIntValue]);
    put(out, ",");
    put_int(out, "pid", pid.intValue);
    put(out, ",");
    put_int(out, "layer", layer);
    put(out, ",");
    put_int(out, "display_id", display_for(bounds, ids, display_count));
    put(out, ",");
    put_bool(out, "is_on_screen", [window[(__bridge NSString *)kCGWindowIsOnscreen] boolValue]);
    put(out, ",");
    put_rect(out, bounds);
    put_text(out, "bundle_id", bundle);
    put_text(out, "title", window[(__bridge NSString *)kCGWindowName] ?: @"");
    put(out, "}");
}

// The live description of one window by CGWindowID in O(1), or nil if absent.
static NSDictionary *window_by_id(uint64_t window_id) {
    if (window_id == 0 || window_id > UINT32_MAX) return nil;
    NSArray<NSDictionary *> *found = CFBridgingRelease(
        CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, (CGWindowID)window_id));
    for (NSDictionary *window in found) {
        if ([window[(__bridge NSString *)kCGWindowNumber] unsignedIntValue] == window_id) {
            return window;
        }
    }
    return nil;
}

int32_t dracua_macos_list_windows_json(uint32_t include_offscreen, uint8_t *json_buf, size_t json_cap,
                                       uint64_t *bytes_written) {
    const uint32_t known = DRACUA_MACOS_WINDOWS_OFFSCREEN | DRACUA_MACOS_WINDOWS_ALL_LAYERS;
    if (!bytes_written || (!json_buf && json_cap > 0) || (include_offscreen & ~known)) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    *bytes_written = 0;
    @autoreleasepool {
        CGWindowListOption option = include_offscreen & DRACUA_MACOS_WINDOWS_OFFSCREEN
                                        ? kCGWindowListOptionAll
                                        : kCGWindowListOptionOnScreenOnly;
        NSArray<NSDictionary *> *windows = CFBridgingRelease(
            CGWindowListCopyWindowInfo(option | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
        if (!windows) return DRACUA_MACOS_ERR_INTERNAL;
        CGDirectDisplayID ids[MAX_DISPLAYS];
        uint32_t display_count = 0;
        if (CGGetOnlineDisplayList(MAX_DISPLAYS, ids, &display_count) != kCGErrorSuccess) display_count = 0;

        NSMutableDictionary<NSNumber *, NSString *> *bundles = [NSMutableDictionary dictionary];
        NSMutableData *out = [NSMutableData data];
        put(out, "[");
        for (NSDictionary *window in windows) {
            int layer = [window[(__bridge NSString *)kCGWindowLayer] intValue];
            if (layer != 0 && !(include_offscreen & DRACUA_MACOS_WINDOWS_ALL_LAYERS)) continue;
            append_window_json(out, window, ids, display_count, bundles);
        }
        put(out, "]");
        *bytes_written = out.length;
        return copy_out(out, json_buf, json_cap);
    }
}

int32_t dracua_macos_find_window_json(uint64_t window_id, uint8_t *json_buf, size_t json_cap,
                                      uint64_t *bytes_written) {
    if (!bytes_written || (!json_buf && json_cap > 0)) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    *bytes_written = 0;
    if (window_id == 0 || window_id > UINT32_MAX) {
        return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    }
    @autoreleasepool {
        NSDictionary *window = window_by_id(window_id);
        if (!window) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
        int layer = [window[(__bridge NSString *)kCGWindowLayer] intValue];
        bool on_screen = [window[(__bridge NSString *)kCGWindowIsOnscreen] boolValue];
        if (layer != 0 || !on_screen) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;

        CGDirectDisplayID ids[MAX_DISPLAYS];
        uint32_t display_count = 0;
        if (CGGetOnlineDisplayList(MAX_DISPLAYS, ids, &display_count) != kCGErrorSuccess) display_count = 0;

        NSMutableData *out = [NSMutableData data];
        put(out, "[");
        append_window_json(out, window, ids, display_count, nil);
        put(out, "]");
        *bytes_written = out.length;
        return copy_out(out, json_buf, json_cap);
    }
}

// The process ID of the app in front, or 0.
static int32_t front_pid(void) {
    if (NSThread.isMainThread) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);
    NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
    return front && front.processIdentifier > 0 ? front.processIdentifier : 0;
}

int32_t dracua_macos_frontmost_pid(int32_t *out_pid) {
    if (!out_pid) return DRACUA_MACOS_ERR_INVALID_ARG;
    @autoreleasepool {
        *out_pid = front_pid();
        return *out_pid ? DRACUA_MACOS_OK : DRACUA_MACOS_ERR_INTERNAL;
    }
}

// The live description of one window, or nil if it is gone or belongs to another process.
static NSDictionary *window_of(int32_t pid, uint64_t window_id) {
    NSDictionary *window = window_by_id(window_id);
    if (!window) return nil;
    return [window[(__bridge NSString *)kCGWindowOwnerPID] intValue] == pid ? window : nil;
}

// ---------------------------------------------------------------- accessibility

// What an element_id stands for. `key` covers everything but the number that tells twins apart.
typedef struct {
    uint64_t id;
    uint64_t key;
    uint64_t parent_id; // 0 for the root
} element_mark;

// One element of a walk that has no id yet.
typedef struct {
    uint64_t label;  // from element_label
    int64_t parent;  // index in the walk, or -1 for the root
    uint64_t offset; // where its id belongs in the JSON
} element_row;

// Used only on ax_queue. Each slot keeps the newest snapshot of one target, and which real
// element was given which id in any snapshot so far.
static struct snapshot_slot {
    int32_t pid;
    uint64_t window_id;
    uint64_t used;                // 0 for an empty slot
    uint64_t epoch;               // mixed into every id
    uint64_t floor;               // the first number for a key that is not in `next`
    uint64_t peak;                // no number this high was given out yet
    bool ready;                   // false once a newer read has started, until it succeeds
    CFArrayRef elements;
    CFDataRef marks;              // one element_mark for each of `elements`
    CFDataRef content;            // the snapshot's JSON without its ids
    CFMutableDictionaryRef known; // element -> CFData holding its element_mark
    CFMutableDictionaryRef next;  // key -> the next number for a twin; both are plain integers
} g_slots[SNAPSHOT_SLOTS];
static uint64_t g_slot_clock;
static uint64_t g_epoch; // rises when a history is forgotten, so ids from before it cannot come back

static struct snapshot_slot *find_slot(int32_t pid, uint64_t window_id) {
    for (int i = 0; i < SNAPSHOT_SLOTS; i++) {
        if (g_slots[i].used && g_slots[i].pid == pid && g_slots[i].window_id == window_id) return &g_slots[i];
    }
    return NULL;
}

static void drop_slot(struct snapshot_slot *slot) {
    if (slot->used) g_epoch++;
    if (slot->elements) CFRelease(slot->elements);
    if (slot->marks) CFRelease(slot->marks);
    if (slot->content) CFRelease(slot->content);
    if (slot->known) CFRelease(slot->known);
    if (slot->next) CFRelease(slot->next);
    memset(slot, 0, sizeof *slot);
}

// The slot for a target, with its history. A new target takes the slot that was idle longest.
static struct snapshot_slot *open_slot(int32_t pid, uint64_t window_id) {
    struct snapshot_slot *slot = find_slot(pid, window_id);
    if (!slot) {
        slot = &g_slots[0];
        for (int i = 1; i < SNAPSHOT_SLOTS; i++) {
            if (g_slots[i].used < slot->used) slot = &g_slots[i];
        }
        drop_slot(slot);
        slot->pid = pid;
        slot->window_id = window_id;
        slot->epoch = g_epoch;
        slot->known = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        slot->next = CFDictionaryCreateMutable(NULL, 0, NULL, NULL);
    }
    slot->used = ++g_slot_clock;
    return slot;
}

static uint64_t mix(uint64_t hash, uint64_t n) {
    hash = (hash ^ n) * 0x9E3779B97F4A7C15ull;
    hash = (hash ^ (hash >> 30)) * 0xBF58476D1CE4E5B9ull;
    return hash ^ (hash >> 31);
}

static uint64_t mix_text(uint64_t hash, NSString *text) {
    NSUInteger length = text.length;
    hash = mix(hash, length);
    for (NSUInteger i = 0; i < length; i++) hash = mix(hash, [text characterAtIndex:i]);
    return hash;
}

// What an element is called, apart from its parent. The root is known by its window. Its title
// is left out, because typing can change it.
static uint64_t element_label(bool root, NSString *role, NSString *subrole, NSString *identifier, NSString *title) {
    uint64_t hash = mix_text(mix_text(0, role), subrole);
    if (root) return hash;
    return identifier.length ? mix_text(mix(hash, 1), identifier) : mix_text(mix(hash, 2), title);
}

static uint64_t element_key(uint64_t parent_id, uint64_t label) { return mix(mix(0, parent_id), label); }

static bool recall(const struct snapshot_slot *slot, id element, element_mark *mark) {
    CFDataRef data = CFDictionaryGetValue(slot->known, (__bridge CFTypeRef)element);
    if (data) memcpy(mark, CFDataGetBytePtr(data), sizeof *mark);
    return data != NULL;
}

static void remember(struct snapshot_slot *slot, id element, const element_mark *mark) {
    CFDataRef data = CFDataCreate(NULL, (const UInt8 *)mark, sizeof *mark);
    CFDictionarySetValue(slot->known, (__bridge CFTypeRef)element, data);
    CFRelease(data);
}

// Gives an element its id. One that was seen before with the same key keeps its id. Any other
// takes a number that no twin has had yet, so it can never take over an id. On a first read
// that number is the element's place among its twins.
static element_mark mark_element(struct snapshot_slot *slot, id element, uint64_t parent_id, uint64_t label) {
    uint64_t key = element_key(parent_id, label);
    element_mark mark;
    if (recall(slot, element, &mark) && mark.key == key) return mark;
    mark = (element_mark){0, key, parent_id};
    uint64_t number = (uintptr_t)CFDictionaryGetValue(slot->next, (const void *)(uintptr_t)key) ?: slot->floor;
    while (mark.id == 0) mark.id = mix(mix(mix(0, key), slot->epoch), number++) & ELEMENT_ID_MASK;
    CFDictionarySetValue(slot->next, (const void *)(uintptr_t)key, (const void *)(uintptr_t)number);
    if (number > slot->peak) slot->peak = number;
    remember(slot, element, &mark);
    return mark;
}

// Whether a read differs from the last one in nothing it reports, and no element that is
// already known has moved to another place in it.
static bool same_tree(const struct snapshot_slot *slot, NSArray *elements, const element_row *rows, NSData *content) {
    if (!slot->content || ![(__bridge NSData *)slot->content isEqualToData:content]) return false;
    if ((NSUInteger)CFArrayGetCount(slot->elements) != elements.count) return false;
    const element_mark *marks = (const element_mark *)(const void *)CFDataGetBytePtr(slot->marks);
    for (NSUInteger i = 0; i < elements.count; i++) {
        element_mark was;
        if (recall(slot, elements[i], &was) && was.id != marks[i].id) return false;
        if (element_key(marks[i].parent_id, rows[i].label) != marks[i].key) return false; // long titles are cut in JSON
    }
    return true;
}

// Forgets elements that are not in the newest snapshot. Their numbers stay used, so their ids
// cannot come back, and every element that is still there keeps its id.
static void compact(struct snapshot_slot *slot) {
    const element_mark *marks = (const element_mark *)(const void *)CFDataGetBytePtr(slot->marks);
    NSArray *elements = (__bridge NSArray *)slot->elements;
    CFDictionaryRemoveAllValues(slot->known);
    CFDictionaryRemoveAllValues(slot->next);
    slot->floor = slot->peak;
    for (NSUInteger i = 0; i < elements.count; i++) remember(slot, elements[i], &marks[i]);
}

// Gives every element of a finished walk its id, writes the ids into the JSON, and makes this
// the slot's newest snapshot.
//
// Some apps build new elements for every read. New ids would then look like a change, and a
// change is what proves that an action worked. So when a read is the same as the last one in
// everything it reports, each new element takes over the id at its place.
static void name_elements(struct snapshot_slot *slot, NSArray *elements, NSData *row_data, NSMutableData *json) {
    const element_row *rows = row_data.bytes;
    NSData *content = [json copy];
    NSMutableData *marks = [NSMutableData dataWithLength:elements.count * sizeof(element_mark)];
    element_mark *mark = marks.mutableBytes;
    if (same_tree(slot, elements, rows, content)) {
        memcpy(mark, CFDataGetBytePtr(slot->marks), marks.length);
        for (NSUInteger i = 0; i < elements.count; i++) {
            CFDictionaryRemoveValue(slot->known, CFArrayGetValueAtIndex(slot->elements, (CFIndex)i));
        }
        for (NSUInteger i = 0; i < elements.count; i++) remember(slot, elements[i], &mark[i]);
    } else {
        for (NSUInteger i = 0; i < elements.count; i++) {
            mark[i] = mark_element(slot, elements[i], rows[i].parent < 0 ? 0 : mark[rows[i].parent].id, rows[i].label);
        }
    }

    json.length = 0;
    uint64_t from = 0;
    for (NSUInteger i = 0; i < elements.count; i++) {
        [json appendBytes:(const uint8_t *)content.bytes + from length:rows[i].offset - from];
        put_int(json, "element_id", (int64_t)mark[i].id);
        put(json, ",");
        from = rows[i].offset;
    }
    [json appendBytes:(const uint8_t *)content.bytes + from length:content.length - from];

    if (slot->elements) CFRelease(slot->elements);
    if (slot->marks) CFRelease(slot->marks);
    if (slot->content) CFRelease(slot->content);
    slot->elements = CFBridgingRetain(elements);
    slot->marks = CFBridgingRetain(marks);
    slot->content = CFBridgingRetain(content);
    slot->ready = true;
    if (CFDictionaryGetCount(slot->known) > KNOWN_ELEMENTS_LIMIT) compact(slot);
}

// The element with this id in the newest snapshot, or NULL if there is none or more than one.
static AXUIElementRef find_element(const struct snapshot_slot *slot, uint64_t element_id, element_mark *found) {
    if (!slot || !slot->ready || element_id == 0) return NULL;
    const element_mark *marks = (const element_mark *)(const void *)CFDataGetBytePtr(slot->marks);
    CFTypeRef element = NULL;
    for (CFIndex i = 0; i < CFArrayGetCount(slot->elements); i++) {
        if (marks[i].id != element_id) continue;
        if (element) return NULL;
        element = CFArrayGetValueAtIndex(slot->elements, i);
        *found = marks[i];
    }
    return (AXUIElementRef)element;
}

static int32_t ax_status(AXError error) {
    switch (error) {
        case kAXErrorSuccess: return DRACUA_MACOS_OK;
        case kAXErrorAPIDisabled:
            return AXIsProcessTrusted() ? DRACUA_MACOS_ERR_AX_NOT_AUTHORIZED_TARGET
                                        : DRACUA_MACOS_ERR_PERMISSION_MISSING;
        case kAXErrorCannotComplete: return DRACUA_MACOS_ERR_AX_UNRESPONSIVE;
        default: return DRACUA_MACOS_ERR_ACTION_FAILED;
    }
}

// Checks permission without touching the target, so a missing one cannot raise a prompt.
static int32_t ax_preflight(int32_t pid) {
    if (!process_exists(pid)) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    int32_t scope = accessibility_scope();
    if (scope == 0) return DRACUA_MACOS_ERR_PERMISSION_MISSING;
    if (scope == 1 && g_shim.ax_target_option) {
        NSString *bundle = [NSRunningApplication runningApplicationWithProcessIdentifier:pid].bundleIdentifier;
        if (!bundle || !trusted_for((__bridge CFStringRef)bundle)) return DRACUA_MACOS_ERR_AX_NOT_AUTHORIZED_TARGET;
    }
    return DRACUA_MACOS_OK;
}

// A timeout covers one element reference only, never its children, so every element gets one.
static void set_timeout(AXUIElementRef element, uint64_t deadline) {
    uint64_t now = now_ms();
    float left = deadline > now ? (float)(deadline - now) / 1000.0f : 0.0f;
    AXUIElementSetMessagingTimeout(element, fmaxf(0.01f, fminf(AX_TIMEOUT_SECONDS, left)));
}

static AXError read_attributes(AXUIElementRef element, NSArray *names, NSArray **values) {
    CFArrayRef raw = NULL;
    AXError error = AXUIElementCopyMultipleAttributeValues(element, (__bridge CFArrayRef)names, 0, &raw);
    *values = raw ? CFBridgingRelease(raw) : nil;
    if (error == kAXErrorSuccess && (*values).count != names.count) return kAXErrorFailure;
    return error;
}

static bool is_type(id value, CFTypeID type) { return value && CFGetTypeID((__bridge CFTypeRef)value) == type; }

static NSString *as_text(id value) { return is_type(value, CFStringGetTypeID()) ? value : nil; }

static bool as_bool(id value, bool *out) {
    if (!is_type(value, CFBooleanGetTypeID()) && !is_type(value, CFNumberGetTypeID())) return false;
    *out = [value boolValue];
    return true;
}

static bool as_rect(id position, id size, CGRect *out) {
    if (!is_type(position, AXValueGetTypeID()) || !is_type(size, AXValueGetTypeID())) return false;
    return AXValueGetValue((__bridge AXValueRef)position, kAXValueTypeCGPoint, &out->origin) &&
           AXValueGetValue((__bridge AXValueRef)size, kAXValueTypeCGSize, &out->size);
}

// Matches an accessibility window by exact CGWindowID using `_AXUIElementGetWindow` when available.
// Returns 1 on exact match (*found set), -1 if every candidate resolved cleanly to a different ID,
// or 0 when `get_window` is unavailable or failed on at least one candidate (caller falls back to
// frame matching while skipping any candidate recorded in `mismatched`).
static int match_ax_window_id(NSArray *windows, uint64_t window_id, uint64_t deadline, ax_get_window_fn get_window,
                              bool set_ax_timeout, id *found, NSMutableSet *mismatched) {
    if (!get_window || window_id == 0 || window_id > UINT32_MAX) return 0;
    bool any_failed = false;
    for (id window in windows) {
        if (set_ax_timeout && !is_type(window, AXUIElementGetTypeID())) continue;
        if (deadline != 0 && now_ms() >= deadline) {
            any_failed = true;
            break;
        }
        AXUIElementRef element = (__bridge AXUIElementRef)window;
        if (set_ax_timeout) set_timeout(element, deadline);
        CGWindowID wid = 0;
        AXError err = get_window(element, &wid);
        if (err == kAXErrorSuccess && wid != 0) {
            if (wid == (CGWindowID)window_id) {
                *found = window;
                return 1;
            }
            if (mismatched) [mismatched addObject:window];
        } else {
            any_failed = true;
        }
    }
    return any_failed ? 0 : -1;
}

// Match an accessibility window by exact CGWindowID via `_AXUIElementGetWindow` first, falling
// back to 1 pt frame tolerance plus title tie-breaker only when unavailable or failing.
static int32_t find_ax_window(AXUIElementRef app, int32_t pid, uint64_t window_id, uint64_t deadline, id *found) {
    NSDictionary *target = window_of(pid, window_id);
    if (!target) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    CGRect want = window_bounds(target);
    NSString *want_title = target[(__bridge NSString *)kCGWindowName];

    CFTypeRef raw = NULL;
    set_timeout(app, deadline);
    AXError error = AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &raw);
    id windows = raw ? CFBridgingRelease(raw) : nil;
    if (error == kAXErrorNoValue || error == kAXErrorAttributeUnsupported) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    if (error != kAXErrorSuccess) return ax_status(error);
    if (!is_type(windows, CFArrayGetTypeID())) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;

    NSMutableSet *mismatched = [NSMutableSet set];
    int id_match = match_ax_window_id((NSArray *)windows, window_id, deadline, g_shim.ax_get_window, true, found,
                                      mismatched);
    if (id_match == 1) return DRACUA_MACOS_OK;
    if (id_match == -1) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;

    NSArray *names = @[
        (__bridge NSString *)kAXPositionAttribute, (__bridge NSString *)kAXSizeAttribute,
        (__bridge NSString *)kAXTitleAttribute
    ];
    NSMutableArray *same_frame = [NSMutableArray array], *same_title = [NSMutableArray array];
    for (id window in (NSArray *)windows) {
        if (!is_type(window, AXUIElementGetTypeID())) continue;
        if ([mismatched containsObject:window]) continue;
        if (now_ms() >= deadline) return DRACUA_MACOS_ERR_AX_UNRESPONSIVE;
        AXUIElementRef element = (__bridge AXUIElementRef)window;
        NSArray *values = nil;
        CGRect have;
        set_timeout(element, deadline);
        error = read_attributes(element, names, &values);
        if (error == kAXErrorCannotComplete) return DRACUA_MACOS_ERR_AX_UNRESPONSIVE;
        if (error != kAXErrorSuccess || !as_rect(values[0], values[1], &have)) continue;
        if (fabs(have.origin.x - want.origin.x) > 1 || fabs(have.origin.y - want.origin.y) > 1 ||
            fabs(have.size.width - want.size.width) > 1 || fabs(have.size.height - want.size.height) > 1) {
            continue;
        }
        [same_frame addObject:window];
        if (want_title.length && [as_text(values[2]) isEqualToString:want_title]) [same_title addObject:window];
    }
    if (same_frame.count == 1) *found = same_frame[0];
    else if (same_title.count == 1) *found = same_title[0];
    return *found ? DRACUA_MACOS_OK : DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
}

// Containers and plain controls whose value is absent or repeats their title.
static bool role_has_value(NSString *role) {
    static NSString *const none[] = {
        @"AXApplication", @"AXWindow", @"AXGroup", @"AXScrollArea", @"AXSplitGroup", @"AXToolbar", @"AXList",
        @"AXTable", @"AXOutline", @"AXRow", @"AXColumn", @"AXCell", @"AXMenuBar", @"AXMenu", @"AXMenuBarItem",
        @"AXMenuItem", @"AXButton", @"AXImage", @"AXWebArea", @"AXTabGroup", @"AXBrowser", @"AXLayoutArea",
        @"AXSortButton", @"AXScrollBar", @"AXLink", @"AXSplitter", @"AXGrowArea", @"AXRuler", @"AXMatte",
        @"AXHeading", @"AXBusyIndicator", @"AXHelpTag",
    };
    for (size_t i = 0; i < sizeof none / sizeof none[0]; i++) {
        if ([role isEqualToString:none[i]]) return false;
    }
    return true;
}

// Passive non-collapsible roles do not need an extra AXUIElementCopyActionNames IPC round trip.
// Interactive roles, clickable image/heading/unknown roles, and AXGroup (including empty collapse
// candidates per #262) still query actions.
static bool role_needs_actions(NSString *role) {
    static NSString *const passive[] = {
        @"AXApplication", @"AXWindow", @"AXScrollArea", @"AXSplitGroup", @"AXTable", @"AXOutline", @"AXColumn",
        @"AXStaticText", @"AXToolbar", @"AXSplitter", @"AXScrollBar", @"AXLayoutArea", @"AXBrowser",
        @"AXList", @"AXRuler", @"AXGrowArea", @"AXTabGroup",
    };
    for (size_t i = 0; i < sizeof passive / sizeof passive[0]; i++) {
        if ([role isEqualToString:passive[i]]) return false;
    }
    return true;
}

// Scroll, browser, and split containers whose direct children (typically AXTable, AXOutline, or
// AXList) should query kAXVisibleChildrenAttribute in their batched read. Table, outline, and list
// rows do not expose kAXVisibleChildrenAttribute and would otherwise pay a fallback
// kAXChildrenAttribute call per row.
static bool parent_role_hints_visible_children(NSString *role) {
    return [role isEqualToString:@"AXScrollArea"] || [role isEqualToString:@"AXBrowser"] ||
           [role isEqualToString:@"AXSplitGroup"];
}

static bool role_prefers_visible_children(NSString *role) {
    return [role isEqualToString:@"AXTable"] || [role isEqualToString:@"AXOutline"] ||
           [role isEqualToString:@"AXList"] || [role isEqualToString:@"AXBrowser"];
}

static bool as_ax_error(id value, AXError *out) {
    if (!is_type(value, AXValueGetTypeID())) return false;
    AXValueRef ref = (__bridge AXValueRef)value;
    if (AXValueGetType(ref) != kAXValueAXErrorType) return false;
    AXError err = kAXErrorSuccess;
    if (!AXValueGetValue(ref, kAXValueAXErrorType, &err)) return false;
    if (out) *out = err;
    return true;
}

static bool ax_child_error_is_benign(AXError err) {
    return err == kAXErrorSuccess || err == kAXErrorNoValue || err == kAXErrorAttributeUnsupported;
}

static void record_child_fetch_error(AXError err, uint32_t *skipped, uint32_t *reason, bool *unresponsive) {
    if (ax_child_error_is_benign(err)) return;
    if (skipped) *skipped = clamp_u32((uint64_t)*skipped + 1u);
    if (reason && *reason == DRACUA_MACOS_TRUNCATED_NONE) *reason = DRACUA_MACOS_TRUNCATED_UNRESPONSIVE;
    if (unresponsive && err == kAXErrorCannotComplete) *unresponsive = true;
}

// Chooses visible_attr only when it is a non-empty NSArray; an empty kAXVisibleChildrenAttribute
// array is treated as no answer and falls back to all_attr (kAXChildrenAttribute).
static NSArray *select_children_array(id visible_attr, AXError visible_err, id all_attr, bool *used_visible) {
    if (used_visible) *used_visible = false;
    if (visible_err == kAXErrorSuccess && is_type(visible_attr, CFArrayGetTypeID()) &&
        [(NSArray *)visible_attr count] > 0) {
        if (used_visible) *used_visible = true;
        return (NSArray *)visible_attr;
    }
    return is_type(all_attr, CFArrayGetTypeID()) ? (NSArray *)all_attr : nil;
}

// Accounts for off-screen children omitted when kAXVisibleChildrenAttribute was chosen.
// Returns the number of omitted children added to *skipped (at least 1 on fail-closed count error).
static uint32_t visible_children_omitted(NSUInteger visible_count, CFIndex full_count, AXError full_err,
                                         uint32_t *skipped, uint32_t *reason, bool *unresponsive) {
    uint32_t omitted = 0;
    if (full_err == kAXErrorSuccess) {
        if (full_count > 0 && (uint64_t)full_count > (uint64_t)visible_count) {
            omitted = clamp_u32((uint64_t)full_count - (uint64_t)visible_count);
            if (skipped) *skipped = clamp_u32((uint64_t)*skipped + (uint64_t)omitted);
            if (reason && *reason == DRACUA_MACOS_TRUNCATED_NONE) *reason = DRACUA_MACOS_TRUNCATED_NODES;
        }
    } else if (!ax_child_error_is_benign(full_err)) {
        // Fail closed when the full child count cannot be verified.
        omitted = 1;
        record_child_fetch_error(full_err, skipped, reason, unresponsive);
    }
    return omitted;
}

static uint64_t collapse_visit_budget(uint32_t node_budget) { return (uint64_t)node_budget * 4u; }

// Reads a value as text. When kAXNumberOfCharactersAttribute reports 0, short-circuit to @"" with
// zero extra AX IPC. Long editable text is asked for by range, so the app never sends a whole
// document. Password fields must not reach this function.
static NSString *read_value(AXUIElementRef element, int64_t characters, bool *cut) {
    if (characters == 0) return @"";
    CFTypeRef raw = NULL;
    if (characters > TEXT_CAP_BYTES) {
        *cut = true;
        CFRange range = CFRangeMake(0, TEXT_CAP_BYTES);
        AXValueRef parameter = AXValueCreate(kAXValueTypeCFRange, &range);
        if (!parameter) return nil;
        AXUIElementCopyParameterizedAttributeValue(element, kAXStringForRangeParameterizedAttribute, parameter, &raw);
        CFRelease(parameter);
    } else {
        AXUIElementCopyAttributeValue(element, kAXValueAttribute, &raw);
    }
    id value = raw ? CFBridgingRelease(raw) : nil;
    if (is_type(value, CFStringGetTypeID())) return value;
    if (is_type(value, CFBooleanGetTypeID())) return [value boolValue] ? @"1" : @"0";
    if (is_type(value, CFNumberGetTypeID())) return [value stringValue];
    if (is_type(value, CFAttributedStringGetTypeID())) return [value string];
    if (is_type(value, CFURLGetTypeID())) return [value absoluteString];
    return nil;
}

static bool is_chromium_or_electron_bundle(NSString *bundle) {
    if (!bundle.length) return false;
    static NSString *const known[] = {
        @"com.google.Chrome",
        @"com.google.Chrome.canary",
        @"org.chromium.Chromium",
        @"com.brave.Browser",
        @"com.microsoft.edgemac",
        @"company.thebrowser.Browser",
        @"com.microsoft.VSCode",
        @"com.tinyspeck.slackmacgap",
        @"com.hnc.Discord",
        @"com.github.Electron",
        @"com.todesktop.230313mzl4w4u92",
        @"notion.id",
        @"com.figma.Desktop",
        @"md.obsidian",
        @"com.linear",
        @"com.spotify.client",
    };
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
        if ([bundle caseInsensitiveCompare:known[i]] == NSOrderedSame) return true;
    }
    return false;
}

static bool manual_ax_seen_or_record(int32_t pid) {
    if (pid <= 0) return true;
    for (size_t i = 0; i < MANUAL_AX_PIDS_CAP; i++) {
        if (g_shim.manual_ax_pids[i] == pid) return true;
    }
    g_shim.manual_ax_pids[g_shim.manual_ax_next] = pid;
    g_shim.manual_ax_next = (g_shim.manual_ax_next + 1) % MANUAL_AX_PIDS_CAP;
    return false;
}

static void enable_manual_accessibility_if_needed(AXUIElementRef app, int32_t pid, uint64_t deadline) {
    NSString *bundle = [NSRunningApplication runningApplicationWithProcessIdentifier:pid].bundleIdentifier;
    if (!is_chromium_or_electron_bundle(bundle)) return;
    if (manual_ax_seen_or_record(pid)) return;
    set_timeout(app, deadline);
    (void)AXUIElementSetAttributeValue(app, CFSTR("AXManualAccessibility"), kCFBooleanTrue);
}

enum {
    ATTR_ROLE, ATTR_SUBROLE, ATTR_TITLE, ATTR_DESCRIPTION, ATTR_HELP, ATTR_IDENTIFIER, ATTR_ENABLED, ATTR_FOCUSED,
    ATTR_SELECTED, ATTR_POSITION, ATTR_SIZE, ATTR_CHARACTERS, ATTR_PLACEHOLDER, ATTR_CHILDREN
};

// Only collapse an AXGroup when AXUIElementCopyActionNames succeeded or cleanly reported no actions.
// Any transient or authorization error prevents collapsing so descendant IDs cannot flip between reads (#262).
static bool actions_error_allows_collapse(AXError err) {
    return err == kAXErrorSuccess || err == kAXErrorNoValue || err == kAXErrorAttributeUnsupported;
}

// Pure layout-only AXGroup wrappers add depth and burn node_budget without carrying identity,
// text, actions, state, or root status. Collapse them so their children attach directly to the
// wrapper's parent at the same depth.
static bool should_collapse_layout_group(uint32_t depth, NSString *role, NSString *subrole, NSString *title,
                                         NSString *description, NSString *help, NSString *placeholder,
                                         NSString *identifier, NSString *value, NSArray *actions, AXError actions_error,
                                         bool focused, bool selected, bool checked, NSArray *children) {
    if (!actions_error_allows_collapse(actions_error)) return false;
    if (depth == 0) return false;
    if (!role || ![role isEqualToString:@"AXGroup"]) return false;
    if (subrole.length > 0) return false;
    if (title.length > 0 || description.length > 0 || help.length > 0 || placeholder.length > 0 ||
        identifier.length > 0 || value.length > 0) {
        return false;
    }
    if (focused || selected || checked) return false;
    for (id action in actions) {
        if (as_text(action).length > 0) return false;
    }
    return children != nil && children.count > 0;
}

// Injectable internal AX operations for walk_from_root so Tier 1 tests can drive the real
// breadth-first walker without touching the live desktop. All fields are plain C pointers so clang
// emits no ARC struct helpers or external symbols.
typedef struct {
    uint64_t (*clock_ms)(void *ctx);
    bool (*is_element)(id value, void *ctx);
    AXError (*read_attrs)(AXUIElementRef element, NSArray *names, uint64_t deadline,
                          NSArray *__autoreleasing *values, void *ctx);
    AXError (*copy_actions)(AXUIElementRef element, uint64_t deadline, NSArray *__autoreleasing *actions, void *ctx);
    AXError (*copy_attr)(AXUIElementRef element, CFStringRef attr, uint64_t deadline, id __autoreleasing *value,
                         void *ctx);
    AXError (*get_attr_count)(AXUIElementRef element, CFStringRef attr, uint64_t deadline, CFIndex *count, void *ctx);
    NSString *(*read_value)(AXUIElementRef element, int64_t characters, uint64_t deadline, bool *cut, void *ctx);
    void *ctx;
} ax_walk_ops_t;

static uint64_t live_walk_clock_ms(void *ctx) {
    (void)ctx;
    return now_ms();
}

static bool live_walk_is_element(id value, void *ctx) {
    (void)ctx;
    return is_type(value, AXUIElementGetTypeID());
}

static AXError live_walk_read_attrs(AXUIElementRef element, NSArray *names, uint64_t deadline,
                                    NSArray *__autoreleasing *values, void *ctx) {
    (void)ctx;
    set_timeout(element, deadline);
    return read_attributes(element, names, values);
}

static AXError live_walk_copy_actions(AXUIElementRef element, uint64_t deadline, NSArray *__autoreleasing *actions,
                                      void *ctx) {
    (void)ctx;
    CFArrayRef raw = NULL;
    set_timeout(element, deadline);
    AXError err = AXUIElementCopyActionNames(element, &raw);
    if (actions) *actions = raw ? CFBridgingRelease(raw) : nil;
    else if (raw) CFRelease(raw);
    return err;
}

static AXError live_walk_copy_attr(AXUIElementRef element, CFStringRef attr, uint64_t deadline,
                                   id __autoreleasing *value, void *ctx) {
    (void)ctx;
    CFTypeRef raw = NULL;
    set_timeout(element, deadline);
    AXError err = AXUIElementCopyAttributeValue(element, attr, &raw);
    if (value) *value = raw ? CFBridgingRelease(raw) : nil;
    else if (raw) CFRelease(raw);
    return err;
}

static AXError live_walk_get_attr_count(AXUIElementRef element, CFStringRef attr, uint64_t deadline, CFIndex *count,
                                        void *ctx) {
    (void)ctx;
    set_timeout(element, deadline);
    return AXUIElementGetAttributeValueCount(element, attr, count);
}

static NSString *live_walk_read_value(AXUIElementRef element, int64_t characters, uint64_t deadline, bool *cut,
                                      void *ctx) {
    (void)ctx;
    if (characters != 0) set_timeout(element, deadline);
    return read_value(element, characters, cut);
}

static ax_walk_ops_t live_ax_walk_ops(void) {
    ax_walk_ops_t ops = {
        .clock_ms = live_walk_clock_ms,
        .is_element = live_walk_is_element,
        .read_attrs = live_walk_read_attrs,
        .copy_actions = live_walk_copy_actions,
        .copy_attr = live_walk_copy_attr,
        .get_attr_count = live_walk_get_attr_count,
        .read_value = live_walk_read_value,
        .ctx = NULL,
    };
    return ops;
}

// Fetches one node's children through a single checked path across all four walk modes (lazy
// menu items, parent-hinted visible children, role-preferred visible children, and default batched
// children). Every non-benign AXError is recorded via record_child_fetch_error so a partial tree
// never reports truncated == 0.
static NSArray *fetch_node_children(AXUIElementRef element, NSString *role, bool lazy, bool selected,
                                    bool prefer_visible, id batched_children, uint64_t deadline,
                                    const ax_walk_ops_t *ops, uint32_t *skipped, uint32_t *reason,
                                    bool *unresponsive) {
    if (lazy) {
        if (!selected) return nil;
        id all_attr = nil;
        AXError all_err = ops->copy_attr(element, kAXChildrenAttribute, deadline, &all_attr, ops->ctx);
        if (all_err != kAXErrorSuccess) {
            record_child_fetch_error(all_err, skipped, reason, unresponsive);
            return nil;
        }
        return is_type(all_attr, CFArrayGetTypeID()) ? (NSArray *)all_attr : nil;
    }
    if (prefer_visible) {
        if (is_type(batched_children, CFArrayGetTypeID()) && [(NSArray *)batched_children count] > 0) {
            NSArray *visible = (NSArray *)batched_children;
            CFIndex full_count = 0;
            AXError count_err = ops->get_attr_count(element, kAXChildrenAttribute, deadline, &full_count, ops->ctx);
            visible_children_omitted(visible.count, full_count, count_err, skipped, reason, unresponsive);
            return visible;
        }
        id all_attr = nil;
        AXError all_err = ops->copy_attr(element, kAXChildrenAttribute, deadline, &all_attr, ops->ctx);
        if (all_err == kAXErrorSuccess) {
            return is_type(all_attr, CFArrayGetTypeID()) ? (NSArray *)all_attr : nil;
        }
        if (!ax_child_error_is_benign(all_err)) {
            record_child_fetch_error(all_err, skipped, reason, unresponsive);
            return nil;
        }
        AXError vis_err = kAXErrorSuccess;
        if (as_ax_error(batched_children, &vis_err) && !ax_child_error_is_benign(vis_err)) {
            record_child_fetch_error(vis_err, skipped, reason, unresponsive);
        }
        return nil;
    }
    if (role_prefers_visible_children(role)) {
        id vis_attr = nil;
        AXError vis_err = ops->copy_attr(element, kAXVisibleChildrenAttribute, deadline, &vis_attr, ops->ctx);
        bool used_visible = false;
        NSArray *chosen = select_children_array(vis_attr, vis_err, batched_children, &used_visible);
        if (used_visible) {
            if (is_type(batched_children, CFArrayGetTypeID())) {
                CFIndex full_count = (CFIndex)[(NSArray *)batched_children count];
                visible_children_omitted(chosen.count, full_count, kAXErrorSuccess, skipped, reason, unresponsive);
            } else {
                AXError batched_err = kAXErrorSuccess;
                if (as_ax_error(batched_children, &batched_err)) {
                    visible_children_omitted(chosen.count, 0, batched_err, skipped, reason, unresponsive);
                } else {
                    CFIndex full_count = 0;
                    AXError count_err =
                        ops->get_attr_count(element, kAXChildrenAttribute, deadline, &full_count, ops->ctx);
                    visible_children_omitted(chosen.count, full_count, count_err, skipped, reason, unresponsive);
                }
            }
            return chosen;
        }
        if (chosen != nil) return chosen;
        AXError batched_err = kAXErrorSuccess;
        if (as_ax_error(batched_children, &batched_err) && !ax_child_error_is_benign(batched_err)) {
            record_child_fetch_error(batched_err, skipped, reason, unresponsive);
        } else if (!ax_child_error_is_benign(vis_err)) {
            record_child_fetch_error(vis_err, skipped, reason, unresponsive);
        }
        return nil;
    }
    if (is_type(batched_children, CFArrayGetTypeID())) return (NSArray *)batched_children;
    AXError batched_err = kAXErrorSuccess;
    if (as_ax_error(batched_children, &batched_err)) {
        record_child_fetch_error(batched_err, skipped, reason, unresponsive);
    }
    return nil;
}

static void enqueue_collapsed_children(NSMutableArray<NSArray *> *queue, NSMutableSet *seen, NSArray *children,
                                       int parent, uint32_t depth, bool lazy_children, bool prefer_visible,
                                       const ax_walk_ops_t *ops) {
    for (id child in children) {
        if (ops && ops->is_element && !ops->is_element(child, ops->ctx)) continue;
        if (!child || [seen containsObject:child]) continue;
        [seen addObject:child];
        [queue addObject:@[ child, @(parent), @(depth), @(lazy_children), @(prefer_visible) ]];
    }
}

// One waiting element, stored as [element, parent index, depth, lazy, prefer_visible]. A lazy
// element is a menu item: asking a closed one for children makes the app build the menu, and can hang.
static int32_t walk_from_root(id root, const dracua_macos_ax_req_t *req, dracua_macos_ax_stats_t *stats,
                              NSMutableData *out, uint64_t started, const ax_walk_ops_t *ops) {
    uint64_t deadline = started + req->time_budget_ms;
    struct snapshot_slot *slot = find_slot(req->pid, req->window_id);
    if (slot) slot->ready = false;

    NSArray *eager_names = @[
        (__bridge NSString *)kAXRoleAttribute, (__bridge NSString *)kAXSubroleAttribute,
        (__bridge NSString *)kAXTitleAttribute, (__bridge NSString *)kAXDescriptionAttribute,
        (__bridge NSString *)kAXHelpAttribute, (__bridge NSString *)kAXIdentifierAttribute,
        (__bridge NSString *)kAXEnabledAttribute, (__bridge NSString *)kAXFocusedAttribute,
        (__bridge NSString *)kAXSelectedAttribute, (__bridge NSString *)kAXPositionAttribute,
        (__bridge NSString *)kAXSizeAttribute, (__bridge NSString *)kAXNumberOfCharactersAttribute,
        (__bridge NSString *)kAXPlaceholderValueAttribute, (__bridge NSString *)kAXChildrenAttribute
    ];
    NSArray *visible_eager_names = @[
        (__bridge NSString *)kAXRoleAttribute, (__bridge NSString *)kAXSubroleAttribute,
        (__bridge NSString *)kAXTitleAttribute, (__bridge NSString *)kAXDescriptionAttribute,
        (__bridge NSString *)kAXHelpAttribute, (__bridge NSString *)kAXIdentifierAttribute,
        (__bridge NSString *)kAXEnabledAttribute, (__bridge NSString *)kAXFocusedAttribute,
        (__bridge NSString *)kAXSelectedAttribute, (__bridge NSString *)kAXPositionAttribute,
        (__bridge NSString *)kAXSizeAttribute, (__bridge NSString *)kAXNumberOfCharactersAttribute,
        (__bridge NSString *)kAXPlaceholderValueAttribute, (__bridge NSString *)kAXVisibleChildrenAttribute
    ];
    NSArray *lazy_names = [eager_names subarrayWithRange:NSMakeRange(0, ATTR_CHILDREN)];

    NSMutableArray<NSArray *> *queue = [NSMutableArray arrayWithObject:@[ root, @-1, @0, @NO, @NO ]];
    NSMutableSet *seen = [NSMutableSet setWithObject:root];
    NSMutableArray *elements = [NSMutableArray array];
    NSMutableData *rows = [NSMutableData data];
    NSUInteger head = 0;
    uint32_t reason = DRACUA_MACOS_TRUNCATED_NONE, skipped = 0;
    uint64_t collapsed_visits = 0;
    uint64_t max_collapsed = collapse_visit_budget(req->node_budget);
    int silent = 0;

    put(out, "[");
    while (head < queue.count) {
        if (stats->nodes_visited >= req->node_budget) {
            reason = DRACUA_MACOS_TRUNCATED_NODES;
            break;
        }
        if (ops->clock_ms(ops->ctx) >= deadline) {
            reason = DRACUA_MACOS_TRUNCATED_TIME;
            break;
        }
        if (silent >= UNRESPONSIVE_LIMIT) {
            reason = DRACUA_MACOS_TRUNCATED_UNRESPONSIVE;
            break;
        }
        @autoreleasepool {
            NSArray *entry = queue[head++];
            id node = entry[0];
            AXUIElementRef element = (__bridge AXUIElementRef)node;
            int parent = [entry[1] intValue];
            uint32_t depth = [entry[2] unsignedIntValue];
            bool lazy = [entry[3] boolValue];
            bool prefer_visible = [entry[4] boolValue];

            NSArray *v = nil;
            NSArray *query_names = lazy ? lazy_names : (prefer_visible ? visible_eager_names : eager_names);
            AXError error = ops->read_attrs(element, query_names, deadline, &v, ops->ctx);
            if (error != kAXErrorSuccess) {
                stats->nodes_visited++;
                if (depth == 0) return ax_status(error);
                // An element that vanished mid-walk is normal. Silence is not.
                if (error == kAXErrorCannotComplete) {
                    silent++;
                    skipped++;
                }
                continue;
            }

            NSString *role = as_text(v[ATTR_ROLE]) ?: @"AXUnknown";
            NSString *subrole = as_text(v[ATTR_SUBROLE]);
            bool secure = [subrole isEqualToString:(__bridge NSString *)kAXSecureTextFieldSubrole] ||
                          [role isEqualToString:(__bridge NSString *)kAXSecureTextFieldSubrole];
            NSString *title = as_text(v[ATTR_TITLE]);
            NSString *description = as_text(v[ATTR_DESCRIPTION]);
            NSString *help = as_text(v[ATTR_HELP]);
            NSString *identifier = as_text(v[ATTR_IDENTIFIER]);
            NSString *placeholder = secure ? nil : as_text(v[ATTR_PLACEHOLDER]);

            bool enabled = false, has_enabled = as_bool(v[ATTR_ENABLED], &enabled);
            bool focused = false, has_focused = as_bool(v[ATTR_FOCUSED], &focused);
            bool selected = false, has_selected = as_bool(v[ATTR_SELECTED], &selected);

            NSMutableArray<NSString *> *action_names = nil;
            AXError actions_error = kAXErrorSuccess;
            if (role_needs_actions(role)) {
                NSArray *actions = nil;
                actions_error = ops->copy_actions(element, deadline, &actions, ops->ctx);
                for (id action in actions) {
                    NSString *name = as_text(action);
                    if (!name.length) continue;
                    if (!action_names) action_names = [NSMutableArray array];
                    [action_names addObject:name];
                }
            }

            bool child_unresponsive = false;
            id batched_children = (!lazy && v.count > ATTR_CHILDREN) ? v[ATTR_CHILDREN] : nil;
            NSArray *child_array =
                fetch_node_children(element, role, lazy, selected, prefer_visible, batched_children, deadline, ops,
                                    &skipped, &reason, &child_unresponsive);
            if (child_unresponsive) silent++;
            else silent = 0;

            if (collapsed_visits < max_collapsed &&
                should_collapse_layout_group(depth, role, subrole, title, description, help, placeholder, identifier,
                                             nil, action_names, actions_error, focused, selected, false, child_array)) {
                collapsed_visits++;
                enqueue_collapsed_children(queue, seen, child_array, parent, depth, lazy, prefer_visible, ops);
                continue;
            }

            stats->nodes_visited++;
            NSUInteger index = elements.count;
            [elements addObject:node];

            put(out, index ? ",{" : "{");
            put_int(out, "index", (int64_t)index);
            put(out, ",");
            if (parent < 0) put(out, "\"parent\":null");
            else put_int(out, "parent", parent);
            put(out, ",");
            element_row row = {element_label(parent < 0, role, subrole, identifier, title), parent, out.length};
            [rows appendBytes:&row length:sizeof row];
            put_int(out, "depth", depth);
            put_text(out, "role", role);
            if (subrole.length) put_text(out, "subrole", subrole);
            if (title.length) put_text(out, "title", title);
            if (description.length) put_text(out, "description", description);
            if (help.length) put_text(out, "help", help);
            if (identifier.length) put_text(out, "identifier", identifier);

            if (has_enabled) {
                put(out, ",");
                put_bool(out, "enabled", enabled);
            }
            if (has_focused) {
                put(out, ",");
                put_bool(out, "focused", focused);
            }
            if (has_selected) {
                put(out, ",");
                put_bool(out, "selected", selected);
            }
            CGRect frame;
            if (as_rect(v[ATTR_POSITION], v[ATTR_SIZE], &frame)) {
                put(out, ",");
                put_rect(out, frame);
            }

            if (secure) {
                put(out, ",\"value\":\"[redacted]\",\"value_redacted\":true");
            } else {
                if (placeholder.length) put_text(out, "placeholder", placeholder);
                if (role_has_value(role)) {
                    id count = v[ATTR_CHARACTERS];
                    bool has_chars = is_type(count, CFNumberGetTypeID());
                    int64_t chars = has_chars ? [count longLongValue] : -1;
                    bool cut = false;
                    NSString *value = ops->read_value(element, chars, deadline, &cut, ops->ctx);
                    if (value && put_text(out, "value", value)) cut = true;
                    if (cut) put(out, ",\"value_truncated\":true");
                    if (has_chars && chars >= 0) {
                        put(out, ",");
                        put_int(out, "value_chars", chars);
                    }
                }
            }

            if (action_names.count > 0) {
                bool first = true;
                for (NSString *name in action_names) {
                    put(out, first ? ",\"actions\":[" : ",");
                    put_string(out, name, TEXT_CAP_BYTES);
                    first = false;
                }
                put(out, "]");
            }
            put(out, "}");

            if (!child_array) continue;
            // Roles are known only after a read, so a menu's items are marked by their parent.
            bool lazy_children = [role isEqualToString:(__bridge NSString *)kAXMenuBarRole] ||
                                 [role isEqualToString:(__bridge NSString *)kAXMenuRole];
            bool child_prefer_visible = !lazy_children && parent_role_hints_visible_children(role);
            for (id child in child_array) {
                if ((ops->is_element && !ops->is_element(child, ops->ctx)) || [seen containsObject:child]) continue;
                [seen addObject:child];
                if (depth >= req->depth_budget) {
                    skipped++;
                    if (reason == DRACUA_MACOS_TRUNCATED_NONE) reason = DRACUA_MACOS_TRUNCATED_DEPTH;
                } else {
                    [queue addObject:@[ child, @(index), @(depth + 1), @(lazy_children), @(child_prefer_visible) ]];
                }
            }
        }
    }
    put(out, "]");
    // Elements that never answered make the tree partial even if the walk went on.
    if (reason == DRACUA_MACOS_TRUNCATED_NONE && skipped > 0) reason = DRACUA_MACOS_TRUNCATED_UNRESPONSIVE;
    stats->nodes_pending = clamp_u32((uint64_t)skipped + (uint64_t)(queue.count - head));
    stats->truncation_reason = reason;
    stats->truncated = reason != DRACUA_MACOS_TRUNCATED_NONE;
    name_elements(open_slot(req->pid, req->window_id), elements, rows, out);
    return DRACUA_MACOS_OK;
}

static int32_t walk(const dracua_macos_ax_req_t *req, dracua_macos_ax_stats_t *stats, NSMutableData *out,
                    uint64_t started) {
    uint64_t deadline = started + req->time_budget_ms;
    struct snapshot_slot *slot = find_slot(req->pid, req->window_id);
    if (slot) slot->ready = false;
    int32_t status = ax_preflight(req->pid);
    if (status != DRACUA_MACOS_OK) return status;

    id app = CFBridgingRelease(AXUIElementCreateApplication(req->pid));
    if (!app) return DRACUA_MACOS_ERR_INTERNAL;
    enable_manual_accessibility_if_needed((__bridge AXUIElementRef)app, req->pid, deadline);
    id root = app;
    if (req->window_id != 0) {
        root = nil;
        status = find_ax_window((__bridge AXUIElementRef)app, req->pid, req->window_id, deadline, &root);
        if (status != DRACUA_MACOS_OK) return status;
    }
    ax_walk_ops_t ops = live_ax_walk_ops();
    return walk_from_root(root, req, stats, out, started, &ops);
}

// Jobs live on the waiting caller's stack, and the caller owns their objects. A struct with
// strong fields would make clang emit an external destructor symbol.
typedef struct {
    const dracua_macos_ax_req_t *req;
    dracua_macos_ax_stats_t *stats;
    uint8_t *json_buf;
    size_t json_cap;
    int32_t status;
    __unsafe_unretained dispatch_semaphore_t done;
} snapshot_job;

static void run_snapshot(void *context) {
    snapshot_job *job = context;
    dispatch_semaphore_t done = job->done; // the job is gone once the caller wakes
    @autoreleasepool {
        uint64_t started = now_ms();
        NSMutableData *out = [NSMutableData data];
        job->status = walk(job->req, job->stats, out, started);
        if (job->status == DRACUA_MACOS_OK) {
            job->stats->bytes_written = clamp_u32(out.length);
            job->status = copy_out(out, job->json_buf, job->json_cap);
        }
        job->stats->elapsed_ms = clamp_u32(now_ms() - started);
    }
    dispatch_semaphore_signal(done);
}

// dispatch_sync may run its work on the calling thread, which could be the main thread or an
// event-tap thread. Hand the work to the queue and wait for it instead.
int32_t dracua_macos_ax_snapshot_json(const dracua_macos_ax_req_t *req, dracua_macos_ax_stats_t *stats,
                                      uint8_t *json_buf, size_t json_cap) {
    if (!stats) return DRACUA_MACOS_ERR_INVALID_ARG;
    memset(stats, 0, sizeof *stats);
    if (!req || (!json_buf && json_cap > 0) || req->pid <= 0 || req->node_budget == 0 || req->time_budget_ms == 0) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        shim_init();
        dispatch_semaphore_t done __attribute__((objc_precise_lifetime)) = dispatch_semaphore_create(0);
        snapshot_job job = {req, stats, json_buf, json_cap, DRACUA_MACOS_ERR_INTERNAL, done};
        dispatch_async_f(g_shim.ax_queue, &job, run_snapshot);
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        return job.status;
    }
}

typedef struct {
    int32_t pid;
    uint64_t window_id;
    __unsafe_unretained NSString *action;
    __unsafe_unretained NSString *value;
    uint64_t element_id;
    AXError error;
    int32_t status;
    __unsafe_unretained dispatch_semaphore_t done;
} perform_job;

// These controls take a number. A string would be refused or ignored.
static bool role_takes_number(NSString *role) {
    return [role isEqualToString:(__bridge NSString *)kAXSliderRole] ||
           [role isEqualToString:(__bridge NSString *)kAXCheckBoxRole] ||
           [role isEqualToString:(__bridge NSString *)kAXRadioButtonRole] ||
           [role isEqualToString:(__bridge NSString *)kAXScrollBarRole] ||
           [role isEqualToString:(__bridge NSString *)kAXIncrementorRole] ||
           [role isEqualToString:(__bridge NSString *)kAXSplitterRole] ||
           [role isEqualToString:(__bridge NSString *)kAXValueIndicatorRole];
}

static int32_t perform(perform_job *job) {
    int32_t status = ax_preflight(job->pid);
    if (status != DRACUA_MACOS_OK) return status;
    if (job->window_id != 0 && !window_of(job->pid, job->window_id)) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    element_mark mark;
    AXUIElementRef element = find_element(find_slot(job->pid, job->window_id), job->element_id, &mark);
    if (!element) return DRACUA_MACOS_ERR_ELEMENT_STALE;

    // The app may have changed or reused the element since the snapshot, so look once more.
    // Nothing has been sent yet, so any doubt here is a plain refusal.
    NSArray *names = @[
        (__bridge NSString *)kAXRoleAttribute, (__bridge NSString *)kAXSubroleAttribute,
        (__bridge NSString *)kAXTitleAttribute, (__bridge NSString *)kAXIdentifierAttribute
    ];
    NSArray *v = nil;
    AXUIElementSetMessagingTimeout(element, AX_TIMEOUT_SECONDS);
    job->error = read_attributes(element, names, &v);
    if (job->error == kAXErrorAPIDisabled) return ax_status(job->error);
    if (job->error != kAXErrorSuccess) return DRACUA_MACOS_ERR_ELEMENT_STALE;
    NSString *role = as_text(v[0]) ?: @"AXUnknown";
    uint64_t label = element_label(mark.parent_id == 0, role, as_text(v[1]), as_text(v[3]), as_text(v[2]));
    if (element_key(mark.parent_id, label) != mark.key) return DRACUA_MACOS_ERR_ELEMENT_STALE;

    if (![job->action isEqualToString:@"set_value"]) {
        job->error = AXUIElementPerformAction(element, (__bridge CFStringRef)job->action);
        return ax_status(job->error);
    }
    id value = job->value;
    if (role_takes_number(role)) {
        NSScanner *scanner = [NSScanner scannerWithString:job->value];
        double number = 0;
        if (![scanner scanDouble:&number] || !scanner.atEnd || !isfinite(number)) return DRACUA_MACOS_ERR_INVALID_ARG;
        value = @(number);
    }
    job->error = AXUIElementSetAttributeValue(element, kAXValueAttribute, (__bridge CFTypeRef)value);
    return ax_status(job->error);
}

static void run_perform(void *context) {
    perform_job *job = context;
    dispatch_semaphore_t done = job->done;
    @autoreleasepool {
        job->status = perform(job);
    }
    dispatch_semaphore_signal(done);
}

int32_t dracua_macos_ax_perform(int32_t pid, uint64_t window_id, const uint8_t *action_utf8, size_t action_len,
                                const uint8_t *value_utf8, size_t value_len, uint64_t element_id,
                                int32_t *out_ax_error) {
    if (!out_ax_error) return DRACUA_MACOS_ERR_INVALID_ARG;
    *out_ax_error = 0;
    if (pid <= 0) return DRACUA_MACOS_ERR_INVALID_ARG;
    @autoreleasepool {
        shim_init();
        // Precise lifetime keeps both strings alive until the queue is done with them.
        NSString *action __attribute__((objc_precise_lifetime)) = text_from(action_utf8, action_len);
        NSString *value __attribute__((objc_precise_lifetime)) = text_from(value_utf8, value_len);
        if (!action.length || !value) return DRACUA_MACOS_ERR_INVALID_ARG;
        dispatch_semaphore_t done __attribute__((objc_precise_lifetime)) = dispatch_semaphore_create(0);
        perform_job job = {pid, window_id, action, value, element_id, kAXErrorSuccess, DRACUA_MACOS_ERR_INTERNAL,
                           done};
        dispatch_async_f(g_shim.ax_queue, &job, run_perform);
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        *out_ax_error = job.error;
        return job.status;
    }
}

// ---------------------------------------------------------------- a person's input

static const CGEventType g_human_types[] = {
    kCGEventKeyDown, kCGEventLeftMouseDown, kCGEventRightMouseDown, kCGEventOtherMouseDown};
#define HUMAN_TYPES (sizeof g_human_types / sizeof g_human_types[0])

typedef struct {
    uint64_t window_id;
    uint64_t used; // 0 for an empty slot
    uint64_t seen; // the whole Mac's count at the last call
    uint64_t count;
    bool in_front;
} human_slot;

// Presses that dracua sent and macOS may or may not count. The counters do not say who pressed,
// and reading the mark on each event would take an event tap, which needs a permission. So a rise
// that these presses explain is held back. If they are not all counted in time, macOS does not
// count this way of sending: what was held back was a person's, so it is given back, and nothing
// is held back for this way again. A mistake here can delay a person's press or report one that
// was not there. It can hide one only if a person presses at least as often, with the same kind
// of press, before the first answer is in.
typedef struct {
    uint32_t owed[HUMAN_TYPES];
    uint32_t held[HUMAN_TYPES];
    uint64_t until; // 0 when nothing is owed
    bool not_counted;
} own_presses;

enum { SENT_TO_FRONT, SENT_TO_PROCESS, WAYS_TO_SEND };

// Guarded by `lock`.
static struct {
    os_unfair_lock lock;
    uint32_t raw[HUMAN_TYPES];
    uint64_t total;
    uint64_t clock;
    human_slot slots[HUMAN_SLOTS];
    own_presses own[WAYS_TO_SEND];
} g_human = {.lock = OS_UNFAIR_LOCK_INIT};

// Closes a ledger that is settled, and returns how many held presses were a person's after all.
static uint64_t settle_own(own_presses *own, uint64_t now) {
    uint64_t held = 0;
    bool all = true;
    if (!own->until) return 0;
    for (size_t i = 0; i < HUMAN_TYPES; i++) {
        held += own->held[i];
        if (own->held[i] < own->owed[i]) all = false;
    }
    if (!all && now < own->until) return 0;
    *own = (own_presses){.not_counted = !all};
    return all ? 0 : held;
}

// Adds what a person pressed since the last call. The counters are 32 bits wide and may wrap
// around. They cover the whole Mac, so dracua's own presses are taken out here, once for every
// window, and never from one window's count.
static uint64_t human_total(const uint32_t raw[HUMAN_TYPES], uint64_t now) {
    for (size_t i = 0; i < HUMAN_TYPES; i++) {
        uint32_t rise = raw[i] - g_human.raw[i];
        g_human.raw[i] = raw[i];
        for (size_t way = 0; way < WAYS_TO_SEND; way++) {
            own_presses *own = &g_human.own[way];
            uint32_t mine = MIN(rise, own->owed[i] - own->held[i]);
            own->held[i] += mine;
            rise -= mine;
        }
        g_human.total += rise;
    }
    for (size_t way = 0; way < WAYS_TO_SEND; way++) g_human.total += settle_own(&g_human.own[way], now);
    return g_human.total;
}

// Notes presses that are about to be sent. Count what came before them first.
static void owe_presses(int way, const uint32_t presses[HUMAN_TYPES], uint64_t now) {
    own_presses *own = &g_human.own[way];
    uint64_t sum = 0;
    for (size_t i = 0; i < HUMAN_TYPES; i++) sum += presses[i];
    if (own->not_counted || sum == 0) return;
    for (size_t i = 0; i < HUMAN_TYPES; i++) own->owed[i] += presses[i];
    if (!own->until) own->until = now + OWN_PRESS_WAIT_MS; // later sends join, and never add time
}

// The person's count for the whole Mac. The caller holds the lock.
static uint64_t read_human_total(void) {
    uint32_t raw[HUMAN_TYPES];
    for (size_t i = 0; i < HUMAN_TYPES; i++) {
        raw[i] = CGEventSourceCounterForEventType(kCGEventSourceStateHIDSystemState, g_human_types[i]);
    }
    return human_total(raw, now_ms());
}

static uint64_t locked_human_total(void) {
    os_unfair_lock_lock(&g_human.lock);
    uint64_t total = read_human_total();
    os_unfair_lock_unlock(&g_human.lock);
    return total;
}

// The count for one window. A new window starts at the whole Mac's count, which no window's
// own count can pass, so a window that lost its slot never goes down.
static uint64_t human_credit(uint64_t window_id, uint64_t total, bool in_front) {
    human_slot *slot = &g_human.slots[0];
    for (size_t i = 0; i < HUMAN_SLOTS; i++) {
        human_slot *other = &g_human.slots[i];
        if (other->used && other->window_id == window_id) {
            slot = other;
            break;
        }
        if (other->used < slot->used) slot = other;
    }
    if (!slot->used || slot->window_id != window_id) *slot = (human_slot){window_id, 0, total, total, in_front};
    if (in_front || slot->in_front) slot->count += total - slot->seen;
    slot->seen = total;
    slot->in_front = in_front;
    slot->used = ++g_human.clock;
    return slot->count;
}

int32_t dracua_macos_human_events(uint64_t window_id, uint64_t *out_count) {
    if (!out_count) return DRACUA_MACOS_ERR_INVALID_ARG;
    *out_count = 0;
    if (window_id > UINT32_MAX) return DRACUA_MACOS_ERR_INVALID_ARG;
    @autoreleasepool {
        bool in_front = window_id == 0;
        if (!in_front) {
            int32_t front = front_pid();
            in_front = front && window_of(front, window_id);
        }
        os_unfair_lock_lock(&g_human.lock);
        *out_count = human_credit(window_id, read_human_total(), in_front);
        os_unfair_lock_unlock(&g_human.lock);
        return DRACUA_MACOS_OK;
    }
}

// ---------------------------------------------------------------- moving and raising a window

// One piece of work on one window, run on ax_queue while the caller waits. After something was
// sent to the app, every failure is DRACUA_MACOS_ERR_ACTION_FAILED. Any other error means that
// nothing was sent.
typedef struct window_job {
    int32_t (*work)(const struct window_job *job, AXUIElementRef app, AXUIElementRef window, uint64_t deadline);
    int32_t pid;
    uint64_t window_id;
    CGRect frame;         // for set_frame
    const CGPoint *point; // for bring_forward: where a click will land, or NULL for keys
    int32_t status;
    __unsafe_unretained dispatch_semaphore_t done;
} window_job;

static int32_t work_on_window(const window_job *job) {
    uint64_t deadline = now_ms() + WINDOW_DEADLINE_MS;
    int32_t status = ax_preflight(job->pid);
    if (status != DRACUA_MACOS_OK) return status;
    // Only borrowed references are passed on, so ARC must not let go of either one early.
    id app __attribute__((objc_precise_lifetime)) = CFBridgingRelease(AXUIElementCreateApplication(job->pid));
    if (!app) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    id found = nil;
    status = find_ax_window((__bridge AXUIElementRef)app, job->pid, job->window_id, deadline, &found);
    if (status != DRACUA_MACOS_OK) return status;
    id window __attribute__((objc_precise_lifetime)) = found;
    return job->work(job, (__bridge AXUIElementRef)app, (__bridge AXUIElementRef)window, deadline);
}

static void run_window_job(void *context) {
    window_job *job = context;
    dispatch_semaphore_t done = job->done;
    @autoreleasepool {
        job->status = work_on_window(job);
    }
    dispatch_semaphore_signal(done);
}

static int32_t wait_for_window_job(window_job job) {
    dispatch_semaphore_t done __attribute__((objc_precise_lifetime)) = dispatch_semaphore_create(0);
    job.done = done;
    dispatch_async_f(g_shim.ax_queue, &job, run_window_job);
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    return job.status;
}

static int32_t check_settable(AXUIElementRef element, CFStringRef attribute, uint64_t deadline) {
    Boolean settable = false;
    set_timeout(element, deadline);
    AXError error = AXUIElementIsAttributeSettable(element, attribute, &settable);
    if (error == kAXErrorCannotComplete || error == kAXErrorAPIDisabled) return ax_status(error);
    return error == kAXErrorSuccess && settable ? DRACUA_MACOS_OK : DRACUA_MACOS_ERR_UNSUPPORTED;
}

static bool set_geometry(AXUIElementRef element, CFStringRef attribute, AXValueType type, const void *value,
                         uint64_t deadline) {
    AXValueRef boxed = AXValueCreate(type, value);
    if (!boxed) return false;
    set_timeout(element, deadline);
    AXError error = AXUIElementSetAttributeValue(element, attribute, boxed);
    CFRelease(boxed);
    return error == kAXErrorSuccess;
}

static bool frame_is_valid(CGRect frame) {
    // The size is read from the struct, because CGRectGetWidth hides a negative one.
    return isfinite(frame.origin.x) && isfinite(frame.origin.y) && isfinite(frame.size.width) &&
           isfinite(frame.size.height) && frame.size.width > 0 && frame.size.height > 0;
}

// Asks only for what changes, so a window with a fixed size can still be moved.
static int32_t set_frame(const window_job *job, AXUIElementRef app, AXUIElementRef window, uint64_t deadline) {
    (void)app;
    NSDictionary *target = window_of(job->pid, job->window_id);
    if (!target) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    CGRect have = window_bounds(target), want = job->frame;
    bool move = !CGPointEqualToPoint(have.origin, want.origin), resize = !CGSizeEqualToSize(have.size, want.size);
    int32_t status = move ? check_settable(window, kAXPositionAttribute, deadline) : DRACUA_MACOS_OK;
    if (status == DRACUA_MACOS_OK && resize) status = check_settable(window, kAXSizeAttribute, deadline);
    if (status != DRACUA_MACOS_OK) return status;
    if (now_ms() >= deadline) return DRACUA_MACOS_ERR_AX_UNRESPONSIVE;
    if (move && !set_geometry(window, kAXPositionAttribute, kAXValueTypeCGPoint, &want.origin, deadline)) {
        return DRACUA_MACOS_ERR_ACTION_FAILED;
    }
    if (resize && !set_geometry(window, kAXSizeAttribute, kAXValueTypeCGSize, &want.size, deadline)) {
        return DRACUA_MACOS_ERR_ACTION_FAILED;
    }
    return DRACUA_MACOS_OK;
}

int32_t dracua_macos_set_window_frame(int32_t pid, uint64_t window_id, double x, double y, double width,
                                      double height) {
    window_job job = {.work = set_frame, .pid = pid, .window_id = window_id, .frame = {{x, y}, {width, height}}};
    if (pid <= 0 || window_id == 0 || window_id > UINT32_MAX || !frame_is_valid(job.frame)) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        shim_init();
        return wait_for_window_job(job);
    }
}

// The window that real input would reach, from a list ordered front to back, or 0. Keys go to the
// first normal window. A click goes to the first window under the point on any layer below the
// pointer. A see-through overlay counts too: refusing a click is better than misplacing one.
static uint64_t window_in_front(NSArray<NSDictionary *> *windows, const CGPoint *point) {
    for (NSDictionary *window in windows) {
        int layer = [window[(__bridge NSString *)kCGWindowLayer] intValue];
        if ([window[(__bridge NSString *)kCGWindowAlpha] doubleValue] <= 0) continue;
        if (point ? layer >= CGWindowLevelForKey(kCGCursorWindowLevelKey) : layer != 0) continue;
        if (point && !CGRectContainsPoint(window_bounds(window), *point)) continue;
        return [window[(__bridge NSString *)kCGWindowNumber] unsignedIntValue];
    }
    return 0;
}

// Asks the app itself, because the workspace's answer can be old when no main loop runs.
static bool is_forward(const window_job *job, AXUIElementRef app, uint64_t deadline) {
    CFTypeRef raw = NULL;
    bool front = false;
    set_timeout(app, deadline);
    AXUIElementCopyAttributeValue(app, kAXFrontmostAttribute, &raw);
    if (!as_bool(raw ? CFBridgingRelease(raw) : nil, &front) || !front) return false;
    NSArray<NSDictionary *> *windows = CFBridgingRelease(CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
    return window_in_front(windows, job->point) == job->window_id;
}

// Brings one window to the front and waits until it is there. It gives up, and never tries again,
// if a person presses anything meanwhile. It does not bring the old app back.
static int32_t bring_forward(const window_job *job, AXUIElementRef app, AXUIElementRef window, uint64_t deadline) {
    if (is_forward(job, app, deadline)) return DRACUA_MACOS_OK;
    uint64_t touched = locked_human_total();
    set_timeout(app, deadline);
    AXUIElementSetAttributeValue(app, kAXFrontmostAttribute, kCFBooleanTrue);
    set_timeout(window, deadline);
    AXUIElementPerformAction(window, kAXRaiseAction);
    while (now_ms() < deadline) {
        @autoreleasepool {
            if (locked_human_total() != touched) return DRACUA_MACOS_ERR_USER_INTERFERENCE;
            if (is_forward(job, app, deadline)) return DRACUA_MACOS_OK;
        }
        usleep(FRONT_POLL_US);
    }
    return DRACUA_MACOS_ERR_NOT_IN_FRONT;
}

int32_t dracua_macos_focus_window(int32_t pid, uint64_t window_id) {
    if (pid <= 0 || window_id == 0 || window_id > UINT32_MAX) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    window_job job = {.work = bring_forward, .pid = pid, .window_id = window_id, .point = NULL};
    @autoreleasepool {
        shim_init();
        return wait_for_window_job(job);
    }
}

// ---------------------------------------------------------------- letters, digits, and punctuation as keys

#define KEY_NAMES "abcdefghijklmnopqrstuvwxyz0123456789,./;'[]\\-=`"
#define KEY_NAME_COUNT (sizeof KEY_NAMES - 1)
#define NO_KEY 0xFF

typedef struct {
    uint8_t codes[2][KEY_NAME_COUNT]; // without Command, and with it
} key_table;

// Where each letter and digit is on one layout. Some layouts change while Command is down, and
// that is the state a shortcut is read in. The number pad is left out: its keys are different
// keys to an app. A key that starts an accent does not count.
static key_table read_layout(const UCKeyboardLayout *layout, uint32_t keyboard_type) {
    key_table table;
    memset(&table, NO_KEY, sizeof table);
    for (int command = 0; command < 2; command++) {
        for (uint16_t code = 0; code < 0x80; code++) {
            if (code >= kVK_ANSI_KeypadDecimal && code <= kVK_ANSI_Keypad9) continue;
            UniChar text[4];
            UniCharCount length = 0;
            UInt32 dead = 0;
            OSStatus status = UCKeyTranslate(layout, code, kUCKeyActionDown, command ? cmdKey >> 8 : 0, keyboard_type,
                                             0, &dead, 4, &length, text);
            if (status != noErr || dead != 0 || length != 1 || text[0] == 0 || text[0] > 0x7F) continue;
            const char *at = strchr(KEY_NAMES, text[0]);
            if (at && table.codes[command][at - KEY_NAMES] == NO_KEY) {
                table.codes[command][at - KEY_NAMES] = (uint8_t)code;
            }
        }
    }
    return table;
}

static uint32_t key_in_table(const key_table *table, char name, bool command) {
    const char *at = name ? strchr(KEY_NAMES, name) : NULL;
    return at ? table->codes[command][at - KEY_NAMES] : NO_KEY;
}

// The key code for a letter or digit on the layout in use, or NO_KEY. The layout is asked for on
// every call and the table is kept only while it stays the same, because an old table could turn
// one shortcut into another. A process without a run loop may be told of a new layout late, so the
// answer must also match the one macOS stores.
//
// Apple allows these calls on the main thread, or from any one thread at a time in a process that
// is not an app.
static uint32_t key_for_name(char name, bool command) {
    static os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;
    static NSString *known; // guarded by `lock`, like the two below
    static uint32_t known_type;
    static key_table table;
    if (!NSThread.isMainThread && NSApp) return NO_KEY;
    uint32_t code = NO_KEY;
    os_unfair_lock_lock(&lock);
    TISInputSourceRef source = TISCopyCurrentKeyboardLayoutInputSource();
    if (source) {
        NSString *layout = (__bridge NSString *)TISGetInputSourceProperty(source, kTISPropertyInputSourceID);
        CFDataRef data = TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData);
        CFPreferencesAppSynchronize(CFSTR("com.apple.HIToolbox"));
        id stored = CFBridgingRelease(
            CFPreferencesCopyAppValue(CFSTR("AppleCurrentKeyboardLayoutInputSourceID"), CFSTR("com.apple.HIToolbox")));
        bool current = !as_text(stored) || [stored isEqual:layout];
        if (layout && data && current) {
            uint32_t type = LMGetKbdType();
            if (type != known_type || ![known isEqualToString:layout]) {
                table = read_layout((const UCKeyboardLayout *)(const void *)CFDataGetBytePtr(data), type);
                known = [layout copy];
                known_type = type;
            }
            code = key_in_table(&table, name, command);
        }
        CFRelease(source);
    }
    os_unfair_lock_unlock(&lock);
    return code;
}

// ---------------------------------------------------------------- sending events

static void count_presses(CFArrayRef events, uint32_t presses[HUMAN_TYPES]) {
    memset(presses, 0, HUMAN_TYPES * sizeof presses[0]);
    for (CFIndex i = 0; i < CFArrayGetCount(events); i++) {
        CGEventType type = CGEventGetType((CGEventRef)CFArrayGetValueAtIndex(events, i));
        for (size_t k = 0; k < HUMAN_TYPES; k++) presses[k] += type == g_human_types[k];
    }
}

// Events are built in full before the first one is sent, so a failed allocation cannot
// leave a button or key held down.
static void post_all(bool to_front, int32_t pid, CFArrayRef events) {
    post_to_pid_fn post = g_shim.skylight_post ?: g_shim.public_post;
    uint32_t presses[HUMAN_TYPES];
    count_presses(events, presses);
    os_unfair_lock_lock(&g_human.lock);
    read_human_total();
    owe_presses(to_front ? SENT_TO_FRONT : SENT_TO_PROCESS, presses, now_ms());
    os_unfair_lock_unlock(&g_human.lock);
    CFIndex count = CFArrayGetCount(events);
    for (CFIndex i = 0; i < count; i++) {
        if (i > 0) usleep(EVENT_PACE_US);
        CGEventRef event = (CGEventRef)CFArrayGetValueAtIndex(events, i);
        if (to_front) CGEventPost(kCGHIDEventTap, event);
        else post(pid, event);
    }
    locked_human_total();
}

// The source of every event dracua sends. It has its own key state, it marks each event as
// dracua's, and it never makes macOS ignore the person's own input for a moment.
static CGEventSourceRef create_source(void) {
    CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStatePrivate);
    if (!source) return NULL;
    CGEventSourceSetUserData(source, DRACUA_EVENT_USER_DATA);
    CGEventSourceSetLocalEventsSuppressionInterval(source, 0);
    return source;
}

// Turns DRACUA_MACOS_MODIFIER_* into event flags. False for an unknown one.
static bool modifier_flags(uint32_t modifiers, CGEventFlags *flags) {
    static const struct { uint32_t modifier; CGEventFlags flag; } known[] = {
        {DRACUA_MACOS_MODIFIER_COMMAND, kCGEventFlagMaskCommand},
        {DRACUA_MACOS_MODIFIER_SHIFT, kCGEventFlagMaskShift},
        {DRACUA_MACOS_MODIFIER_OPTION, kCGEventFlagMaskAlternate},
        {DRACUA_MACOS_MODIFIER_CONTROL, kCGEventFlagMaskControl},
    };
    *flags = 0;
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (modifiers & known[i].modifier) *flags |= known[i].flag;
        modifiers &= ~known[i].modifier;
    }
    return modifiers == 0;
}

static bool add_event(CFMutableArrayRef events, CGEventRef event, CGEventFlags flags) {
    if (!event) return false;
    CGEventSetIntegerValueField(event, kCGEventSourceUserData, DRACUA_EVENT_USER_DATA);
    CGEventSetFlags(event, flags); // keys the user is holding must not change the meaning
    CFArrayAppendValue(events, event);
    CFRelease(event);
    return true;
}

// Whether a pointer event at a window-local point can go to this window, and where that is on screen.
// Accepts 0 <= local.x <= width and 0 <= local.y <= height, clamping right/bottom edges cleanly
// inside the half-open window bounds so edge clicks hit the window.
static bool window_takes_click(NSDictionary *window, CGPoint local, CGPoint *global) {
    CGRect bounds = window_bounds(window);
    if (bounds.size.width <= 0.0 || bounds.size.height <= 0.0 || !isfinite(local.x) || !isfinite(local.y) ||
        local.x < 0.0 || local.y < 0.0 || local.x > bounds.size.width || local.y > bounds.size.height) {
        return false;
    }
    if (![window[(__bridge NSString *)kCGWindowIsOnscreen] boolValue] ||
        [window[(__bridge NSString *)kCGWindowLayer] intValue] != 0 ||
        [window[(__bridge NSString *)kCGWindowAlpha] doubleValue] <= 0) {
        return false;
    }
    double max_gx = bounds.origin.x + bounds.size.width;
    double max_gy = bounds.origin.y + bounds.size.height;
    double gx = bounds.origin.x + local.x;
    double gy = bounds.origin.y + local.y;
    if (gx >= max_gx) {
        gx = fmax(bounds.origin.x, max_gx - fmin(0.5, bounds.size.width * 0.5));
        if (gx >= max_gx) gx = nextafter(max_gx, bounds.origin.x);
    }
    if (gy >= max_gy) {
        gy = fmax(bounds.origin.y, max_gy - fmin(0.5, bounds.size.height * 0.5));
        if (gy >= max_gy) gy = nextafter(max_gy, bounds.origin.y);
    }
    *global = CGPointMake(gx, gy);
    return true;
}

static void mark_bg_window(CGEventRef event, uint32_t window_id, CGRect bounds, CGPoint global) {
    CGEventSetIntegerValueField(event, kCGMouseEventWindowUnderMousePointer, window_id);
    CGEventSetIntegerValueField(event, kCGMouseEventWindowUnderMousePointerThatCanHandleThisEvent, window_id);
    g_shim.set_window_location(event, CGPointMake(global.x - bounds.origin.x, global.y - bounds.origin.y));
}

static int32_t clamp_scroll_i32(double delta) {
    double rounded = round(delta);
    if (rounded >= (double)INT32_MAX) return INT32_MAX;
    if (rounded <= (double)INT32_MIN) return INT32_MIN;
    return (int32_t)rounded;
}

static int32_t build_click(CGEventSourceRef source, CFMutableArrayRef events, NSDictionary *window, CGPoint local,
                           uint32_t button, uint32_t clicks, CGEventFlags flags, bool to_front) {
    static const CGEventType down[] = {kCGEventLeftMouseDown, kCGEventRightMouseDown, kCGEventOtherMouseDown};
    static const CGEventType up[] = {kCGEventLeftMouseUp, kCGEventRightMouseUp, kCGEventOtherMouseUp};
    if (clicks == 0) clicks = 1;
    if (button > 2 || clicks > 3 || !isfinite(local.x) || !isfinite(local.y) || local.x < 0 || local.y < 0) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    if (!to_front && !g_shim.set_window_location) return DRACUA_MACOS_ERR_BACKGROUND_UNAVAILABLE;

    CGPoint global;
    if (!window_takes_click(window, local, &global)) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    uint32_t window_id = [window[(__bridge NSString *)kCGWindowNumber] unsignedIntValue];
    CGRect bounds = window_bounds(window);

    for (uint32_t click = 1; click <= clicks; click++) {
        for (int release = 0; release < 2; release++) {
            CGEventRef event =
                CGEventCreateMouseEvent(source, release ? up[button] : down[button], global, (CGMouseButton)button);
            if (!event) return DRACUA_MACOS_ERR_INTERNAL;
            CGEventSetIntegerValueField(event, kCGMouseEventClickState, click);
            // macOS itself finds the window for a click that goes to the front.
            if (!to_front) mark_bg_window(event, window_id, bounds, global);
            add_event(events, event, flags);
        }
    }
    return DRACUA_MACOS_OK;
}

static int32_t build_hover(CGEventSourceRef source, CFMutableArrayRef events, NSDictionary *window, CGPoint local,
                           CGEventFlags flags, bool to_front) {
    if (!isfinite(local.x) || !isfinite(local.y) || local.x < 0 || local.y < 0) return DRACUA_MACOS_ERR_INVALID_ARG;
    if (!to_front && !g_shim.set_window_location) return DRACUA_MACOS_ERR_BACKGROUND_UNAVAILABLE;

    CGPoint global;
    if (!window_takes_click(window, local, &global)) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    uint32_t window_id = [window[(__bridge NSString *)kCGWindowNumber] unsignedIntValue];
    CGRect bounds = window_bounds(window);

    CGEventRef event = CGEventCreateMouseEvent(source, kCGEventMouseMoved, global, kCGMouseButtonLeft);
    if (!event) return DRACUA_MACOS_ERR_INTERNAL;
    if (!to_front) mark_bg_window(event, window_id, bounds, global);
    add_event(events, event, flags);
    return DRACUA_MACOS_OK;
}

static int32_t build_scroll(CGEventSourceRef source, CFMutableArrayRef events, NSDictionary *window, CGPoint local,
                            CGPoint delta, CGEventFlags flags, bool to_front) {
    if (!isfinite(local.x) || !isfinite(local.y) || local.x < 0 || local.y < 0 || !isfinite(delta.x) ||
        !isfinite(delta.y)) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    if (!to_front && !g_shim.set_window_location) return DRACUA_MACOS_ERR_BACKGROUND_UNAVAILABLE;

    CGPoint global;
    if (!window_takes_click(window, local, &global)) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    uint32_t window_id = [window[(__bridge NSString *)kCGWindowNumber] unsignedIntValue];
    CGRect bounds = window_bounds(window);

    // Contract convention matches browser DevTools mouseWheel: positive delta_x scrolls right and
    // positive delta_y scrolls down. CoreGraphics scroll wheel deltas use the opposite sign.
    int32_t dy = clamp_scroll_i32(-delta.y);
    int32_t dx = clamp_scroll_i32(-delta.x);
    CGEventRef event = CGEventCreateScrollWheelEvent2(source, kCGScrollEventUnitPixel, 2, dy, dx, 0);
    if (!event) return DRACUA_MACOS_ERR_INTERNAL;
    CGEventSetLocation(event, global);
    if (!to_front) mark_bg_window(event, window_id, bounds, global);
    add_event(events, event, flags);
    return DRACUA_MACOS_OK;
}

static int32_t build_drag(CGEventSourceRef source, CFMutableArrayRef events, NSDictionary *window, CGPoint start,
                          CGPoint end, uint32_t button, CGEventFlags flags, bool to_front) {
    static const CGEventType down[] = {kCGEventLeftMouseDown, kCGEventRightMouseDown, kCGEventOtherMouseDown};
    static const CGEventType dragged[] = {kCGEventLeftMouseDragged, kCGEventRightMouseDragged,
                                          kCGEventOtherMouseDragged};
    static const CGEventType up[] = {kCGEventLeftMouseUp, kCGEventRightMouseUp, kCGEventOtherMouseUp};
    if (button > 2 || !isfinite(start.x) || !isfinite(start.y) || start.x < 0 || start.y < 0 || !isfinite(end.x) ||
        !isfinite(end.y) || end.x < 0 || end.y < 0) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    if (!to_front && !g_shim.set_window_location) return DRACUA_MACOS_ERR_BACKGROUND_UNAVAILABLE;

    CGPoint start_g, end_g;
    if (!window_takes_click(window, start, &start_g) || !window_takes_click(window, end, &end_g)) {
        return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    }
    uint32_t window_id = [window[(__bridge NSString *)kCGWindowNumber] unsignedIntValue];
    CGRect bounds = window_bounds(window);

    CGEventRef press = CGEventCreateMouseEvent(source, down[button], start_g, (CGMouseButton)button);
    if (!press) return DRACUA_MACOS_ERR_INTERNAL;
    CGEventSetIntegerValueField(press, kCGMouseEventClickState, 1);
    if (!to_front) mark_bg_window(press, window_id, bounds, start_g);
    add_event(events, press, flags);

    for (int step = 1; step <= DRAG_STEPS; step++) {
        double t = (double)step / (double)DRAG_STEPS;
        CGPoint p = CGPointMake(start_g.x + (end_g.x - start_g.x) * t, start_g.y + (end_g.y - start_g.y) * t);
        CGEventRef move = CGEventCreateMouseEvent(source, dragged[button], p, (CGMouseButton)button);
        if (!move) return DRACUA_MACOS_ERR_INTERNAL;
        if (!to_front) mark_bg_window(move, window_id, bounds, p);
        add_event(events, move, flags);
    }

    CGEventRef release = CGEventCreateMouseEvent(source, up[button], end_g, (CGMouseButton)button);
    if (!release) return DRACUA_MACOS_ERR_INTERNAL;
    CGEventSetIntegerValueField(release, kCGMouseEventClickState, 1);
    if (!to_front) mark_bg_window(release, window_id, bounds, end_g);
    add_event(events, release, flags);
    return DRACUA_MACOS_OK;
}

static int32_t build_text(CGEventSourceRef source, CFMutableArrayRef events, NSString *text) {
    if (!text.length) return DRACUA_MACOS_ERR_INVALID_ARG;
    // One keyboard event carries at most 20 UTF-16 units. Never split a surrogate pair.
    for (NSUInteger start = 0; start < text.length;) {
        unichar units[20];
        NSUInteger count = MIN((NSUInteger)20, text.length - start);
        [text getCharacters:units range:NSMakeRange(start, count)];
        if (count > 1 && start + count < text.length && CFStringIsSurrogateHighCharacter(units[count - 1])) count--;
        for (int release = 0; release < 2; release++) {
            CGEventRef event = CGEventCreateKeyboardEvent(source, 0, !release);
            if (!event) return DRACUA_MACOS_ERR_INTERNAL;
            CGEventKeyboardSetUnicodeString(event, count, units);
            add_event(events, event, 0);
        }
        start += count;
    }
    return DRACUA_MACOS_OK;
}

static int32_t build_keys(CGEventSourceRef source, CFMutableArrayRef events, uint32_t key, uint32_t presses,
                          CGEventFlags flags) {
    if (key > 0x7F || presses > 100) return DRACUA_MACOS_ERR_INVALID_ARG;
    for (uint32_t i = 0; i < (presses ? presses : 1); i++) {
        if (!add_event(events, CGEventCreateKeyboardEvent(source, (CGKeyCode)key, true), flags) ||
            !add_event(events, CGEventCreateKeyboardEvent(source, (CGKeyCode)key, false), flags)) {
            return DRACUA_MACOS_ERR_INTERNAL;
        }
    }
    return DRACUA_MACOS_OK;
}

static int32_t build_named_key(CGEventSourceRef source, CFMutableArrayRef events, NSString *name, uint32_t presses,
                               CGEventFlags flags) {
    unichar c = name.length == 1 ? [name characterAtIndex:0] : 0;
    if (c == 0 || c > 0x7F || !strchr(KEY_NAMES, c)) return DRACUA_MACOS_ERR_INVALID_ARG;
    uint32_t code = key_for_name((char)c, (flags & kCGEventFlagMaskCommand) != 0);
    if (code == NO_KEY) return DRACUA_MACOS_ERR_UNSUPPORTED;
    return build_keys(source, events, code, presses, flags);
}

// One request to send input, as both calls take it.
typedef struct {
    int32_t pid;
    uint64_t window_id;
    uint32_t kind;
    CGPoint local;
    CGPoint extra;
    uint32_t button;
    uint32_t count;
    uint32_t modifiers;
    const uint8_t *text;
    size_t text_len;
} input_request;

static bool is_pointer_kind(uint32_t kind) {
    return kind == DRACUA_MACOS_EVENT_MOUSE_CLICK || kind == DRACUA_MACOS_EVENT_MOUSE_HOVER ||
           kind == DRACUA_MACOS_EVENT_MOUSE_SCROLL || kind == DRACUA_MACOS_EVENT_MOUSE_DRAG;
}

static int32_t build_events(const input_request *r, bool to_front, CGEventFlags flags, NSString *text,
                            NSDictionary *window, CFMutableArrayRef events) {
    CGEventSourceRef source = create_source();
    if (!source) return DRACUA_MACOS_ERR_INTERNAL;
    int32_t status;
    switch (r->kind) {
        case DRACUA_MACOS_EVENT_MOUSE_CLICK:
            status = build_click(source, events, window, r->local, r->button, r->count, flags, to_front);
            break;
        case DRACUA_MACOS_EVENT_MOUSE_HOVER:
            status = build_hover(source, events, window, r->local, flags, to_front);
            break;
        case DRACUA_MACOS_EVENT_MOUSE_SCROLL:
            status = build_scroll(source, events, window, r->local, r->extra, flags, to_front);
            break;
        case DRACUA_MACOS_EVENT_MOUSE_DRAG:
            status = build_drag(source, events, window, r->local, r->extra, r->button, flags, to_front);
            break;
        case DRACUA_MACOS_EVENT_TEXT_UNICODE: status = build_text(source, events, text); break;
        case DRACUA_MACOS_EVENT_KEY_NAME: status = build_named_key(source, events, text, r->count, flags); break;
        default: status = build_keys(source, events, r->button, r->count, flags); break;
    }
    CFRelease(source);
    return status;
}

// Makes the window the one that real input reaches, and checks that it is still where it was.
static int32_t prepare_front(const input_request *r, NSDictionary *window) {
    CGPoint global = CGPointZero;
    CGPoint end_global = CGPointZero;
    bool pointer = is_pointer_kind(r->kind);
    if (pointer && !window_takes_click(window, r->local, &global)) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    if (r->kind == DRACUA_MACOS_EVENT_MOUSE_DRAG && !window_takes_click(window, r->extra, &end_global)) {
        return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
    }
    int32_t status = wait_for_window_job((window_job){
        .work = bring_forward, .pid = r->pid, .window_id = r->window_id, .point = pointer ? &global : NULL});
    if (status != DRACUA_MACOS_OK) return status;
    NSDictionary *now = window_of(r->pid, r->window_id);
    return now && CGRectEqualToRect(window_bounds(now), window_bounds(window)) ? DRACUA_MACOS_OK
                                                                               : DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
}

static int32_t send_input(const input_request *r, bool to_front) {
    CGEventFlags flags;
    bool takes_text = r->kind == DRACUA_MACOS_EVENT_TEXT_UNICODE || r->kind == DRACUA_MACOS_EVENT_KEY_NAME;
    if (!process_exists(r->pid) || r->window_id == 0 || !modifier_flags(r->modifiers, &flags) ||
        r->kind < DRACUA_MACOS_EVENT_MOUSE_CLICK || r->kind > DRACUA_MACOS_EVENT_MOUSE_DRAG ||
        takes_text != (r->text_len > 0)) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    // Text says exactly what to type, so a modifier could only change its meaning.
    if (r->kind == DRACUA_MACOS_EVENT_TEXT_UNICODE && r->modifiers != 0) return DRACUA_MACOS_ERR_INVALID_ARG;
    @autoreleasepool {
        shim_init();
        if (!to_front && !g_shim.skylight_post && !g_shim.public_post) return DRACUA_MACOS_ERR_BACKGROUND_UNAVAILABLE;
        if (!CGPreflightPostEventAccess()) return DRACUA_MACOS_ERR_PERMISSION_MISSING;
        NSString *text = text_from(r->text, r->text_len);
        if (!text) return DRACUA_MACOS_ERR_INVALID_ARG;
        NSDictionary *window = window_of(r->pid, r->window_id);
        if (!window) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;
        CFMutableArrayRef events = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
        int32_t status = build_events(r, to_front, flags, text, window, events);
        // The focus is taken last, so a request that cannot be sent never takes it.
        if (status == DRACUA_MACOS_OK && to_front) status = prepare_front(r, window);
        if (status == DRACUA_MACOS_OK) post_all(to_front, r->pid, events);
        CFRelease(events);
        return status;
    }
}

int32_t dracua_macos_bg_event(int32_t pid, uint64_t window_id, uint32_t kind, double local_x, double local_y,
                              double extra_x, double extra_y, uint32_t button, uint32_t click_count, uint32_t modifiers,
                              const uint8_t *text_utf8, size_t text_len) {
    input_request request = {pid,       window_id, kind,      CGPointMake(local_x, local_y),
                             CGPointMake(extra_x, extra_y),   button,
                             click_count, modifiers, text_utf8, text_len};
    return send_input(&request, false);
}

int32_t dracua_macos_fg_event(int32_t pid, uint64_t window_id, uint32_t kind, double local_x, double local_y,
                              double extra_x, double extra_y, uint32_t button, uint32_t click_count, uint32_t modifiers,
                              const uint8_t *text_utf8, size_t text_len) {
    input_request request = {pid,       window_id, kind,      CGPointMake(local_x, local_y),
                             CGPointMake(extra_x, extra_y),   button,
                             click_count, modifiers, text_utf8, text_len};
    return send_input(&request, true);
}

// ---------------------------------------------------------------- capture

// Bounded LRU + TTL cache of single-window SCContentFilter objects. Zero persistent SCStream and
// zero capture indicator; guarded by `lock` so lookups, stores, and invalidations stay race-free
// across capture_queue and ScreenCaptureKit callbacks.
typedef struct {
    CGWindowID window_id;
    int32_t pid;
    CFTypeRef filter; // retained SCContentFilter* (or plain NSObject* in Tier 1 unit tests)
    CGRect bounds;
    uint64_t cached_at_ms;
    uint64_t used_seq; // 0 for an empty slot
} capture_filter_entry;

static struct {
    os_unfair_lock lock;
    capture_filter_entry entries[CAPTURE_FILTER_CACHE_CAP];
    uint64_t clock;
} g_filter_cache = {.lock = OS_UNFAIR_LOCK_INIT};

static int32_t window_owner_pid(NSDictionary *window) {
    return window ? [window[(__bridge NSString *)kCGWindowOwnerPID] intValue] : 0;
}

static void filter_cache_clear_entry_locked(capture_filter_entry *e) {
    if (e->filter) CFRelease(e->filter);
    memset(e, 0, sizeof *e);
}

static void filter_cache_invalidate(CGWindowID window_id) {
    if (window_id == 0) return;
    os_unfair_lock_lock(&g_filter_cache.lock);
    for (size_t i = 0; i < CAPTURE_FILTER_CACHE_CAP; i++) {
        capture_filter_entry *e = &g_filter_cache.entries[i];
        if (e->used_seq && e->window_id == window_id) {
            filter_cache_clear_entry_locked(e);
            break;
        }
    }
    os_unfair_lock_unlock(&g_filter_cache.lock);
}

static id filter_cache_lookup(CGWindowID window_id, int32_t live_pid, CGRect live_bounds, uint64_t now) {
    if (window_id == 0) return nil;
    id hit = nil;
    os_unfair_lock_lock(&g_filter_cache.lock);
    for (size_t i = 0; i < CAPTURE_FILTER_CACHE_CAP; i++) {
        capture_filter_entry *e = &g_filter_cache.entries[i];
        if (!e->used_seq || e->window_id != window_id) continue;
        bool expired = now < e->cached_at_ms || (now - e->cached_at_ms) >= CAPTURE_FILTER_TTL_MS;
        bool owner_changed = live_pid <= 0 || e->pid != live_pid;
        bool moved_or_resized = !CGRectEqualToRect(e->bounds, live_bounds);
        if (expired || owner_changed || moved_or_resized) {
            filter_cache_clear_entry_locked(e);
        } else {
            e->used_seq = ++g_filter_cache.clock;
            hit = (__bridge id)e->filter;
        }
        break;
    }
    os_unfair_lock_unlock(&g_filter_cache.lock);
    return hit;
}

static void filter_cache_store(CGWindowID window_id, int32_t pid, id filter, CGRect bounds, uint64_t now) {
    if (window_id == 0 || pid <= 0 || !filter) return;
    os_unfair_lock_lock(&g_filter_cache.lock);
    capture_filter_entry *slot = &g_filter_cache.entries[0];
    for (size_t i = 0; i < CAPTURE_FILTER_CACHE_CAP; i++) {
        capture_filter_entry *e = &g_filter_cache.entries[i];
        if (e->used_seq && e->window_id == window_id) {
            slot = e;
            break;
        }
        if (e->used_seq < slot->used_seq) slot = e;
    }
    filter_cache_clear_entry_locked(slot);
    slot->window_id = window_id;
    slot->pid = pid;
    slot->filter = CFBridgingRetain(filter);
    slot->bounds = bounds;
    slot->cached_at_ms = now;
    slot->used_seq = ++g_filter_cache.clock;
    os_unfair_lock_unlock(&g_filter_cache.lock);
}

static bool should_retry_cached_capture(bool *used_cached_filter) {
    if (!used_cached_filter || !*used_cached_filter) return false;
    *used_cached_filter = false;
    return true;
}

// One capture. The caller, the deadline timer, and each live completion block hold a
// reference, so an answer that arrives after the deadline still finds valid memory. Only the
// caller's thread writes to the caller's buffers.
typedef struct {
    _Atomic int refs;
    _Atomic int settled;
    dispatch_semaphore_t done;
    CGWindowID window_id;
    uint32_t max_edge;
    uint32_t quality;
    bool want_image;
    bool used_cached_filter;
    bool tried_on_screen_only;
    bool has_live_bounds;
    int32_t live_pid;
    CGRect live_bounds;
    CGRect frame_bounds;
    // Written once by whoever settles, before `done` is signaled.
    int32_t status;
    dracua_macos_capture_meta_t meta;
    CFDataRef jpeg;
    CGImageRef image;
} capture_request;

static void release_request(void *context) {
    capture_request *request = context;
    if (atomic_fetch_sub(&request->refs, 1) != 1) return;
    if (request->jpeg) CFRelease(request->jpeg);
    if (request->image) CGImageRelease(request->image);
    request->done = nil; // ARC does not clean up inside malloc memory
    free(request);
}

static void settle(capture_request *request, int32_t status, const dracua_macos_capture_meta_t *meta, CFDataRef jpeg) {
    if (atomic_exchange(&request->settled, 1)) return;
    request->status = status;
    if (meta) request->meta = *meta;
    if (jpeg) request->jpeg = CFRetain(jpeg);
    dispatch_semaphore_signal(request->done);
}

static void settle_image(capture_request *request, CGImageRef image) {
    if (atomic_exchange(&request->settled, 1)) return;
    request->status = DRACUA_MACOS_OK;
    request->image = CGImageRetain(image);
    dispatch_semaphore_signal(request->done);
}

#if __has_feature(ptrauth_calls)
#error "completion_block needs signed pointers on arm64e"
#endif

// A completion block written out by hand in the documented Apple block layout. A block
// literal would add external symbols to the object file; see the top of this file.
typedef struct {
    unsigned long reserved;
    unsigned long size;
    void (*copy)(void *to, const void *from);
    void (*dispose)(const void *block);
    const char *signature;
} completion_descriptor;

typedef struct {
    void *isa;
    int flags;
    int reserved;
    void (*invoke)(void);
    const completion_descriptor *descriptor;
    capture_request *request;
} completion_block;

enum { BLOCK_WITH_COPY_DISPOSE = 1 << 25, BLOCK_WITH_SIGNATURE = 1 << 30 };

static void completion_copy(void *to, const void *from) {
    ((completion_block *)to)->request = ((const completion_block *)from)->request;
    atomic_fetch_add(&((completion_block *)to)->request->refs, 1);
}

static void completion_dispose(const void *block) { release_request(((const completion_block *)block)->request); }

// The result lives on the caller's stack and owns nothing. The framework copies it.
static completion_block make_completion(capture_request *request, void (*invoke)(void),
                                        const completion_descriptor *descriptor) {
    completion_block block = {_NSConcreteStackBlock, BLOCK_WITH_COPY_DISPOSE | BLOCK_WITH_SIGNATURE, 0, invoke,
                              descriptor, request};
    return block;
}

static int32_t no_answer_status(void) {
    CGDirectDisplayID ids[MAX_DISPLAYS];
    uint32_t count = 0;
    if (CGGetOnlineDisplayList(MAX_DISPLAYS, ids, &count) != kCGErrorSuccess) return DRACUA_MACOS_ERR_CAPTURE_TIMEOUT;
    for (uint32_t i = 0; i < count; i++) {
        if (!CGDisplayIsAsleep(ids[i])) return DRACUA_MACOS_ERR_CAPTURE_TIMEOUT;
    }
    return DRACUA_MACOS_ERR_DISPLAY_ASLEEP;
}

static int32_t capture_error(NSError *error) {
    if (!error) return no_answer_status();
    if ([error.domain isEqualToString:SCStreamErrorDomain]) {
        if (error.code == SCStreamErrorUserDeclined) return DRACUA_MACOS_ERR_DIRECT_CAPTURE_CONSENT;
        if (error.code == SCStreamErrorMissingEntitlements) return DRACUA_MACOS_ERR_PERMISSION_MISSING;
    }
    return DRACUA_MACOS_ERR_CAPTURE_UNAVAILABLE;
}

static CFDataRef encode_jpeg(CGImageRef image, uint32_t quality) {
    CFMutableDataRef data = CFDataCreateMutable(NULL, 0);
    if (!data) return NULL;
    CGImageDestinationRef destination =
        CGImageDestinationCreateWithData(data, (__bridge CFStringRef)UTTypeJPEG.identifier, 1, NULL);
    bool ok = false;
    if (destination) {
        NSDictionary *options = @{(__bridge NSString *)kCGImageDestinationLossyCompressionQuality : @(quality / 100.0)};
        CGImageDestinationAddImage(destination, image, (__bridge CFDictionaryRef)options);
        ok = CGImageDestinationFinalize(destination);
        CFRelease(destination);
    }
    if (ok) return data;
    CFRelease(data);
    return NULL;
}

static void start_fresh_shareable_content(capture_request *request, bool on_screen_only);

static void retry_capture_fresh(void *context) {
    capture_request *request = context;
    @autoreleasepool {
        filter_cache_invalidate(request->window_id);
        if (!atomic_load(&request->settled)) {
            start_fresh_shareable_content(request, true);
        }
    }
    release_request(request);
}

// The filter's size in points travels in `meta` as pixel_to_logical until the image arrives.
static void image_ready(completion_block *block, CGImageRef image, NSError *error) {
    capture_request *request = block->request;
    if (atomic_load(&request->settled)) return;
    @autoreleasepool {
        if (!image) {
            if (should_retry_cached_capture(&request->used_cached_filter)) {
                atomic_fetch_add(&request->refs, 1);
                dispatch_async_f(g_shim.capture_queue, request, retry_capture_fresh);
                return;
            }
            settle(request, capture_error(error), NULL, NULL);
            return;
        }
        size_t width = CGImageGetWidth(image), height = CGImageGetHeight(image);
        if (request->want_image) {
            if (!width || !height) settle(request, DRACUA_MACOS_ERR_CAPTURE_UNAVAILABLE, NULL, NULL);
            else settle_image(request, image);
            return;
        }
        // Written before SCScreenshotManager was invoked for this capture attempt.
        dracua_macos_capture_meta_t meta = request->meta;
        CFDataRef jpeg = width && height ? encode_jpeg(image, request->quality) : NULL;
        if (!jpeg) {
            settle(request, DRACUA_MACOS_ERR_CAPTURE_UNAVAILABLE, NULL, NULL);
            return;
        }
        meta.width = clamp_u32(width);
        meta.height = clamp_u32(height);
        meta.pixel_to_logical_x /= (double)width;
        meta.pixel_to_logical_y /= (double)height;
        meta.bytes_written = clamp_u32((uint64_t)CFDataGetLength(jpeg));
        settle(request, DRACUA_MACOS_OK, &meta, jpeg);
        CFRelease(jpeg);
    }
}

static const completion_descriptor g_image_descriptor = {
    0, sizeof(completion_block), completion_copy, completion_dispose, "v24@?0^{CGImage=}8@\"NSError\"16"};

static void capture_with_filter(capture_request *request, SCContentFilter *filter) {
    CGSize points = filter.contentRect.size;
    double scale = filter.pointPixelScale > 0 ? filter.pointPixelScale : 1.0;
    double full_width = round(points.width * scale), full_height = round(points.height * scale);
    if (!(full_width >= 1) || !(full_height >= 1)) {
        if (should_retry_cached_capture(&request->used_cached_filter)) {
            atomic_fetch_add(&request->refs, 1);
            dispatch_async_f(g_shim.capture_queue, request, retry_capture_fresh);
            return;
        }
        settle(request, DRACUA_MACOS_ERR_CAPTURE_UNAVAILABLE, NULL, NULL);
        return;
    }
    double shrink = fmin(1.0, request->max_edge / fmax(full_width, full_height));

    SCStreamConfiguration *config = [[SCStreamConfiguration alloc] init];
    config.width = (size_t)fmax(1, round(full_width * shrink));
    config.height = (size_t)fmax(1, round(full_height * shrink));
    config.scalesToFit = YES;
    config.showsCursor = NO;
    config.pixelFormat = kCVPixelFormatType_32BGRA;
    config.colorSpaceName = kCGColorSpaceSRGB;
    config.ignoreShadowsSingleWindow = YES;
    if (@available(macOS 14.2, *)) config.includeChildWindows = NO;
    if (@available(macOS 15.0, *)) config.captureDynamicRange = SCCaptureDynamicRangeSDR;

    request->frame_bounds = request->has_live_bounds ? request->live_bounds : filter.contentRect;
    request->meta.original_width = (uint32_t)full_width;
    request->meta.original_height = (uint32_t)full_height;
    request->meta.pixel_to_logical_x = points.width;
    request->meta.pixel_to_logical_y = points.height;
    completion_block next = make_completion(request, (void (*)(void))image_ready, &g_image_descriptor);
    [SCScreenshotManager captureImageWithFilter:filter
                                  configuration:config
                              completionHandler:(__bridge void (^)(CGImageRef, NSError *))(void *)&next];
}

static void content_ready(completion_block *block, SCShareableContent *content, NSError *error) {
    capture_request *request = block->request;
    if (atomic_load(&request->settled)) return;
    @autoreleasepool {
        if (!content) {
            settle(request, capture_error(error), NULL, NULL);
            return;
        }
        SCWindow *target = nil;
        for (SCWindow *window in content.windows) {
            if (window.windowID == request->window_id) {
                target = window;
                break;
            }
        }
        if (!target) {
            if (request->tried_on_screen_only) {
                start_fresh_shareable_content(request, false);
                return;
            }
            settle(request, DRACUA_MACOS_ERR_WINDOW_NOT_FOUND, NULL, NULL);
            return;
        }
        SCContentFilter *filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:target];
        NSDictionary *live_win = window_by_id(request->window_id);
        if (live_win) {
            filter_cache_store(request->window_id, window_owner_pid(live_win), filter, window_bounds(live_win),
                               now_ms());
        } else if (request->has_live_bounds && request->live_pid > 0) {
            filter_cache_store(request->window_id, request->live_pid, filter, request->live_bounds, now_ms());
        }
        capture_with_filter(request, filter);
    }
}

static const completion_descriptor g_content_descriptor = {
    0, sizeof(completion_block), completion_copy, completion_dispose,
    "v24@?0@\"SCShareableContent\"8@\"NSError\"16"};

static void start_fresh_shareable_content(capture_request *request, bool on_screen_only) {
    request->tried_on_screen_only = on_screen_only;
    completion_block block = make_completion(request, (void (*)(void))content_ready, &g_content_descriptor);
    [SCShareableContent
        getShareableContentExcludingDesktopWindows:YES
                               onScreenWindowsOnly:on_screen_only ? YES : NO
                                 completionHandler:(__bridge void (^)(SCShareableContent *, NSError *))(void *)&block];
}

static void start_capture(void *context) {
    capture_request *request = context;
    @autoreleasepool {
        if (!atomic_load(&request->settled)) {
            NSDictionary *live_win = window_by_id(request->window_id);
            if (live_win) {
                request->live_pid = window_owner_pid(live_win);
                request->live_bounds = window_bounds(live_win);
                request->has_live_bounds = true;
                SCContentFilter *cached =
                    filter_cache_lookup(request->window_id, request->live_pid, request->live_bounds, now_ms());
                if (cached) {
                    request->used_cached_filter = true;
                    capture_with_filter(request, cached);
                    release_request(request);
                    return;
                }
            } else {
                filter_cache_invalidate(request->window_id);
            }
            start_fresh_shareable_content(request, true);
        }
    }
    release_request(request);
}

static void capture_deadline(void *context) {
    settle(context, no_answer_status(), NULL, NULL);
    release_request(context);
}

static int32_t capture_window_internal(uint64_t window_id, uint32_t max_edge, uint32_t quality, uint32_t timeout_ms,
                                       bool want_image, dracua_macos_capture_meta_t *out_meta, CFDataRef *out_jpeg,
                                       CGImageRef *out_image, CGRect *out_frame) {
    shim_init();
    // Without this permission the content request below would raise a prompt.
    if (!CGPreflightScreenCaptureAccess()) return DRACUA_MACOS_ERR_PERMISSION_MISSING;
    // Connects a plain command-line process to the window server, which filters need.
    (void)CGMainDisplayID();

    capture_request *request = calloc(1, sizeof *request);
    if (!request) return DRACUA_MACOS_ERR_INTERNAL;
    atomic_init(&request->refs, 3); // this thread, start_capture, and capture_deadline
    atomic_init(&request->settled, 0);
    request->done = dispatch_semaphore_create(0);
    request->window_id = (CGWindowID)window_id;
    request->max_edge = max_edge ? max_edge : 1280;
    request->quality = quality ? quality : 80;
    request->want_image = want_image;

    // The timer has its own queue, so a stuck start_capture cannot hold it back.
    dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, (int64_t)timeout_ms * (int64_t)NSEC_PER_MSEC),
                     g_shim.deadline_queue, request, capture_deadline);
    dispatch_async_f(g_shim.capture_queue, request, start_capture);
    dispatch_semaphore_wait(request->done, DISPATCH_TIME_FOREVER);

    int32_t status = request->status;
    if (status == DRACUA_MACOS_OK) {
        if (out_meta) *out_meta = request->meta;
        if (out_jpeg && request->jpeg) *out_jpeg = CFRetain(request->jpeg);
        if (out_image && request->image) *out_image = CGImageRetain(request->image);
        if (out_frame) *out_frame = request->frame_bounds;
    }
    release_request(request);
    return status;
}

int32_t dracua_macos_capture_window_jpeg(uint64_t window_id, uint32_t max_edge, uint32_t quality, uint32_t timeout_ms,
                                         dracua_macos_capture_meta_t *meta, uint8_t *jpeg_buf, size_t jpeg_cap) {
    if (!meta) return DRACUA_MACOS_ERR_INVALID_ARG;
    memset(meta, 0, sizeof *meta);
    if ((!jpeg_buf && jpeg_cap > 0) || window_id == 0 || window_id > UINT32_MAX || quality > 100 || timeout_ms == 0 ||
        timeout_ms > 60000) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        CFDataRef jpeg = NULL;
        int32_t status =
            capture_window_internal(window_id, max_edge, quality, timeout_ms, false, meta, &jpeg, NULL, NULL);
        if (status == DRACUA_MACOS_OK) {
            status = copy_out((__bridge NSData *)jpeg, jpeg_buf, jpeg_cap);
        }
        if (jpeg) CFRelease(jpeg);
        return status;
    }
}

// ---------------------------------------------------------------- vision OCR

static bool ocr_vision_box_to_logical(CGRect norm_box, CGRect win_frame, CGRect *out_rect) {
    if (!out_rect) return false;
    if (!isfinite(norm_box.origin.x) || !isfinite(norm_box.origin.y) || !isfinite(norm_box.size.width) ||
        !isfinite(norm_box.size.height)) {
        return false;
    }
    if (!isfinite(win_frame.origin.x) || !isfinite(win_frame.origin.y) || !isfinite(win_frame.size.width) ||
        !isfinite(win_frame.size.height)) {
        return false;
    }
    if (win_frame.size.width <= 0.0 || win_frame.size.height <= 0.0) return false;
    if (norm_box.size.width <= 0.0 || norm_box.size.height <= 0.0) return false;
    double nx = fmin(fmax(norm_box.origin.x, 0.0), 1.0);
    double ny = fmin(fmax(norm_box.origin.y, 0.0), 1.0);
    double nw = fmin(fmax(norm_box.size.width, 0.0), 1.0 - nx);
    double nh = fmin(fmax(norm_box.size.height, 0.0), 1.0 - ny);
    if (nw <= 0.0 || nh <= 0.0) return false;
    out_rect->origin.x = win_frame.origin.x + nx * win_frame.size.width;
    out_rect->origin.y = win_frame.origin.y + (1.0 - (ny + nh)) * win_frame.size.height;
    out_rect->size.width = nw * win_frame.size.width;
    out_rect->size.height = nh * win_frame.size.height;
    return true;
}

static bool ocr_append_box_json(NSMutableData *out, bool *first, NSString *text, CGRect rect, double confidence,
                                size_t max_bytes) {
    if (!out || !first || !text || text.length == 0 || max_bytes < 2) return false;
    NSMutableData *entry = [NSMutableData dataWithCapacity:160];
    if (!*first) put(entry, ",");
    put(entry, "{\"text\":");
    put_string(entry, text, TEXT_CAP_BYTES);
    put(entry, ",");
    put_rect(entry, rect);
    put(entry, ",");
    put_double(entry, "confidence", isfinite(confidence) ? fmin(fmax(confidence, 0.0), 1.0) : 0.0);
    put(entry, "}");
    if (out.length + entry.length + 1 > max_bytes) return false;
    [out appendData:entry];
    *first = false;
    return true;
}

static uint32_t ocr_clamp_boxes(uint32_t max_boxes) {
    if (max_boxes == 0) return OCR_DEFAULT_MAX_BOXES;
    return max_boxes > OCR_MAX_BOXES_CAP ? OCR_MAX_BOXES_CAP : max_boxes;
}

static BOOL (*g_ocr_perform_hook)(VNImageRequestHandler *, VNRecognizeTextRequest *, NSError **) = NULL;
static _Atomic int g_ocr_in_flight = 0;

static VNRecognizeTextRequest *ocr_make_request(void) {
    VNRecognizeTextRequest *req = [[VNRecognizeTextRequest alloc] init];
    req.recognitionLevel = VNRequestTextRecognitionLevelFast;
    req.usesLanguageCorrection = NO;
    return req;
}

static int32_t ocr_recognize_image_json(CGImageRef image, VNRecognizeTextRequest *req, CGRect win_frame,
                                        uint32_t max_boxes, uint64_t deadline_ms,
                                        NSMutableData *__strong *out_json) {
    if (!out_json) return DRACUA_MACOS_ERR_INVALID_ARG;
    *out_json = nil;
    if (!image || !req || win_frame.size.width <= 0.0 || win_frame.size.height <= 0.0) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    NSMutableData *result = nil;
    int32_t status = DRACUA_MACOS_OK;
    @autoreleasepool {
        VNImageRequestHandler *handler = [[VNImageRequestHandler alloc] initWithCGImage:image options:@{}];
        NSError *err = nil;
        BOOL ok = g_ocr_perform_hook ? g_ocr_perform_hook(handler, req, &err)
                                     : [handler performRequests:@[ req ] error:&err];
        if (!ok) {
            status = DRACUA_MACOS_ERR_CAPTURE_UNAVAILABLE;
        } else {
            uint32_t cap_boxes = ocr_clamp_boxes(max_boxes);
            NSMutableData *out = [NSMutableData dataWithCapacity:4096];
            put(out, "[");
            bool first = true;
            uint32_t emitted = 0;
            for (VNRecognizedTextObservation *obs in req.results) {
                if (emitted >= cap_boxes) break;
                if (deadline_ms > 0 && now_ms() >= deadline_ms) break;
                VNRecognizedText *top = [obs topCandidates:1].firstObject;
                if (!top) continue;
                NSString *trimmed =
                    [top.string stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
                if (trimmed.length == 0) continue;
                CGRect logical = CGRectZero;
                if (!ocr_vision_box_to_logical(obs.boundingBox, win_frame, &logical)) continue;
                if (!ocr_append_box_json(out, &first, trimmed, logical, (double)top.confidence, OCR_MAX_JSON_BYTES))
                    break;
                emitted++;
            }
            put(out, "]");
            result = out;
        }
    }
    if (status == DRACUA_MACOS_OK) {
        *out_json = result;
    }
    return status;
}

typedef struct {
    _Atomic int refs;
    _Atomic int settled;
    dispatch_semaphore_t done;
    VNRecognizeTextRequest *req;
    CGImageRef image;
    CGRect win_frame;
    uint32_t max_boxes;
    uint64_t deadline_ms;
    int32_t status;
    CFDataRef json;
} ocr_job;

static void release_ocr_job(ocr_job *job) {
    if (atomic_fetch_sub(&job->refs, 1) != 1) return;
    if (job->image) CGImageRelease(job->image);
    if (job->json) CFRelease(job->json);
    job->req = nil;
    job->done = nil;
    free(job);
}

static void run_ocr_job(void *context) {
    ocr_job *job = context;
    bool won = false;
    dispatch_semaphore_t done = job->done;
    @autoreleasepool {
        NSMutableData *out = nil;
        int32_t status =
            ocr_recognize_image_json(job->image, job->req, job->win_frame, job->max_boxes, job->deadline_ms, &out);
        won = !atomic_exchange(&job->settled, 1);
        if (won) {
            job->status = status;
            if (status == DRACUA_MACOS_OK && out) job->json = (CFDataRef)CFBridgingRetain(out);
        }
    }
    release_ocr_job(job);
    atomic_store(&g_ocr_in_flight, 0);
    if (won) dispatch_semaphore_signal(done);
}

int32_t dracua_macos_ocr_window(uint64_t window_id, uint32_t max_edge, uint32_t max_boxes, uint32_t timeout_ms,
                                uint8_t *json_buf, size_t json_cap, uint64_t *bytes_written) {
    if (!bytes_written) return DRACUA_MACOS_ERR_INVALID_ARG;
    *bytes_written = 0;
    if ((!json_buf && json_cap > 0) || window_id == 0 || window_id > UINT32_MAX || timeout_ms == 0 ||
        timeout_ms > 60000) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    if (atomic_exchange(&g_ocr_in_flight, 1) != 0) {
        return DRACUA_MACOS_ERR_CAPTURE_TIMEOUT;
    }
    @autoreleasepool {
        uint64_t deadline = now_ms() + timeout_ms;
        CGImageRef image = NULL;
        CGRect win_frame = CGRectZero;
        int32_t status =
            capture_window_internal(window_id, max_edge, 80, timeout_ms, true, NULL, NULL, &image, &win_frame);
        if (status != DRACUA_MACOS_OK) {
            if (image) CGImageRelease(image);
            atomic_store(&g_ocr_in_flight, 0);
            return status;
        }
        uint64_t cur = now_ms();
        if (cur >= deadline) {
            CGImageRelease(image);
            atomic_store(&g_ocr_in_flight, 0);
            return DRACUA_MACOS_ERR_CAPTURE_TIMEOUT;
        }
        VNRecognizeTextRequest *req = ocr_make_request();
        ocr_job *job = calloc(1, sizeof *job);
        if (!job || !req) {
            CGImageRelease(image);
            if (job) free(job);
            atomic_store(&g_ocr_in_flight, 0);
            return DRACUA_MACOS_ERR_INTERNAL;
        }
        atomic_init(&job->refs, 2); // this thread and run_ocr_job
        atomic_init(&job->settled, 0);
        job->done = dispatch_semaphore_create(0);
        job->req = req;
        job->image = image; // takes ownership
        job->win_frame = win_frame;
        job->max_boxes = max_boxes;
        job->deadline_ms = deadline;
        dispatch_async_f(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), job, run_ocr_job);
        uint64_t rem_ms = deadline - cur;
        if (dispatch_semaphore_wait(job->done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)rem_ms * (int64_t)NSEC_PER_MSEC)) !=
            0) {
            if (!atomic_exchange(&job->settled, 1)) {
                [job->req cancel];
                release_ocr_job(job);
                return DRACUA_MACOS_ERR_CAPTURE_TIMEOUT;
            }
            dispatch_semaphore_wait(job->done, DISPATCH_TIME_FOREVER);
        }
        status = job->status;
        if (status == DRACUA_MACOS_OK && job->json) {
            NSData *data = (__bridge NSData *)job->json;
            *bytes_written = (uint64_t)data.length;
            status = copy_out(data, json_buf, json_cap);
        }
        release_ocr_job(job);
        return status;
    }
}
