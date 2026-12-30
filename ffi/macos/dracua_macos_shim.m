// dracua macOS shim. Every OS type stays inside this file; see dracua_macos_abi.h.
//
// This file uses no block literals and defines no classes. Clang gives both of them external
// symbols, and row G2 allows only dracua_macos_* names. Queues use the function-pointer
// ("_f") dispatch calls, and the two ScreenCaptureKit completion handlers use
// completion_block below.
#import "dracua_macos_abi.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <Security/Security.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <Block.h>
#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <xlocale.h>

#define AX_TIMEOUT_SECONDS 0.25f
#define TEXT_CAP_BYTES 512
#define MAX_DISPLAYS 64
#define SNAPSHOT_SLOTS 8
#define UNRESPONSIVE_LIMIT 3

// ---------------------------------------------------------------- shared state

typedef void (*post_to_pid_fn)(pid_t, CGEventRef);
typedef void (*set_window_location_fn)(CGEventRef, CGPoint);
typedef CGPoint (*get_window_location_fn)(CGEventRef);

static struct {
    post_to_pid_fn skylight_post;
    post_to_pid_fn public_post;
    set_window_location_fn set_window_location; // set only if the round trip below passed
    CFStringRef ax_target_option;               // macOS 27.3 and later
    CFStringRef ax_target_all_apps;             // macOS 27.3 and later
    dispatch_queue_t ax_queue;
    dispatch_queue_t capture_queue;
    dispatch_queue_t deadline_queue;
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
            NSNumber *pid = window[(__bridge NSString *)kCGWindowOwnerPID] ?: @0;
            NSString *bundle = bundles[pid];
            if (!bundle) {
                bundle = [NSRunningApplication runningApplicationWithProcessIdentifier:pid.intValue].bundleIdentifier ?: @"";
                bundles[pid] = bundle;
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
        put(out, "]");
        *bytes_written = out.length;
        return copy_out(out, json_buf, json_cap);
    }
}

int32_t dracua_macos_frontmost_pid(int32_t *out_pid) {
    if (!out_pid) return DRACUA_MACOS_ERR_INVALID_ARG;
    *out_pid = 0;
    @autoreleasepool {
        if (NSThread.isMainThread) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);
        NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
        if (!front || front.processIdentifier <= 0) return DRACUA_MACOS_ERR_INTERNAL;
        *out_pid = front.processIdentifier;
        return DRACUA_MACOS_OK;
    }
}

// The live description of one window, or nil if it is gone or belongs to another process.
static NSDictionary *window_of(int32_t pid, uint64_t window_id) {
    if (window_id == 0 || window_id > UINT32_MAX) return nil;
    NSArray<NSDictionary *> *found = CFBridgingRelease(
        CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, (CGWindowID)window_id));
    for (NSDictionary *window in found) {
        if ([window[(__bridge NSString *)kCGWindowNumber] unsignedIntValue] == window_id &&
            [window[(__bridge NSString *)kCGWindowOwnerPID] intValue] == pid) {
            return window;
        }
    }
    return nil;
}

// ---------------------------------------------------------------- accessibility

// Used only on ax_queue. Each slot keeps the elements of the newest snapshot of one target.
static struct snapshot_slot {
    int32_t pid;
    uint64_t window_id;
    uint64_t used; // 0 for an empty slot
    CFArrayRef elements;
} g_slots[SNAPSHOT_SLOTS];
static uint64_t g_slot_clock;

static struct snapshot_slot *find_slot(int32_t pid, uint64_t window_id) {
    for (int i = 0; i < SNAPSHOT_SLOTS; i++) {
        if (g_slots[i].used && g_slots[i].pid == pid && g_slots[i].window_id == window_id) return &g_slots[i];
    }
    return NULL;
}

static void drop_slot(struct snapshot_slot *slot) {
    if (!slot) return;
    if (slot->elements) CFRelease(slot->elements);
    memset(slot, 0, sizeof *slot);
}

static void remember(int32_t pid, uint64_t window_id, NSArray *elements) {
    struct snapshot_slot *slot = find_slot(pid, window_id);
    if (!slot) {
        slot = &g_slots[0];
        for (int i = 1; i < SNAPSHOT_SLOTS; i++) {
            if (g_slots[i].used < slot->used) slot = &g_slots[i];
        }
    }
    drop_slot(slot);
    slot->pid = pid;
    slot->window_id = window_id;
    slot->used = ++g_slot_clock;
    slot->elements = CFBridgingRetain(elements);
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
    if (!process_exists(pid)) return DRACUA_MACOS_ERR_INVALID_ARG;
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

// Accessibility windows carry no public window number. Match by frame, then by title, and
// refuse a tie: acting on the wrong window is worse than not acting.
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

    NSArray *names = @[
        (__bridge NSString *)kAXPositionAttribute, (__bridge NSString *)kAXSizeAttribute,
        (__bridge NSString *)kAXTitleAttribute
    ];
    NSMutableArray *same_frame = [NSMutableArray array], *same_title = [NSMutableArray array];
    for (id window in (NSArray *)windows) {
        if (!is_type(window, AXUIElementGetTypeID())) continue;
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
        @"AXMenuItem", @"AXButton", @"AXImage", @"AXWebArea", @"AXTabGroup",
    };
    for (size_t i = 0; i < sizeof none / sizeof none[0]; i++) {
        if ([role isEqualToString:none[i]]) return false;
    }
    return true;
}

// Reads a value as text. Long editable text is asked for by range, so the app never sends
// a whole document. Password fields must not reach this function.
static NSString *read_value(AXUIElementRef element, int64_t characters, bool *cut) {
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

enum {
    ATTR_ROLE, ATTR_SUBROLE, ATTR_TITLE, ATTR_DESCRIPTION, ATTR_IDENTIFIER, ATTR_ENABLED, ATTR_FOCUSED,
    ATTR_SELECTED, ATTR_POSITION, ATTR_SIZE, ATTR_CHARACTERS, ATTR_CHILDREN
};

// One waiting element, stored as [element, parent index, depth, lazy]. A lazy element is a
// menu item: asking a closed one for children makes the app build the menu, and can hang.
static int32_t walk(const dracua_macos_ax_req_t *req, dracua_macos_ax_stats_t *stats, NSMutableData *out,
                    uint64_t started) {
    uint64_t deadline = started + req->time_budget_ms;
    drop_slot(find_slot(req->pid, req->window_id));
    int32_t status = ax_preflight(req->pid);
    if (status != DRACUA_MACOS_OK) return status;

    id app = CFBridgingRelease(AXUIElementCreateApplication(req->pid));
    if (!app) return DRACUA_MACOS_ERR_INTERNAL;
    id root = app;
    if (req->window_id != 0) {
        root = nil;
        status = find_ax_window((__bridge AXUIElementRef)app, req->pid, req->window_id, deadline, &root);
        if (status != DRACUA_MACOS_OK) return status;
    }

    NSArray *eager_names = @[
        (__bridge NSString *)kAXRoleAttribute, (__bridge NSString *)kAXSubroleAttribute,
        (__bridge NSString *)kAXTitleAttribute, (__bridge NSString *)kAXDescriptionAttribute,
        (__bridge NSString *)kAXIdentifierAttribute, (__bridge NSString *)kAXEnabledAttribute,
        (__bridge NSString *)kAXFocusedAttribute, (__bridge NSString *)kAXSelectedAttribute,
        (__bridge NSString *)kAXPositionAttribute, (__bridge NSString *)kAXSizeAttribute,
        (__bridge NSString *)kAXNumberOfCharactersAttribute, (__bridge NSString *)kAXChildrenAttribute
    ];
    NSArray *lazy_names = [eager_names subarrayWithRange:NSMakeRange(0, ATTR_CHILDREN)];

    NSMutableArray<NSArray *> *queue = [NSMutableArray arrayWithObject:@[ root, @-1, @0, @NO ]];
    NSMutableSet *seen = [NSMutableSet setWithObject:root];
    NSMutableArray *elements = [NSMutableArray array];
    NSUInteger head = 0;
    uint32_t reason = DRACUA_MACOS_TRUNCATED_NONE, skipped = 0;
    int silent = 0;

    put(out, "[");
    while (head < queue.count) {
        if (stats->nodes_visited >= req->node_budget) reason = DRACUA_MACOS_TRUNCATED_NODES;
        else if (now_ms() >= deadline) reason = DRACUA_MACOS_TRUNCATED_TIME;
        else if (silent >= UNRESPONSIVE_LIMIT) reason = DRACUA_MACOS_TRUNCATED_UNRESPONSIVE;
        if (reason == DRACUA_MACOS_TRUNCATED_NODES || reason == DRACUA_MACOS_TRUNCATED_TIME ||
            reason == DRACUA_MACOS_TRUNCATED_UNRESPONSIVE) {
            break;
        }
        @autoreleasepool {
            NSArray *entry = queue[head++];
            id node = entry[0];
            AXUIElementRef element = (__bridge AXUIElementRef)node;
            uint32_t depth = [entry[2] unsignedIntValue];
            bool lazy = [entry[3] boolValue];
            stats->nodes_visited++;

            NSArray *v = nil;
            set_timeout(element, deadline);
            AXError error = read_attributes(element, lazy ? lazy_names : eager_names, &v);
            if (error != kAXErrorSuccess) {
                if (depth == 0) return ax_status(error);
                // An element that vanished mid-walk is normal. Silence is not.
                if (error == kAXErrorCannotComplete) {
                    silent++;
                    skipped++;
                }
                continue;
            }
            silent = 0;

            NSString *role = as_text(v[ATTR_ROLE]) ?: @"AXUnknown";
            NSString *subrole = as_text(v[ATTR_SUBROLE]);
            bool secure = [subrole isEqualToString:(__bridge NSString *)kAXSecureTextFieldSubrole] ||
                          [role isEqualToString:(__bridge NSString *)kAXSecureTextFieldSubrole];
            NSUInteger index = elements.count;
            [elements addObject:node];

            put(out, index ? ",{" : "{");
            put_int(out, "index", (int64_t)index);
            put(out, ",");
            if ([entry[1] intValue] < 0) put(out, "\"parent\":null");
            else put_int(out, "parent", [entry[1] intValue]);
            put(out, ",");
            put_int(out, "depth", depth);
            put_text(out, "role", role);
            if (subrole.length) put_text(out, "subrole", subrole);
            NSString *text = as_text(v[ATTR_TITLE]);
            if (text.length) put_text(out, "title", text);
            text = as_text(v[ATTR_DESCRIPTION]);
            if (text.length) put_text(out, "description", text);
            text = as_text(v[ATTR_IDENTIFIER]);
            if (text.length) put_text(out, "identifier", text);

            static const struct { int attribute; const char *key; } flags[] = {
                {ATTR_ENABLED, "enabled"}, {ATTR_FOCUSED, "focused"}, {ATTR_SELECTED, "selected"},
            };
            bool selected = false;
            for (size_t i = 0; i < sizeof flags / sizeof flags[0]; i++) {
                bool on = false;
                if (!as_bool(v[(NSUInteger)flags[i].attribute], &on)) continue;
                put(out, ",");
                put_bool(out, flags[i].key, on);
                if (flags[i].attribute == ATTR_SELECTED) selected = on;
            }
            CGRect frame;
            if (as_rect(v[ATTR_POSITION], v[ATTR_SIZE], &frame)) {
                put(out, ",");
                put_rect(out, frame);
            }

            if (secure) {
                put(out, ",\"value\":\"[redacted]\",\"value_redacted\":true");
            } else if (role_has_value(role)) {
                id count = v[ATTR_CHARACTERS];
                bool cut = false;
                set_timeout(element, deadline);
                NSString *value =
                    read_value(element, is_type(count, CFNumberGetTypeID()) ? [count longLongValue] : 0, &cut);
                if (value && put_text(out, "value", value)) cut = true;
                if (cut) put(out, ",\"value_truncated\":true");
            }

            if (![role isEqualToString:(__bridge NSString *)kAXStaticTextRole]) {
                CFArrayRef raw_actions = NULL;
                set_timeout(element, deadline);
                AXUIElementCopyActionNames(element, &raw_actions);
                NSArray *actions = raw_actions ? CFBridgingRelease(raw_actions) : nil;
                bool first = true;
                for (id action in actions) {
                    NSString *name = as_text(action);
                    if (!name.length) continue;
                    put(out, first ? ",\"actions\":[" : ",");
                    put_string(out, name, TEXT_CAP_BYTES);
                    first = false;
                }
                if (!first) put(out, "]");
            }
            put(out, "}");

            id children = lazy ? nil : v[ATTR_CHILDREN];
            if (lazy && selected) {
                CFTypeRef raw_children = NULL;
                set_timeout(element, deadline);
                AXUIElementCopyAttributeValue(element, kAXChildrenAttribute, &raw_children);
                children = raw_children ? CFBridgingRelease(raw_children) : nil;
            }
            if (!is_type(children, CFArrayGetTypeID())) continue;
            // Roles are known only after a read, so a menu's items are marked by their parent.
            bool lazy_children = [role isEqualToString:(__bridge NSString *)kAXMenuBarRole] ||
                                 [role isEqualToString:(__bridge NSString *)kAXMenuRole];
            for (id child in (NSArray *)children) {
                if (!is_type(child, AXUIElementGetTypeID()) || [seen containsObject:child]) continue;
                [seen addObject:child];
                if (depth >= req->depth_budget) {
                    skipped++;
                    reason = DRACUA_MACOS_TRUNCATED_DEPTH;
                } else {
                    [queue addObject:@[ child, @(index), @(depth + 1), @(lazy_children) ]];
                }
            }
        }
    }
    put(out, "]");
    // Elements that never answered make the tree partial even if the walk went on.
    if (reason == DRACUA_MACOS_TRUNCATED_NONE && skipped > 0) reason = DRACUA_MACOS_TRUNCATED_UNRESPONSIVE;
    stats->nodes_pending = clamp_u32(skipped + (queue.count - head));
    stats->truncation_reason = reason;
    stats->truncated = reason != DRACUA_MACOS_TRUNCATED_NONE;
    remember(req->pid, req->window_id, elements);
    return DRACUA_MACOS_OK;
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
    uint32_t index;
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
    struct snapshot_slot *slot = find_slot(job->pid, job->window_id);
    if (!slot || job->index >= (uint64_t)CFArrayGetCount(slot->elements)) return DRACUA_MACOS_ERR_INVALID_ARG;
    if (job->window_id != 0 && !window_of(job->pid, job->window_id)) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;

    AXUIElementRef element = (AXUIElementRef)CFArrayGetValueAtIndex(slot->elements, (CFIndex)job->index);
    AXUIElementSetMessagingTimeout(element, AX_TIMEOUT_SECONDS);
    if (![job->action isEqualToString:@"set_value"]) {
        job->error = AXUIElementPerformAction(element, (__bridge CFStringRef)job->action);
        return ax_status(job->error);
    }

    CFTypeRef raw_role = NULL;
    job->error = AXUIElementCopyAttributeValue(element, kAXRoleAttribute, &raw_role);
    NSString *role = as_text(raw_role ? CFBridgingRelease(raw_role) : nil);
    if (job->error != kAXErrorSuccess) return ax_status(job->error);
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
                                const uint8_t *value_utf8, size_t value_len, uint32_t target_index,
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
        perform_job job = {pid, window_id, action, value, target_index, kAXErrorSuccess, DRACUA_MACOS_ERR_INTERNAL,
                           done};
        dispatch_async_f(g_shim.ax_queue, &job, run_perform);
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        *out_ax_error = job.error;
        return job.status;
    }
}

// ---------------------------------------------------------------- background events

// Events are built in full before the first one is sent, so a failed allocation cannot
// leave a button or key held down.
static int32_t post_all(int32_t pid, CFArrayRef events) {
    post_to_pid_fn post = g_shim.skylight_post ?: g_shim.public_post;
    if (!post) return DRACUA_MACOS_ERR_BACKGROUND_UNAVAILABLE;
    for (CFIndex i = 0; i < CFArrayGetCount(events); i++) post(pid, (CGEventRef)CFArrayGetValueAtIndex(events, i));
    return DRACUA_MACOS_OK;
}

static bool add_event(CFMutableArrayRef events, CGEventRef event) {
    if (!event) return false;
    CGEventSetFlags(event, 0); // keys the user is holding must not change the meaning
    CFArrayAppendValue(events, event);
    CFRelease(event);
    return true;
}

static int32_t build_click(CGEventSourceRef source, CFMutableArrayRef events, int32_t pid, CGPoint local,
                           uint32_t button, uint32_t clicks) {
    static const CGEventType down[] = {kCGEventLeftMouseDown, kCGEventRightMouseDown, kCGEventOtherMouseDown};
    static const CGEventType up[] = {kCGEventLeftMouseUp, kCGEventRightMouseUp, kCGEventOtherMouseUp};
    if (clicks == 0) clicks = 1;
    if (button > 2 || clicks > 3 || !isfinite(local.x) || !isfinite(local.y) || local.x < 0 || local.y < 0) {
        return DRACUA_MACOS_ERR_INVALID_ARG;
    }
    if (!g_shim.set_window_location) return DRACUA_MACOS_ERR_BACKGROUND_UNAVAILABLE;

    NSArray<NSDictionary *> *windows = CFBridgingRelease(CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
    uint32_t window_id = 0, matches = 0;
    CGPoint global = CGPointZero;
    for (NSDictionary *window in windows) {
        if ([window[(__bridge NSString *)kCGWindowOwnerPID] intValue] != pid ||
            [window[(__bridge NSString *)kCGWindowLayer] intValue] != 0 ||
            [window[(__bridge NSString *)kCGWindowAlpha] doubleValue] <= 0) {
            continue;
        }
        CGRect bounds = window_bounds(window);
        if (local.x >= bounds.size.width || local.y >= bounds.size.height) continue;
        matches++;
        window_id = [window[(__bridge NSString *)kCGWindowNumber] unsignedIntValue];
        global = CGPointMake(bounds.origin.x + local.x, bounds.origin.y + local.y);
    }
    if (matches != 1) return DRACUA_MACOS_ERR_WINDOW_NOT_FOUND;

    for (uint32_t click = 1; click <= clicks; click++) {
        for (int release = 0; release < 2; release++) {
            CGEventRef event =
                CGEventCreateMouseEvent(source, release ? up[button] : down[button], global, (CGMouseButton)button);
            if (!event) return DRACUA_MACOS_ERR_INTERNAL;
            CGEventSetIntegerValueField(event, kCGMouseEventClickState, click);
            CGEventSetIntegerValueField(event, kCGMouseEventWindowUnderMousePointer, window_id);
            CGEventSetIntegerValueField(event, kCGMouseEventWindowUnderMousePointerThatCanHandleThisEvent, window_id);
            g_shim.set_window_location(event, local);
            add_event(events, event);
        }
    }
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
            add_event(events, event);
        }
        start += count;
    }
    return DRACUA_MACOS_OK;
}

static int32_t build_keys(CGEventSourceRef source, CFMutableArrayRef events, uint32_t key, uint32_t presses) {
    if (key > 0x7F || presses > 100) return DRACUA_MACOS_ERR_INVALID_ARG;
    for (uint32_t i = 0; i < (presses ? presses : 1); i++) {
        if (!add_event(events, CGEventCreateKeyboardEvent(source, (CGKeyCode)key, true)) ||
            !add_event(events, CGEventCreateKeyboardEvent(source, (CGKeyCode)key, false))) {
            return DRACUA_MACOS_ERR_INTERNAL;
        }
    }
    return DRACUA_MACOS_OK;
}

int32_t dracua_macos_bg_event(int32_t pid, uint32_t kind, double local_x, double local_y, uint32_t button,
                              uint32_t click_count, const uint8_t *text_utf8, size_t text_len) {
    if (!process_exists(pid)) return DRACUA_MACOS_ERR_INVALID_ARG;
    if (kind < DRACUA_MACOS_EVENT_MOUSE_CLICK || kind > DRACUA_MACOS_EVENT_KEY_CODE) return DRACUA_MACOS_ERR_INVALID_ARG;
    if (kind != DRACUA_MACOS_EVENT_TEXT_UNICODE && text_len > 0) return DRACUA_MACOS_ERR_INVALID_ARG;
    @autoreleasepool {
        shim_init();
        if (!g_shim.skylight_post && !g_shim.public_post) return DRACUA_MACOS_ERR_BACKGROUND_UNAVAILABLE;
        if (!CGPreflightPostEventAccess()) return DRACUA_MACOS_ERR_PERMISSION_MISSING;
        NSString *text = text_from(text_utf8, text_len);
        if (!text) return DRACUA_MACOS_ERR_INVALID_ARG;
        CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStatePrivate);
        if (!source) return DRACUA_MACOS_ERR_INTERNAL;
        CFMutableArrayRef events = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
        int32_t status;
        if (kind == DRACUA_MACOS_EVENT_MOUSE_CLICK) {
            status = build_click(source, events, pid, CGPointMake(local_x, local_y), button, click_count);
        } else if (kind == DRACUA_MACOS_EVENT_TEXT_UNICODE) {
            status = build_text(source, events, text);
        } else {
            status = build_keys(source, events, button, click_count);
        }
        if (status == DRACUA_MACOS_OK) status = post_all(pid, events);
        CFRelease(events);
        CFRelease(source);
        return status;
    }
}

// ---------------------------------------------------------------- capture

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
    // Written once by whoever settles, before `done` is signaled.
    int32_t status;
    dracua_macos_capture_meta_t meta;
    CFDataRef jpeg;
} capture_request;

static void release_request(void *context) {
    capture_request *request = context;
    if (atomic_fetch_sub(&request->refs, 1) != 1) return;
    if (request->jpeg) CFRelease(request->jpeg);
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

// The filter's size in points travels in `meta` as pixel_to_logical until the image arrives.
static void image_ready(completion_block *block, CGImageRef image, NSError *error) {
    capture_request *request = block->request;
    if (atomic_load(&request->settled)) return;
    @autoreleasepool {
        if (!image) {
            settle(request, capture_error(error), NULL, NULL);
            return;
        }
        // Written on capture's first callback, which finished before this one was requested.
        dracua_macos_capture_meta_t meta = request->meta;
        size_t width = CGImageGetWidth(image), height = CGImageGetHeight(image);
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
            if (window.windowID == request->window_id) target = window;
        }
        if (!target) {
            settle(request, DRACUA_MACOS_ERR_WINDOW_NOT_FOUND, NULL, NULL);
            return;
        }
        SCContentFilter *filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:target];
        CGSize points = filter.contentRect.size;
        double scale = filter.pointPixelScale > 0 ? filter.pointPixelScale : 1.0;
        double full_width = round(points.width * scale), full_height = round(points.height * scale);
        if (!(full_width >= 1) || !(full_height >= 1)) {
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

        request->meta.original_width = (uint32_t)full_width;
        request->meta.original_height = (uint32_t)full_height;
        request->meta.pixel_to_logical_x = points.width;
        request->meta.pixel_to_logical_y = points.height;
        completion_block next = make_completion(request, (void (*)(void))image_ready, &g_image_descriptor);
        [SCScreenshotManager captureImageWithFilter:filter
                                      configuration:config
                                  completionHandler:(__bridge void (^)(CGImageRef, NSError *))(void *)&next];
    }
}

static const completion_descriptor g_content_descriptor = {
    0, sizeof(completion_block), completion_copy, completion_dispose,
    "v24@?0@\"SCShareableContent\"8@\"NSError\"16"};

static void start_capture(void *context) {
    capture_request *request = context;
    @autoreleasepool {
        if (!atomic_load(&request->settled)) {
            completion_block block = make_completion(request, (void (*)(void))content_ready, &g_content_descriptor);
            [SCShareableContent
                getShareableContentExcludingDesktopWindows:YES
                                       onScreenWindowsOnly:NO
                                         completionHandler:(__bridge void (^)(SCShareableContent *, NSError *))(void *)&block];
        }
    }
    release_request(request);
}

static void capture_deadline(void *context) {
    settle(context, no_answer_status(), NULL, NULL);
    release_request(context);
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

        // The timer has its own queue, so a stuck start_capture cannot hold it back.
        dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, (int64_t)timeout_ms * (int64_t)NSEC_PER_MSEC),
                         g_shim.deadline_queue, request, capture_deadline);
        dispatch_async_f(g_shim.capture_queue, request, start_capture);
        dispatch_semaphore_wait(request->done, DISPATCH_TIME_FOREVER);

        int32_t status = request->status;
        if (status == DRACUA_MACOS_OK) {
            *meta = request->meta;
            status = copy_out((__bridge NSData *)request->jpeg, jpeg_buf, jpeg_cap);
        }
        release_request(request);
        return status;
    }
}
