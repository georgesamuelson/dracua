// Tier 1 tests for the inside of the macOS shim. Row G2 builds and runs this file with the address
// and undefined-behavior sanitizers. It is not part of the package: package.blood does not list it.
//
// It includes the shim, so it can reach functions that are private to that file. The elements are
// plain objects, and the counters, times, and window lists are made up. Events are built and never
// sent. Nothing here reads an app, needs a permission, or changes the desktop.
#include "dracua_macos_shim.m"

#include <stdio.h>

static int g_checks, g_failures;

#define CHECK(condition)                                                                 \
    do {                                                                                 \
        g_checks++;                                                                      \
        if (!(condition)) {                                                              \
            g_failures++;                                                                \
            printf("FAIL %s:%d %s: %s\n", __FILE_NAME__, __LINE__, __func__, #condition); \
        }                                                                                \
    } while (0)

// ---------------------------------------------------------------- element ids

static void forget_everything(void) {
    for (int i = 0; i < SNAPSHOT_SLOTS; i++) drop_slot(&g_slots[i]);
    g_slot_clock = 0;
    g_epoch = 0;
}

// Pretends to read a window that holds these buttons. Returns their ids after the root's.
static NSArray<NSNumber *> *read_buttons(struct snapshot_slot *slot, id root, NSArray *buttons,
                                         NSArray<NSString *> *titles) {
    NSMutableArray *elements = [NSMutableArray arrayWithObject:root];
    NSMutableData *rows = [NSMutableData data], *json = [NSMutableData data];
    put(json, "[{");
    element_row row = {element_label(true, @"AXWindow", nil, nil, @"Untitled"), -1, json.length};
    [rows appendBytes:&row length:sizeof row];
    put(json, "\"role\":\"AXWindow\"}");
    for (NSUInteger i = 0; i < buttons.count; i++) {
        [elements addObject:buttons[i]];
        put(json, ",{");
        row = (element_row){element_label(false, @"AXButton", nil, nil, titles[i]), 0, json.length};
        [rows appendBytes:&row length:sizeof row];
        put(json, "\"role\":\"AXButton\"");
        put_text(json, "title", titles[i]);
        put(json, "}");
    }
    put(json, "]");
    name_elements(slot, elements, rows, json);

    NSArray<NSDictionary *> *read = [NSJSONSerialization JSONObjectWithData:json options:0 error:NULL];
    CHECK(read.count == elements.count);
    NSMutableArray *ids = [NSMutableArray array];
    for (NSDictionary *element in read) [ids addObject:element[@"element_id"]];
    return ids;
}

static NSArray *new_objects(NSUInteger count) {
    NSMutableArray *objects = [NSMutableArray array];
    for (NSUInteger i = 0; i < count; i++) [objects addObject:[NSObject new]];
    return objects;
}

static NSArray *same_titles(NSString *title, NSUInteger count) {
    NSMutableArray *titles = [NSMutableArray array];
    for (NSUInteger i = 0; i < count; i++) [titles addObject:title];
    return titles;
}

static void labels_follow_what_names_an_element(void) {
    uint64_t save = element_label(false, @"AXButton", nil, nil, @"Save");
    CHECK(save == element_label(false, @"AXButton", nil, nil, [NSMutableString stringWithString:@"Save"]));
    CHECK(save != element_label(false, @"AXButton", nil, nil, @"Send"));
    CHECK(save != element_label(false, @"AXButton", @"AXCloseButton", nil, @"Save"));
    // An identifier wins over the title, and is never mistaken for one.
    CHECK(element_label(false, @"AXButton", nil, @"ok", @"Save") == element_label(false, @"AXButton", nil, @"ok", @"Send"));
    CHECK(element_label(false, @"AXButton", nil, @"Save", nil) != save);
    // Typing can change a window's title, so the root does not use it.
    CHECK(element_label(true, @"AXWindow", nil, nil, @"A") == element_label(true, @"AXWindow", nil, nil, @"B"));
    CHECK(element_key(1, save) != element_key(2, save));
}

static void ids_stay_with_their_element(void) {
    forget_everything();
    struct snapshot_slot *slot = open_slot(1, 10);
    id root = [NSObject new];
    NSArray *b = new_objects(3);
    NSArray *first = read_buttons(slot, root, @[ b[0], b[1] ], @[ @"Save", @"Delete" ]);
    NSArray *second = read_buttons(slot, root, @[ b[2], b[0], b[1] ], @[ @"New", @"Save", @"Delete" ]);
    CHECK([first[0] isEqual:second[0]] && [first[1] isEqual:second[2]] && [first[2] isEqual:second[3]]);
    CHECK(![first containsObject:second[1]]);
    for (NSNumber *n in second) CHECK(n.unsignedLongLongValue > 0 && n.unsignedLongLongValue <= ELEMENT_ID_MASK);

    element_mark mark;
    uint64_t delete_id = [second[3] unsignedLongLongValue];
    CHECK(find_element(slot, delete_id, &mark) == (__bridge AXUIElementRef)b[1] && mark.id == delete_id);
    CHECK(find_element(slot, 0, &mark) == NULL);
    slot->ready = false; // a newer read began and did not finish
    CHECK(find_element(slot, delete_id, &mark) == NULL);

    // The same history gives the same ids, so a fingerprint does not depend on memory addresses.
    forget_everything();
    NSArray *again = read_buttons(open_slot(1, 10), [NSObject new], new_objects(2), @[ @"Save", @"Delete" ]);
    CHECK([again isEqual:first]);
}

static void twins_get_their_own_numbers(void) {
    forget_everything();
    struct snapshot_slot *slot = open_slot(1, 10);
    id root = [NSObject new];
    NSArray *b = new_objects(4);
    NSArray *first = read_buttons(slot, root, [b subarrayWithRange:NSMakeRange(0, 3)], same_titles(@"Row", 3));
    CHECK([NSSet setWithArray:first].count == 4);
    // The first twin leaves, and a new one arrives in the last place. It takes over nobody's id.
    NSArray *second = read_buttons(slot, root, @[ b[1], b[2] ], same_titles(@"Row", 2));
    NSArray *third = read_buttons(slot, root, @[ b[1], b[2], b[3] ], same_titles(@"Row", 3));
    CHECK([second[1] isEqual:first[2]] && [second[2] isEqual:first[3]]);
    CHECK([third[1] isEqual:first[2]] && [third[2] isEqual:first[3]]);
    CHECK(![first containsObject:third[3]]);
}

static void swapped_twins_are_a_change(void) {
    forget_everything();
    struct snapshot_slot *slot = open_slot(1, 10);
    id root = [NSObject new];
    NSArray *b = new_objects(2);
    NSArray *first = read_buttons(slot, root, b, same_titles(@"Row", 2));
    // The JSON is the same, but the two elements traded places. Each keeps its id.
    NSArray *swapped = read_buttons(slot, root, @[ b[1], b[0] ], same_titles(@"Row", 2));
    CHECK([swapped[1] isEqual:first[2]] && [swapped[2] isEqual:first[1]]);
    // All of them were built again and nothing else differs, so the ids stay in place.
    NSArray *rebuilt = read_buttons(slot, [NSObject new], new_objects(2), same_titles(@"Row", 2));
    CHECK([rebuilt isEqual:swapped]);
    // Rebuilt with one visible change: no new element takes over an id.
    NSArray *changed = read_buttons(slot, root, new_objects(2), @[ @"Row", @"Other" ]);
    CHECK(![rebuilt containsObject:changed[1]] && ![rebuilt containsObject:changed[2]]);
}

static void compacting_keeps_live_ids_and_retires_old_ones(void) {
    forget_everything();
    struct snapshot_slot *slot = open_slot(1, 10);
    id root = [NSObject new];
    NSArray *many = new_objects(KNOWN_ELEMENTS_LIMIT - 1); // with the root, exactly the limit
    NSArray *first = read_buttons(slot, root, many, same_titles(@"Row", many.count));
    CHECK(CFDictionaryGetCount(slot->known) == KNOWN_ELEMENTS_LIMIT);
    CHECK(slot->floor == 0);

    id kept = many[5], added = [NSObject new];
    NSArray *second = read_buttons(slot, root, @[ kept, added ], same_titles(@"Row", 2));
    CHECK(CFDictionaryGetCount(slot->known) == 3); // one over the limit, so the rest were forgotten
    CHECK(slot->floor == slot->peak && slot->floor > 0);
    CHECK([second[0] isEqual:first[0]] && [second[1] isEqual:first[6]]);

    NSMutableSet *used = [NSMutableSet setWithArray:first];
    CHECK(used.count == first.count && ![used containsObject:second[2]]);
    [used addObjectsFromArray:second];
    // A forgotten element that comes back is a new one, and no old id is given out again.
    NSArray *third = read_buttons(slot, root, @[ kept, added, many[6] ], same_titles(@"Row", 3));
    CHECK([third[1] isEqual:second[1]] && [third[2] isEqual:second[2]]);
    CHECK(![used containsObject:third[3]]);
}

static void a_lost_slot_never_repeats_its_ids(void) {
    forget_everything();
    id root = [NSObject new], button = [NSObject new];
    NSArray *first = read_buttons(open_slot(1, 10), root, @[ button ], @[ @"Save" ]);
    for (uint64_t i = 1; i < SNAPSHOT_SLOTS; i++) open_slot(1, 10 + i);
    CHECK(g_epoch == 0 && find_slot(1, 10) != NULL); // every slot is in use, and none was lost
    open_slot(2, 10);
    CHECK(g_epoch == 1 && find_slot(1, 10) == NULL && find_slot(1, 11) != NULL);
    NSArray *second = read_buttons(open_slot(1, 10), root, @[ button ], @[ @"Save" ]);
    CHECK(g_epoch == 2);
    CHECK(![first containsObject:second[0]] && ![first containsObject:second[1]]);
}

// ---------------------------------------------------------------- a person's input

static void forget_presses(void) {
    memset(g_human.raw, 0, sizeof g_human.raw);
    memset(g_human.slots, 0, sizeof g_human.slots);
    memset(g_human.own, 0, sizeof g_human.own);
    g_human.total = g_human.clock = 0;
}

static uint64_t total_at(uint32_t keys, uint32_t clicks, uint64_t now) {
    return human_total((uint32_t[HUMAN_TYPES]){keys, clicks, 0, 0}, now);
}

static void owe(int way, uint32_t keys, uint32_t clicks, uint64_t now) {
    owe_presses(way, (uint32_t[HUMAN_TYPES]){keys, clicks, 0, 0}, now);
}

static void counters_may_wrap_around(void) {
    forget_presses();
    uint64_t before = total_at(UINT32_MAX - 1, 7, 0);
    CHECK(total_at(UINT32_MAX - 1, 7, 0) == before);
    CHECK(total_at(3, 7, 0) == before + 5);
    CHECK(total_at(3, 8, 0) == before + 6);
    // The same wrap with one of dracua's own presses in it.
    forget_presses();
    before = total_at(UINT32_MAX, 0, 0);
    owe(SENT_TO_FRONT, 1, 0, 0);
    CHECK(total_at(1, 0, 1) == before + 1);
}

static void own_presses_are_not_a_person(void) {
    forget_presses();
    uint64_t before = total_at(100, 50, 0);
    owe(SENT_TO_FRONT, 0, 2, 0);
    CHECK(total_at(100, 51, 1) == before); // macOS counts them one by one
    CHECK(total_at(100, 52, 2) == before);
    CHECK(total_at(100, 53, 3) == before + 1); // the next click is a person's
    CHECK(total_at(100, 53, 9999) == before + 1);
    CHECK(!g_human.own[SENT_TO_FRONT].not_counted);
}

static void a_person_beside_dracua_is_seen(void) {
    forget_presses();
    uint64_t before = total_at(0, 0, 0);
    owe(SENT_TO_FRONT, 0, 1, 0);
    CHECK(total_at(1, 1, 1) == before + 1); // another kind of press
    owe(SENT_TO_FRONT, 0, 1, 10);
    CHECK(total_at(1, 3, 11) == before + 2); // more clicks than dracua sent
}

static void presses_macos_does_not_count_hide_nobody(void) {
    forget_presses();
    uint64_t before = total_at(0, 0, 0);
    owe(SENT_TO_PROCESS, 3, 0, 0);
    CHECK(total_at(2, 0, 100) == before); // a person's two keys, taken for dracua's at first
    CHECK(total_at(2, 0, OWN_PRESS_WAIT_MS - 1) == before);
    CHECK(total_at(2, 0, OWN_PRESS_WAIT_MS) == before + 2);
    // Now it is known that macOS does not count this way of sending, so nothing is held back.
    owe(SENT_TO_PROCESS, 3, 0, 1000);
    CHECK(total_at(3, 0, 1001) == before + 3);
    // The other way of sending is judged by itself.
    owe(SENT_TO_FRONT, 1, 0, 2000);
    CHECK(total_at(4, 0, 2001) == before + 3);
}

static void more_sends_do_not_hide_a_person_for_longer(void) {
    forget_presses();
    uint64_t before = total_at(0, 0, 0);
    owe(SENT_TO_PROCESS, 3, 0, 0);
    CHECK(total_at(1, 0, 100) == before); // a person's one key
    owe(SENT_TO_PROCESS, 1, 0, 400);
    CHECK(total_at(1, 0, OWN_PRESS_WAIT_MS) == before + 1); // counted from the first send
    owe(SENT_TO_PROCESS, 1, 0, 800);
    CHECK(total_at(2, 0, 801) == before + 2);
}

static void own_presses_are_taken_out_for_every_window(void) {
    forget_presses();
    uint64_t total = total_at(10, 0, 0);
    uint64_t front = human_credit(1, total, true), other = human_credit(2, total, false);
    owe(SENT_TO_FRONT, 1, 0, 0);
    total = total_at(11, 0, 1);
    CHECK(human_credit(1, total, true) == front && human_credit(2, total, false) == other);
    total = total_at(12, 0, 2);
    CHECK(human_credit(1, total, true) == front + 1 && human_credit(2, total, false) == other);
}

// ---------------------------------------------------------------- events, built and never sent

static CFMutableArrayRef new_events(void) { return CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks); }

static bool all_marked(CFArrayRef events, CGEventFlags flags) {
    for (CFIndex i = 0; i < CFArrayGetCount(events); i++) {
        CGEventRef event = (CGEventRef)CFArrayGetValueAtIndex(events, i);
        if (CGEventGetIntegerValueField(event, kCGEventSourceUserData) != DRACUA_EVENT_USER_DATA) return false;
        if (CGEventGetFlags(event) != flags) return false;
    }
    return CFArrayGetCount(events) > 0;
}

static NSDictionary *made_up_window(uint32_t number, int layer, double alpha, CGRect bounds) {
    return @{
        (__bridge NSString *)kCGWindowNumber : @(number),
        (__bridge NSString *)kCGWindowLayer : @(layer),
        (__bridge NSString *)kCGWindowAlpha : @(alpha),
        (__bridge NSString *)kCGWindowIsOnscreen : @YES,
        (__bridge NSString *)kCGWindowBounds : CFBridgingRelease(CGRectCreateDictionaryRepresentation(bounds)),
    };
}

static void every_event_is_marked_and_counted(void) {
    CGEventSourceRef source = create_source();
    CHECK(source != NULL);
    if (!source) return;
    CHECK(CGEventSourceGetUserData(source) == DRACUA_EVENT_USER_DATA);
    CHECK(CGEventSourceGetLocalEventsSuppressionInterval(source) == 0);
    uint32_t presses[HUMAN_TYPES];

    CFMutableArrayRef keys = new_events();
    CHECK(build_keys(source, keys, 36, 3, kCGEventFlagMaskCommand) == DRACUA_MACOS_OK);
    CHECK(all_marked(keys, kCGEventFlagMaskCommand));
    count_presses(keys, presses);
    CHECK(presses[0] == 3 && presses[1] == 0 && presses[2] == 0 && presses[3] == 0);

    CFMutableArrayRef typed = new_events(); // 21 characters need two events
    CHECK(build_text(source, typed, @"abcdefghijklmnopqrstu") == DRACUA_MACOS_OK);
    CHECK(all_marked(typed, 0));
    count_presses(typed, presses);
    CHECK(presses[0] == 2);

    NSDictionary *window = made_up_window(9, 0, 1, CGRectMake(-300, 40, 200, 100));
    CFMutableArrayRef clicks = new_events();
    CHECK(build_click(source, clicks, window, CGPointMake(10, 20), 1, 2, 0, true) == DRACUA_MACOS_OK);
    CHECK(all_marked(clicks, 0));
    count_presses(clicks, presses);
    CHECK(presses[0] == 0 && presses[1] == 0 && presses[2] == 2 && presses[3] == 0);
    CGPoint at = CGEventGetLocation((CGEventRef)CFArrayGetValueAtIndex(clicks, 0));
    CHECK(at.x == -290 && at.y == 60);
    // Exact right/bottom edge (200, 20) is accepted and clamped inside bounds; outside (> 200) is refused.
    CHECK(build_click(source, clicks, window, CGPointMake(200, 20), 0, 1, 0, true) == DRACUA_MACOS_OK);
    CHECK(build_click(source, clicks, window, CGPointMake(200.1, 20), 0, 1, 0, true) ==
          DRACUA_MACOS_ERR_WINDOW_NOT_FOUND);
    CHECK(build_click(source, clicks, window, CGPointMake(NAN, 20), 0, 1, 0, true) == DRACUA_MACOS_ERR_INVALID_ARG);

    CFRelease(keys);
    CFRelease(typed);
    CFRelease(clicks);
    CFRelease(source);
}

static void real_input_reaches_only_the_window_in_front(void) {
    NSArray *windows = @[
        made_up_window(1, CGWindowLevelForKey(kCGCursorWindowLevelKey), 1, CGRectMake(0, 0, 500, 500)), // the pointer
        made_up_window(2, 0, 0, CGRectMake(0, 0, 500, 500)),                                           // invisible
        made_up_window(3, 3, 1, CGRectMake(0, 0, 50, 50)),                                             // a palette
        made_up_window(4, 0, 1, CGRectMake(0, 0, 100, 100)),
        made_up_window(5, 0, 1, CGRectMake(0, 0, 300, 300)),
    ];
    CGPoint palette = {10, 10}, front = {80, 80}, behind = {200, 200}, nothing = {400, 400};
    CHECK(window_in_front(windows, NULL) == 4);
    CHECK(window_in_front(windows, &palette) == 3);
    CHECK(window_in_front(windows, &front) == 4);
    CHECK(window_in_front(windows, &behind) == 5);
    CHECK(window_in_front(windows, &nothing) == 0);
    CHECK(window_in_front(@[], NULL) == 0);
}

static void a_frame_must_be_finite_and_have_a_size(void) {
    CHECK(frame_is_valid(CGRectMake(-1280, 40, 1, 1)));
    CHECK(!frame_is_valid((CGRect){{0, 0}, {0, 10}}));
    CHECK(!frame_is_valid((CGRect){{0, 0}, {10, -10}}));
    CHECK(!frame_is_valid((CGRect){{NAN, 0}, {10, 10}}));
    CHECK(!frame_is_valid((CGRect){{0, 0}, {INFINITY, 10}}));
}

// ---------------------------------------------------------------- keyboard layouts

static const UCKeyboardLayout *layout_named(NSString *name, NSMutableArray *keep) {
    NSDictionary *wanted = @{(__bridge NSString *)kTISPropertyInputSourceID : name};
    NSArray *found = CFBridgingRelease(TISCreateInputSourceList((__bridge CFDictionaryRef)wanted, true));
    CHECK(found.count == 1);
    if (found.count == 0) return NULL;
    [keep addObject:found];
    CFDataRef data = TISGetInputSourceProperty((__bridge TISInputSourceRef)found[0], kTISPropertyUnicodeKeyLayoutData);
    return data ? (const UCKeyboardLayout *)(const void *)CFDataGetBytePtr(data) : NULL;
}

// Every key in the table must type its own name on that layout. Returns how many names have a key.
static size_t check_table(const UCKeyboardLayout *layout, const key_table *table, bool command) {
    size_t count = 0;
    for (size_t i = 0; i < KEY_NAME_COUNT; i++) {
        uint32_t code = key_in_table(table, KEY_NAMES[i], command);
        if (code == NO_KEY) continue;
        UniChar text[4];
        UniCharCount length = 0;
        UInt32 dead = 0;
        OSStatus status = UCKeyTranslate(layout, (UInt16)code, kUCKeyActionDown, command ? cmdKey >> 8 : 0,
                                         LMGetKbdType(), 0, &dead, 4, &length, text);
        CHECK(status == noErr && length == 1 && text[0] == (UniChar)KEY_NAMES[i]);
        CHECK(code < kVK_ANSI_KeypadDecimal || code > kVK_ANSI_Keypad9);
        count++;
    }
    return count;
}

// These layouts come with every Mac. Looking them up does not select them.
static void letters_follow_the_layout(void) {
    NSMutableArray *keep = [NSMutableArray array];
    const UCKeyboardLayout *us = layout_named(@"com.apple.keylayout.US", keep);
    const UCKeyboardLayout *french = layout_named(@"com.apple.keylayout.French", keep);
    const UCKeyboardLayout *russian = layout_named(@"com.apple.keylayout.Russian", keep);
    const UCKeyboardLayout *dvorak = layout_named(@"com.apple.keylayout.DVORAK-QWERTYCMD", keep);
    CHECK(us && french && russian && dvorak);
    if (!us || !french || !russian || !dvorak) return;
    uint32_t type = LMGetKbdType();
    key_table on_us = read_layout(us, type), on_french = read_layout(french, type);
    key_table on_russian = read_layout(russian, type), on_dvorak = read_layout(dvorak, type);

    CHECK(check_table(us, &on_us, false) == 47 && check_table(us, &on_us, true) == 47);
    // A is where Q is on the other one. This is why a fixed key code would be a mistake.
    CHECK(key_in_table(&on_french, 'a', true) == key_in_table(&on_us, 'q', true));
    // Digits need Shift on this layout, and the number pad is not a stand-in.
    CHECK(check_table(french, &on_french, true) >= 26 && key_in_table(&on_french, '1', true) == NO_KEY);
    // No Latin letters, except while Command is down.
    CHECK(check_table(russian, &on_russian, false) >= 10 && check_table(russian, &on_russian, true) == 47);
    CHECK(key_in_table(&on_russian, 's', false) == NO_KEY);
    // Letters move while Command is down.
    CHECK(check_table(dvorak, &on_dvorak, false) == 47 && check_table(dvorak, &on_dvorak, true) == 47);
    CHECK(key_in_table(&on_dvorak, 's', false) != key_in_table(&on_dvorak, 's', true));

    CHECK(key_in_table(&on_us, 'S', true) == NO_KEY && key_in_table(&on_us, 0, true) == NO_KEY);
    CHECK(key_in_table(&on_us, '@', true) == NO_KEY);
}

static void look_up_s(void *found) { *(uint32_t *)found = key_for_name('s', true); }

// Reads which layout is in use and changes nothing. It may be a layout that has no S.
static void the_layout_in_use_gives_one_answer_on_any_thread(void) {
    uint32_t here = key_for_name('s', true), elsewhere = 0;
    dispatch_queue_t queue = dispatch_queue_create("com.dracua.macos.unit-test", DISPATCH_QUEUE_SERIAL);
    dispatch_barrier_sync_f(queue, &elsewhere, look_up_s); // may run here; the next one may not
    CHECK(elsewhere == here);
    dispatch_group_t group = dispatch_group_create();
    dispatch_group_async_f(group, queue, &elsewhere, look_up_s);
    dispatch_group_wait(group, DISPATCH_TIME_FOREVER);
    CHECK(elsewhere == here && (here == NO_KEY || here < 0x80));
    CHECK(key_for_name('@', true) == NO_KEY);
}

static void chromium_and_electron_manual_ax_helpers(void) {
    CHECK(is_chromium_or_electron_bundle(@"com.google.Chrome"));
    CHECK(is_chromium_or_electron_bundle(@"COM.GOOGLE.CHROME.CANARY"));
    CHECK(is_chromium_or_electron_bundle(@"org.chromium.Chromium"));
    CHECK(is_chromium_or_electron_bundle(@"com.brave.Browser"));
    CHECK(is_chromium_or_electron_bundle(@"com.microsoft.edgemac"));
    CHECK(is_chromium_or_electron_bundle(@"company.thebrowser.Browser"));
    CHECK(is_chromium_or_electron_bundle(@"com.microsoft.VSCode"));
    CHECK(is_chromium_or_electron_bundle(@"com.tinyspeck.slackmacgap"));
    CHECK(is_chromium_or_electron_bundle(@"com.hnc.Discord"));
    CHECK(is_chromium_or_electron_bundle(@"com.github.Electron"));
    CHECK(is_chromium_or_electron_bundle(@"com.todesktop.230313mzl4w4u92"));
    CHECK(is_chromium_or_electron_bundle(@"notion.id"));
    CHECK(is_chromium_or_electron_bundle(@"com.figma.Desktop"));
    CHECK(is_chromium_or_electron_bundle(@"md.obsidian"));
    CHECK(is_chromium_or_electron_bundle(@"com.linear"));
    CHECK(is_chromium_or_electron_bundle(@"com.spotify.client"));
    CHECK(!is_chromium_or_electron_bundle(nil));
    CHECK(!is_chromium_or_electron_bundle(@""));
    CHECK(!is_chromium_or_electron_bundle(@"com.apple.TextEdit"));
    CHECK(!is_chromium_or_electron_bundle(@"com.apple.MobileSMS"));

    memset(g_shim.manual_ax_pids, 0, sizeof g_shim.manual_ax_pids);
    g_shim.manual_ax_next = 0;
    CHECK(manual_ax_seen_or_record(0));
    CHECK(manual_ax_seen_or_record(-5));
    CHECK(!manual_ax_seen_or_record(1001));
    CHECK(manual_ax_seen_or_record(1001));
    // Fill the ring buffer completely and verify wrap-around evicts the oldest entry cleanly.
    for (int32_t i = 0; i < MANUAL_AX_PIDS_CAP; i++) {
        CHECK(!manual_ax_seen_or_record(2000 + i));
    }
    CHECK(manual_ax_seen_or_record(2000));
    CHECK(!manual_ax_seen_or_record(1001));
}

static void ax_timeout_is_raised_for_real_apps(void) {
    CHECK(AX_TIMEOUT_SECONDS >= 0.74f && AX_TIMEOUT_SECONDS <= 0.76f);
}

static void empty_layout_axgroup_collapse_and_cycles(void) {
    NSArray *one_child = @[ [NSObject new] ];
    // Pure anonymous layout AXGroup with children at depth > 0 collapses when action lookup succeeded
    // or cleanly reported no actions / attribute unsupported.
    CHECK(should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorSuccess, false,
                                       false, false, one_child));
    CHECK(should_collapse_layout_group(2, @"AXGroup", @"", @"", @"", @"", @"", @"", @"", @[], kAXErrorNoValue, false,
                                       false, false, one_child));
    CHECK(should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, @[ @"" ],
                                       kAXErrorAttributeUnsupported, false, false, false, one_child));

    // Issue #262: any other AXError from AXUIElementCopyActionNames prevents collapsing so transient
    // AX failures cannot flip collapse state and mutate descendant element IDs between reads.
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorCannotComplete,
                                        false, false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorFailure, false,
                                        false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorAPIDisabled,
                                        false, false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorInvalidUIElement,
                                        false, false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorNotImplemented,
                                        false, false, false, one_child));

    // Root (depth == 0) never collapses.
    CHECK(!should_collapse_layout_group(0, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorSuccess, false,
                                        false, false, one_child));
    // Non-AXGroup roles never collapse.
    CHECK(!should_collapse_layout_group(1, @"AXScrollArea", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorSuccess,
                                        false, false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXButton", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorSuccess, false,
                                        false, false, one_child));
    // Leaf AXGroup with no children never collapses.
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorSuccess, false,
                                        false, false, nil));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorSuccess, false,
                                        false, false, @[]));

    // Any metadata, action, or interactive state preserves the AXGroup node.
    CHECK(!should_collapse_layout_group(1, @"AXGroup", @"AXHostingView", nil, nil, nil, nil, nil, nil, nil,
                                        kAXErrorSuccess, false, false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, @"Toolbar", nil, nil, nil, nil, nil, nil, kAXErrorSuccess,
                                        false, false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, @"Sidebar", nil, nil, nil, nil, nil, kAXErrorSuccess,
                                        false, false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, @"Helpful tip", nil, nil, nil, nil,
                                        kAXErrorSuccess, false, false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, @"Search", nil, nil, nil, kAXErrorSuccess,
                                        false, false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, @"main-pane", nil, nil, kAXErrorSuccess,
                                        false, false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, @"42", nil, kAXErrorSuccess, false,
                                        false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, @[ @"AXPress" ],
                                        kAXErrorSuccess, false, false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorSuccess, true,
                                        false, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorSuccess, false,
                                        true, false, one_child));
    CHECK(!should_collapse_layout_group(1, @"AXGroup", nil, nil, nil, nil, nil, nil, nil, nil, kAXErrorSuccess, false,
                                        false, true, one_child));

    // Simulate a BFS traversal with two nested anonymous AXGroup wrappers, one titled AXGroup, and a cycle.
    // root (AXWindow) -> wrapper1 (empty AXGroup) -> wrapper2 (empty AXGroup) -> [btn ("Save"), wrapper1 (cycle)]
    //                 -> named_group (AXGroup title="Actions") -> [btn2 ("Cancel")]
    NSMutableDictionary *btn = [NSMutableDictionary dictionaryWithDictionary:@{@"role" : @"AXButton", @"title" : @"Save"}];
    NSMutableDictionary *btn2 = [NSMutableDictionary dictionaryWithDictionary:@{@"role" : @"AXButton", @"title" : @"Cancel"}];
    NSMutableDictionary *wrapper2 = [NSMutableDictionary dictionaryWithDictionary:@{@"role" : @"AXGroup"}];
    NSMutableDictionary *wrapper1 = [NSMutableDictionary dictionaryWithDictionary:@{@"role" : @"AXGroup", @"children" : @[ wrapper2 ]}];
    wrapper2[@"children"] = @[ btn, wrapper1 ]; // cycle back to wrapper1!
    NSMutableDictionary *named_group = [NSMutableDictionary dictionaryWithDictionary:@{
        @"role" : @"AXGroup", @"title" : @"Actions", @"children" : @[ btn2 ]
    }];
    NSMutableDictionary *root = [NSMutableDictionary dictionaryWithDictionary:@{
        @"role" : @"AXWindow", @"title" : @"Doc", @"children" : @[ wrapper1, named_group ]
    }];

    NSMutableArray<NSArray *> *queue = [NSMutableArray arrayWithObject:@[ root, @-1, @0, @NO ]];
    NSMutableSet *seen = [NSMutableSet setWithObject:root];
    NSMutableArray<NSDictionary *> *emitted = [NSMutableArray array];
    NSUInteger head = 0;
    uint32_t nodes_visited = 0;
    uint32_t depth_budget = 2;
    while (head < queue.count) {
        NSArray *entry = queue[head++];
        NSDictionary *node = entry[0];
        int parent = [entry[1] intValue];
        uint32_t depth = [entry[2] unsignedIntValue];
        bool lazy = [entry[3] boolValue];
        NSArray *children = node[@"children"];
        if (should_collapse_layout_group(depth, node[@"role"], node[@"subrole"], node[@"title"], node[@"description"],
                                         node[@"help"], node[@"placeholder"], node[@"identifier"], node[@"value"],
                                         node[@"actions"], kAXErrorSuccess, [node[@"focused"] boolValue],
                                         [node[@"selected"] boolValue], [node[@"checked"] boolValue], children)) {
            enqueue_collapsed_children(queue, seen, children, parent, depth, lazy, false, NULL);
            continue;
        }
        nodes_visited++;
        NSUInteger index = emitted.count;
        [emitted addObject:@{
            @"index" : @(index), @"parent" : @(parent), @"depth" : @(depth),
            @"role" : node[@"role"], @"title" : node[@"title"] ?: @""
        }];
        for (id child in children) {
            if ([seen containsObject:child]) continue;
            [seen addObject:child];
            if (depth < depth_budget) {
                [queue addObject:@[ child, @(index), @(depth + 1), @NO ]];
            }
        }
    }

    // Only root, named_group, Save, and Cancel are emitted; neither wrapper1 nor wrapper2 spent budget or depth.
    CHECK(nodes_visited == 4);
    CHECK(emitted.count == 4);
    NSDictionary *save_row = nil, *actions_row = nil, *cancel_row = nil;
    for (NSDictionary *row in emitted) {
        if ([row[@"title"] isEqualToString:@"Save"]) save_row = row;
        if ([row[@"title"] isEqualToString:@"Actions"]) actions_row = row;
        if ([row[@"title"] isEqualToString:@"Cancel"]) cancel_row = row;
    }
    CHECK(save_row != nil && [save_row[@"parent"] intValue] == 0 && [save_row[@"depth"] unsignedIntValue] == 1);
    CHECK(actions_row != nil && [actions_row[@"parent"] intValue] == 0 && [actions_row[@"depth"] unsignedIntValue] == 1);
    CHECK(cancel_row != nil && [cancel_row[@"parent"] intValue] == [actions_row[@"index"] intValue] &&
          [cancel_row[@"depth"] unsignedIntValue] == 2);
}

static AXError fake_ax_get_window(AXUIElementRef element, CGWindowID *out_id) {
    NSDictionary *dict = (__bridge NSDictionary *)element;
    NSNumber *err = dict[@"err"];
    if (err && err.intValue != kAXErrorSuccess) return (AXError)err.intValue;
    *out_id = [dict[@"wid"] unsignedIntValue];
    return kAXErrorSuccess;
}

static void abi5_edge_tolerance_and_symbol_keys(void) {
    CHECK(DRACUA_MACOS_ABI_VERSION == 8);
    CHECK(EVENT_PACE_US >= 4000 && EVENT_PACE_US <= 8000);

    CGRect bounds = CGRectMake(-300, 40, 200, 100);
    NSDictionary *window = made_up_window(9, 0, 1, bounds);
    CGPoint global = CGPointZero;
    // Top-left, interior, right edge, bottom edge, and bottom-right corner all succeed and stay in bounds.
    CHECK(window_takes_click(window, CGPointMake(0, 0), &global));
    CHECK(global.x == -300 && global.y == 40 && CGRectContainsPoint(bounds, global));
    CHECK(window_takes_click(window, CGPointMake(200, 50), &global));
    CHECK(CGRectContainsPoint(bounds, global));
    CHECK(window_takes_click(window, CGPointMake(100, 100), &global));
    CHECK(CGRectContainsPoint(bounds, global));
    CHECK(window_takes_click(window, CGPointMake(200, 100), &global));
    CHECK(CGRectContainsPoint(bounds, global));
    CHECK(!window_takes_click(window, CGPointMake(200.1, 50), &global));
    CHECK(!window_takes_click(window, CGPointMake(50, 100.1), &global));
    CHECK(!window_takes_click(window, CGPointMake(-0.1, 50), &global));

    // Punctuation symbols resolve on the US layout.
    NSMutableArray *keep = [NSMutableArray array];
    const UCKeyboardLayout *us = layout_named(@"com.apple.keylayout.US", keep);
    if (us) {
        key_table on_us = read_layout(us, LMGetKbdType());
        const char *syms = ",./;'[]\\-=`";
        for (size_t i = 0; syms[i]; i++) {
            CHECK(key_in_table(&on_us, syms[i], true) != NO_KEY);
            CHECK(key_in_table(&on_us, syms[i], false) != NO_KEY);
        }
    }

    // Hover, Scroll, and Drag event builders produce marked, well-formed events without posting.
    CGEventSourceRef source = create_source();
    CHECK(source != NULL);
    if (source) {
        CFMutableArrayRef hover = new_events();
        CHECK(build_hover(source, hover, window, CGPointMake(200, 100), kCGEventFlagMaskShift, true) ==
              DRACUA_MACOS_OK);
        CHECK(CFArrayGetCount(hover) == 1);
        CHECK(all_marked(hover, kCGEventFlagMaskShift));
        CGEventRef h0 = (CGEventRef)CFArrayGetValueAtIndex(hover, 0);
        CHECK(CGEventGetType(h0) == kCGEventMouseMoved);
        CHECK(CGRectContainsPoint(bounds, CGEventGetLocation(h0)));
        CHECK(build_hover(source, hover, window, CGPointMake(201, 10), 0, true) == DRACUA_MACOS_ERR_WINDOW_NOT_FOUND);
        CHECK(build_hover(source, hover, window, CGPointMake(NAN, 10), 0, true) == DRACUA_MACOS_ERR_INVALID_ARG);
        CFRelease(hover);

        CFMutableArrayRef scroll = new_events();
        // Positive contract deltas scroll content down and right (matching browser CDP),
        // so macOS CGEvent wheel deltas are negated on both axes.
        CHECK(build_scroll(source, scroll, window, CGPointMake(50, 50), CGPointMake(40.0, 120.0), 0, true) ==
              DRACUA_MACOS_OK);
        CHECK(CFArrayGetCount(scroll) == 1);
        CHECK(all_marked(scroll, 0));
        CGEventRef s0 = (CGEventRef)CFArrayGetValueAtIndex(scroll, 0);
        CHECK(CGEventGetType(s0) == kCGEventScrollWheel);
        CHECK(CGEventGetIntegerValueField(s0, kCGScrollWheelEventPointDeltaAxis1) == -120);
        CHECK(CGEventGetIntegerValueField(s0, kCGScrollWheelEventPointDeltaAxis2) == -40);
        // Negative inputs produce positive CGEvent deltas.
        CHECK(build_scroll(source, scroll, window, CGPointMake(50, 50), CGPointMake(-40.0, -120.0), 0, true) ==
              DRACUA_MACOS_OK);
        CHECK(CFArrayGetCount(scroll) == 2);
        CGEventRef s1 = (CGEventRef)CFArrayGetValueAtIndex(scroll, 1);
        CHECK(CGEventGetType(s1) == kCGEventScrollWheel);
        CHECK(CGEventGetIntegerValueField(s1, kCGScrollWheelEventPointDeltaAxis1) == 120);
        CHECK(CGEventGetIntegerValueField(s1, kCGScrollWheelEventPointDeltaAxis2) == 40);
        // Mixed signs negate independently on each axis.
        CHECK(build_scroll(source, scroll, window, CGPointMake(50, 50), CGPointMake(12.0, -34.0), 0, true) ==
              DRACUA_MACOS_OK);
        CHECK(CFArrayGetCount(scroll) == 3);
        CGEventRef s2 = (CGEventRef)CFArrayGetValueAtIndex(scroll, 2);
        CHECK(CGEventGetType(s2) == kCGEventScrollWheel);
        CHECK(CGEventGetIntegerValueField(s2, kCGScrollWheelEventPointDeltaAxis1) == 34);
        CHECK(CGEventGetIntegerValueField(s2, kCGScrollWheelEventPointDeltaAxis2) == -12);
        CHECK(build_scroll(source, scroll, window, CGPointMake(50, 50), CGPointMake(NAN, 0), 0, true) ==
              DRACUA_MACOS_ERR_INVALID_ARG);
        CHECK(build_scroll(source, scroll, window, CGPointMake(250, 50), CGPointMake(0, -10), 0, true) ==
              DRACUA_MACOS_ERR_WINDOW_NOT_FOUND);
        CHECK(clamp_scroll_i32(1e20) == INT32_MAX && clamp_scroll_i32(-1e20) == INT32_MIN);
        CHECK(clamp_scroll_i32(-(double)INT32_MIN) == INT32_MAX);
        CHECK(clamp_scroll_i32(-(double)INT32_MAX) == -INT32_MAX);
        CFRelease(scroll);

        CFMutableArrayRef drag = new_events();
        CHECK(build_drag(source, drag, window, CGPointMake(10, 20), CGPointMake(200, 100), 0,
                         kCGEventFlagMaskCommand, true) == DRACUA_MACOS_OK);
        CHECK(CFArrayGetCount(drag) == 1 + DRAG_STEPS + 1);
        CHECK(all_marked(drag, kCGEventFlagMaskCommand));
        CGEventRef d_down = (CGEventRef)CFArrayGetValueAtIndex(drag, 0);
        CGEventRef d_mid = (CGEventRef)CFArrayGetValueAtIndex(drag, 1);
        CGEventRef d_up = (CGEventRef)CFArrayGetValueAtIndex(drag, CFArrayGetCount(drag) - 1);
        CHECK(CGEventGetType(d_down) == kCGEventLeftMouseDown);
        CHECK(CGEventGetType(d_mid) == kCGEventLeftMouseDragged);
        CHECK(CGEventGetType(d_up) == kCGEventLeftMouseUp);
        CHECK(CGEventGetLocation(d_down).x == -290 && CGEventGetLocation(d_down).y == 60);
        CHECK(CGRectContainsPoint(bounds, CGEventGetLocation(d_up)));
        uint32_t presses[HUMAN_TYPES];
        count_presses(drag, presses);
        CHECK(presses[0] == 0 && presses[1] == 1 && presses[2] == 0 && presses[3] == 0);
        // Both start and end points are validated against window bounds.
        CHECK(build_drag(source, drag, window, CGPointMake(10, 20), CGPointMake(205, 50), 0, 0, true) ==
              DRACUA_MACOS_ERR_WINDOW_NOT_FOUND);
        CHECK(build_drag(source, drag, window, CGPointMake(205, 20), CGPointMake(50, 50), 0, 0, true) ==
              DRACUA_MACOS_ERR_WINDOW_NOT_FOUND);
        CHECK(build_drag(source, drag, window, CGPointMake(10, 20), CGPointMake(NAN, 50), 0, 0, true) ==
              DRACUA_MACOS_ERR_INVALID_ARG);
        CFRelease(drag);
        CFRelease(source);
    }

    // _AXUIElementGetWindow matching: exact match, clean mismatch, unavailable fallback, and partial-failure fallback.
    NSDictionary *w1 = @{@"wid" : @101};
    NSDictionary *w2 = @{@"wid" : @202};
    NSDictionary *w_err = @{@"err" : @(kAXErrorFailure)};
    id matched = nil;
    NSMutableSet *mismatched = [NSMutableSet set];
    CHECK(match_ax_window_id(@[ w1, w2 ], 202, 0, fake_ax_get_window, false, &matched, mismatched) == 1);
    CHECK(matched == w2 && [mismatched containsObject:w1] && ![mismatched containsObject:w2]);

    matched = nil;
    [mismatched removeAllObjects];
    CHECK(match_ax_window_id(@[ w1, w2 ], 303, 0, fake_ax_get_window, false, &matched, mismatched) == -1);
    CHECK(matched == nil && mismatched.count == 2);

    matched = nil;
    [mismatched removeAllObjects];
    CHECK(match_ax_window_id(@[ w1, w_err ], 303, 0, fake_ax_get_window, false, &matched, mismatched) == 0);
    CHECK(matched == nil && [mismatched containsObject:w1] && ![mismatched containsObject:w_err]);

    matched = nil;
    [mismatched removeAllObjects];
    CHECK(match_ax_window_id(@[ w1, w2 ], 202, 0, NULL, false, &matched, mismatched) == 0);
    CHECK(matched == nil && mismatched.count == 0);

    // Doctor probe populates post_event_access without prompting.
    dracua_macos_doctor_t doc;
    uint8_t bundle[256];
    uint64_t blen = 0;
    CHECK(dracua_macos_doctor_probe(&doc, bundle, sizeof bundle, &blen) == DRACUA_MACOS_OK);
    CHECK(doc.post_event_access == 0 || doc.post_event_access == 1);
}

static void v013_ax_speed_and_abi6(void) {
    // Deliverable 1 (#285): ABI v6, O(1) find_window_json validation, visible-children selection,
    // passive action skip list, expanded role_has_value skip list, zero-char read_value short-circuit,
    // and collapsed AXGroup visit cap.
    CHECK(DRACUA_MACOS_ABI_VERSION == 8);
    CHECK(dracua_macos_abi_version() == 8);

    uint64_t written = 99;
    uint8_t tiny[4] = {0};
    CHECK(dracua_macos_find_window_json(1, tiny, sizeof tiny, NULL) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(dracua_macos_find_window_json(1, NULL, 16, &written) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(dracua_macos_find_window_json(0, tiny, sizeof tiny, &written) == DRACUA_MACOS_ERR_WINDOW_NOT_FOUND);
    CHECK(written == 0);
    CHECK(dracua_macos_find_window_json((uint64_t)UINT32_MAX + 1ull, tiny, sizeof tiny, &written) ==
          DRACUA_MACOS_ERR_WINDOW_NOT_FOUND);
    CHECK(written == 0);

    // Visible-children preference and clean fallback to kAXChildrenAttribute.
    CHECK(parent_role_hints_visible_children(@"AXScrollArea"));
    CHECK(parent_role_hints_visible_children(@"AXBrowser"));
    CHECK(parent_role_hints_visible_children(@"AXSplitGroup"));
    CHECK(!parent_role_hints_visible_children(@"AXTable"));
    CHECK(!parent_role_hints_visible_children(@"AXOutline"));
    CHECK(!parent_role_hints_visible_children(@"AXList"));
    CHECK(!parent_role_hints_visible_children(@"AXWindow"));
    CHECK(!parent_role_hints_visible_children(@"AXButton"));
    CHECK(role_prefers_visible_children(@"AXTable"));
    CHECK(role_prefers_visible_children(@"AXOutline"));
    CHECK(role_prefers_visible_children(@"AXList"));
    CHECK(role_prefers_visible_children(@"AXBrowser"));
    CHECK(!role_prefers_visible_children(@"AXGroup"));

    NSArray *vis = @[ @"row1", @"row2" ];
    NSArray *all = @[ @"row1", @"row2", @"row3", @"row4" ];
    bool used_visible = false;
    CHECK(select_children_array(vis, kAXErrorSuccess, all, &used_visible) == vis);
    CHECK(used_visible);
    // Empty AXVisibleChildren array is treated as no answer and falls back to all children (#285).
    used_visible = true;
    CHECK(select_children_array(@[], kAXErrorSuccess, all, &used_visible) == all);
    CHECK(!used_visible);
    used_visible = true;
    CHECK(select_children_array(vis, kAXErrorAttributeUnsupported, all, &used_visible) == all);
    CHECK(!used_visible);
    used_visible = true;
    CHECK(select_children_array(vis, kAXErrorNoValue, all, &used_visible) == all);
    CHECK(!used_visible);
    used_visible = true;
    CHECK(select_children_array(@"not-an-array", kAXErrorSuccess, all, &used_visible) == all);
    CHECK(!used_visible);
    used_visible = true;
    CHECK(select_children_array(nil, kAXErrorSuccess, all, &used_visible) == all);
    CHECK(!used_visible);
    used_visible = true;
    CHECK(select_children_array(nil, kAXErrorAttributeUnsupported, @"not-an-array", &used_visible) == nil);
    CHECK(!used_visible);

    // Partial visible children must mark truncation and count omitted off-screen children (#285).
    uint32_t omitted_skipped = 0;
    uint32_t omitted_reason = DRACUA_MACOS_TRUNCATED_NONE;
    bool omitted_unresponsive = false;
    CHECK(visible_children_omitted(7, 52, kAXErrorSuccess, &omitted_skipped, &omitted_reason, &omitted_unresponsive) ==
          45);
    CHECK(omitted_skipped == 45);
    CHECK(omitted_reason == DRACUA_MACOS_TRUNCATED_NODES);
    CHECK(!omitted_unresponsive);

    // Equal visible and full child counts record no truncation.
    omitted_skipped = 0;
    omitted_reason = DRACUA_MACOS_TRUNCATED_NONE;
    omitted_unresponsive = false;
    CHECK(visible_children_omitted(7, 7, kAXErrorSuccess, &omitted_skipped, &omitted_reason, &omitted_unresponsive) ==
          0);
    CHECK(omitted_skipped == 0);
    CHECK(omitted_reason == DRACUA_MACOS_TRUNCATED_NONE);
    CHECK(!omitted_unresponsive);

    // Shrunk full count or unsupported/no-value full count does not mark truncation or underflow.
    CHECK(visible_children_omitted(7, 5, kAXErrorSuccess, &omitted_skipped, &omitted_reason, &omitted_unresponsive) ==
          0);
    CHECK(omitted_skipped == 0 && omitted_reason == DRACUA_MACOS_TRUNCATED_NONE && !omitted_unresponsive);
    CHECK(visible_children_omitted(7, 0, kAXErrorNoValue, &omitted_skipped, &omitted_reason, &omitted_unresponsive) ==
          0);
    CHECK(omitted_skipped == 0 && omitted_reason == DRACUA_MACOS_TRUNCATED_NONE && !omitted_unresponsive);
    CHECK(visible_children_omitted(7, 0, kAXErrorAttributeUnsupported, &omitted_skipped, &omitted_reason,
                                   &omitted_unresponsive) == 0);
    CHECK(omitted_skipped == 0 && omitted_reason == DRACUA_MACOS_TRUNCATED_NONE && !omitted_unresponsive);

    // Unknown/transient count errors fail closed as unresponsive truncation.
    CHECK(visible_children_omitted(7, 0, kAXErrorCannotComplete, &omitted_skipped, &omitted_reason,
                                   &omitted_unresponsive) == 1);
    CHECK(omitted_skipped == 1);
    CHECK(omitted_reason == DRACUA_MACOS_TRUNCATED_UNRESPONSIVE);
    CHECK(omitted_unresponsive);

    // Existing non-NONE reason is preserved while omitted counts still accumulate.
    omitted_skipped = 2;
    omitted_reason = DRACUA_MACOS_TRUNCATED_DEPTH;
    omitted_unresponsive = false;
    CHECK(visible_children_omitted(7, 52, kAXErrorSuccess, &omitted_skipped, &omitted_reason, &omitted_unresponsive) ==
          45);
    CHECK(omitted_skipped == 47);
    CHECK(omitted_reason == DRACUA_MACOS_TRUNCATED_DEPTH);
    CHECK(!omitted_unresponsive);

    // Passive non-collapsible roles skip AXUIElementCopyActionNames; interactive roles, clickable
    // image/heading/unknown roles, and AXGroup keep it (#262, #285).
    CHECK(!role_needs_actions(@"AXWindow"));
    CHECK(!role_needs_actions(@"AXScrollArea"));
    CHECK(!role_needs_actions(@"AXSplitGroup"));
    CHECK(!role_needs_actions(@"AXTable"));
    CHECK(!role_needs_actions(@"AXOutline"));
    CHECK(!role_needs_actions(@"AXColumn"));
    CHECK(!role_needs_actions(@"AXStaticText"));
    CHECK(!role_needs_actions(@"AXToolbar"));
    CHECK(!role_needs_actions(@"AXSplitter"));
    CHECK(role_needs_actions(@"AXImage"));
    CHECK(role_needs_actions(@"AXHeading"));
    CHECK(role_needs_actions(@"AXUnknown"));
    CHECK(role_needs_actions(@"AXButton"));
    CHECK(role_needs_actions(@"AXCheckBox"));
    CHECK(role_needs_actions(@"AXTextField"));
    CHECK(role_needs_actions(@"AXRow"));
    CHECK(role_needs_actions(@"AXGroup"));

    // Expanded role_has_value skip list and zero-character read_value short-circuit.
    CHECK(!role_has_value(@"AXBrowser"));
    CHECK(!role_has_value(@"AXLayoutArea"));
    CHECK(!role_has_value(@"AXSortButton"));
    CHECK(!role_has_value(@"AXScrollBar"));
    CHECK(!role_has_value(@"AXLink"));
    CHECK(!role_has_value(@"AXSplitter"));
    CHECK(role_has_value(@"AXTextField"));
    CHECK(role_has_value(@"AXStaticText"));

    bool cut = true;
    NSString *empty_val = read_value(NULL, 0, &cut);
    CHECK(empty_val != nil && empty_val.length == 0);

    // Collapsed AXGroup visit cap prevents deeply nested empty AXGroup trees from bypassing budget.
    CHECK(collapse_visit_budget(10) == 40);
    CHECK(collapse_visit_budget(400) == 1600);
    uint32_t node_budget = 2;
    uint64_t max_collapsed = collapse_visit_budget(node_budget);
    NSMutableDictionary *leaf = [NSMutableDictionary dictionaryWithDictionary:@{@"role" : @"AXButton", @"title" : @"Deep"}];
    NSMutableDictionary *chain = leaf;
    for (int i = 0; i < 12; i++) {
        chain = [NSMutableDictionary dictionaryWithDictionary:@{@"role" : @"AXGroup", @"children" : @[ chain ]}];
    }
    NSMutableDictionary *root = [NSMutableDictionary dictionaryWithDictionary:@{
        @"role" : @"AXWindow", @"title" : @"DeepGroups", @"children" : @[ chain ]
    }];
    NSMutableArray<NSArray *> *q = [NSMutableArray arrayWithObject:@[ root, @-1, @0, @NO, @NO ]];
    NSMutableSet *seen = [NSMutableSet setWithObject:root];
    NSUInteger head = 0;
    uint32_t visited = 0;
    uint64_t collapsed = 0;
    while (head < q.count && visited < node_budget) {
        NSArray *entry = q[head++];
        NSDictionary *n = entry[0];
        int parent = [entry[1] intValue];
        uint32_t depth = [entry[2] unsignedIntValue];
        bool lazy = [entry[3] boolValue];
        bool pref_vis = [entry[4] boolValue];
        NSArray *children = n[@"children"];
        if (collapsed < max_collapsed &&
            should_collapse_layout_group(depth, n[@"role"], nil, n[@"title"], nil, nil, nil, nil, nil, nil,
                                         kAXErrorSuccess, false, false, false, children)) {
            collapsed++;
            enqueue_collapsed_children(q, seen, children, parent, depth, lazy, pref_vis, NULL);
            continue;
        }
        visited++;
        for (id c in children) {
            if ([seen containsObject:c]) continue;
            [seen addObject:c];
            [q addObject:@[ c, @(visited - 1), @(depth + 1), @NO, @NO ]];
        }
    }
    CHECK(collapsed == max_collapsed);
    CHECK(visited == node_budget);
    CHECK(head < q.count); // Stopped at budget without traversing unbounded empty AXGroups.
}

static void forget_filter_cache(void) {
    os_unfair_lock_lock(&g_filter_cache.lock);
    for (size_t i = 0; i < CAPTURE_FILTER_CACHE_CAP; i++) {
        filter_cache_clear_entry_locked(&g_filter_cache.entries[i]);
    }
    g_filter_cache.clock = 0;
    os_unfair_lock_unlock(&g_filter_cache.lock);
}

static void v013_capture_filter_cache(void) {
    // Deliverable 2 (#286): filter cache hit, owner PID invalidation, bounds-change invalidation,
    // TTL expiry, LRU eviction, and single error-retry invalidation.
    forget_filter_cache();
    CGRect b1 = CGRectMake(10, 20, 800, 600);
    CGRect b1_moved = CGRectMake(11, 20, 800, 600);
    CGRect b1_resized = CGRectMake(10, 20, 801, 600);
    int32_t owner_pid = 4242;
    int32_t other_pid = 9001;
    id f1 = [NSObject new];
    id f2 = [NSObject new];

    // Miss on empty cache, then store and hit with identical PID and bounds within TTL.
    CHECK(filter_cache_lookup(101, owner_pid, b1, 1000) == nil);
    filter_cache_store(101, owner_pid, f1, b1, 1000);
    CHECK(filter_cache_lookup(101, owner_pid, b1, 1000) == f1);
    CHECK(filter_cache_lookup(101, owner_pid, b1, 1000 + CAPTURE_FILTER_TTL_MS - 1) == f1);

    // Owner PID change invalidates immediately even when window_id and bounds match.
    CHECK(filter_cache_lookup(101, other_pid, b1, 1500) == nil);
    CHECK(filter_cache_lookup(101, owner_pid, b1, 1500) == nil);
    filter_cache_store(101, owner_pid, f1, b1, 1600);
    CHECK(filter_cache_lookup(101, 0, b1, 1700) == nil);
    CHECK(filter_cache_lookup(101, owner_pid, b1, 1700) == nil);

    // Bounds move or resize invalidates immediately.
    filter_cache_store(101, owner_pid, f1, b1, 1800);
    CHECK(filter_cache_lookup(101, owner_pid, b1_moved, 2000) == nil);
    CHECK(filter_cache_lookup(101, owner_pid, b1, 2000) == nil);
    filter_cache_store(101, owner_pid, f1, b1, 2000);
    CHECK(filter_cache_lookup(101, owner_pid, b1_resized, 2500) == nil);
    CHECK(filter_cache_lookup(101, owner_pid, b1, 2500) == nil);

    // TTL expiry invalidates cleanly.
    filter_cache_store(101, owner_pid, f1, b1, 5000);
    CHECK(filter_cache_lookup(101, owner_pid, b1, 5000 + CAPTURE_FILTER_TTL_MS) == nil);
    CHECK(filter_cache_lookup(101, owner_pid, b1, 5000 + CAPTURE_FILTER_TTL_MS + 1) == nil);

    // Explicit error invalidation removes only the target window, and retry guard fires at most once.
    filter_cache_store(101, owner_pid, f1, b1, 10000);
    filter_cache_store(202, owner_pid, f2, b1, 10000);
    bool used_cached = true;
    CHECK(should_retry_cached_capture(&used_cached));
    CHECK(!used_cached);
    CHECK(!should_retry_cached_capture(&used_cached));
    filter_cache_invalidate(101);
    CHECK(filter_cache_lookup(101, owner_pid, b1, 10050) == nil);
    CHECK(filter_cache_lookup(202, owner_pid, b1, 10050) == f2);

    // Bounded LRU eviction: fill all 16 slots, touch slot 1 so slot 2 becomes LRU, insert 17th entry.
    forget_filter_cache();
    NSArray *filters = new_objects(CAPTURE_FILTER_CACHE_CAP + 1);
    for (uint32_t i = 0; i < CAPTURE_FILTER_CACHE_CAP; i++) {
        filter_cache_store(1000 + i, owner_pid, filters[i], b1, 20000);
    }
    // Touch window 1000 so window 1001 is least recently used.
    CHECK(filter_cache_lookup(1000, owner_pid, b1, 20010) == filters[0]);
    filter_cache_store(1000 + CAPTURE_FILTER_CACHE_CAP, owner_pid, filters[CAPTURE_FILTER_CACHE_CAP], b1, 20020);
    CHECK(filter_cache_lookup(1000, owner_pid, b1, 20030) == filters[0]);
    CHECK(filter_cache_lookup(1001, owner_pid, b1, 20030) == nil);
    CHECK(filter_cache_lookup(1000 + CAPTURE_FILTER_CACHE_CAP, owner_pid, b1, 20030) ==
          filters[CAPTURE_FILTER_CACHE_CAP]);
    forget_filter_cache();
}

typedef struct {
    uint64_t now;
    uint32_t read_attrs_calls;
    uint32_t copy_attr_children_calls;
    uint32_t copy_attr_visible_calls;
    uint32_t get_attr_count_calls;
} fake_walk_ctx_t;

static uint64_t fake_walk_clock_ms(void *ctx) {
    return ((fake_walk_ctx_t *)ctx)->now;
}

static bool fake_walk_is_element(id value, void *ctx) {
    (void)ctx;
    return [value isKindOfClass:[NSDictionary class]] && ((NSDictionary *)value)[@"fake_id"] != nil;
}

static AXError fake_walk_read_attrs(AXUIElementRef element, NSArray *names, uint64_t deadline,
                                    NSArray *__autoreleasing *values, void *ctx) {
    (void)deadline;
    fake_walk_ctx_t *fctx = (fake_walk_ctx_t *)ctx;
    fctx->read_attrs_calls++;
    NSDictionary *node = (__bridge NSDictionary *)element;
    NSNumber *err = node[@"read_attrs_err"];
    if (err && err.intValue != kAXErrorSuccess) {
        *values = nil;
        return (AXError)err.intValue;
    }
    NSMutableArray *out = [NSMutableArray arrayWithCapacity:names.count];
    for (NSString *name in names) {
        if ([name isEqualToString:(__bridge NSString *)kAXRoleAttribute]) {
            [out addObject:node[@"role"] ?: [NSNull null]];
        } else if ([name isEqualToString:(__bridge NSString *)kAXTitleAttribute]) {
            [out addObject:node[@"title"] ?: [NSNull null]];
        } else if ([name isEqualToString:(__bridge NSString *)kAXSelectedAttribute]) {
            [out addObject:node[@"selected"] ?: [NSNull null]];
        } else if ([name isEqualToString:(__bridge NSString *)kAXChildrenAttribute]) {
            [out addObject:node[@"batched_children"] ?: [NSNull null]];
        } else if ([name isEqualToString:(__bridge NSString *)kAXVisibleChildrenAttribute]) {
            [out addObject:node[@"batched_visible_children"] ?: [NSNull null]];
        } else {
            [out addObject:[NSNull null]];
        }
    }
    *values = out;
    return kAXErrorSuccess;
}

static AXError fake_walk_copy_actions(AXUIElementRef element, uint64_t deadline, NSArray *__autoreleasing *actions,
                                      void *ctx) {
    (void)deadline;
    (void)ctx;
    NSDictionary *node = (__bridge NSDictionary *)element;
    *actions = node[@"actions"] ?: @[];
    return kAXErrorSuccess;
}

static AXError fake_walk_copy_attr(AXUIElementRef element, CFStringRef attr, uint64_t deadline,
                                   id __autoreleasing *value, void *ctx) {
    (void)deadline;
    fake_walk_ctx_t *fctx = (fake_walk_ctx_t *)ctx;
    NSDictionary *node = (__bridge NSDictionary *)element;
    if (CFEqual(attr, kAXChildrenAttribute)) {
        fctx->copy_attr_children_calls++;
        NSNumber *err_num = node[@"copy_children_err"];
        AXError err = err_num ? (AXError)err_num.intValue
                              : (node[@"copy_children"] ? kAXErrorSuccess : kAXErrorNoValue);
        *value = (err == kAXErrorSuccess) ? node[@"copy_children"] : nil;
        return err;
    }
    if (CFEqual(attr, kAXVisibleChildrenAttribute)) {
        fctx->copy_attr_visible_calls++;
        NSNumber *err_num = node[@"copy_visible_children_err"];
        AXError err = err_num ? (AXError)err_num.intValue
                              : (node[@"copy_visible_children"] ? kAXErrorSuccess : kAXErrorNoValue);
        *value = (err == kAXErrorSuccess) ? node[@"copy_visible_children"] : nil;
        return err;
    }
    *value = nil;
    return kAXErrorAttributeUnsupported;
}

static AXError fake_walk_get_attr_count(AXUIElementRef element, CFStringRef attr, uint64_t deadline, CFIndex *count,
                                        void *ctx) {
    (void)deadline;
    fake_walk_ctx_t *fctx = (fake_walk_ctx_t *)ctx;
    fctx->get_attr_count_calls++;
    NSDictionary *node = (__bridge NSDictionary *)element;
    if (CFEqual(attr, kAXChildrenAttribute)) {
        NSNumber *err_num = node[@"children_count_err"];
        AXError err = err_num ? (AXError)err_num.intValue
                              : (node[@"children_count"] ? kAXErrorSuccess : kAXErrorNoValue);
        *count = (err == kAXErrorSuccess) ? [node[@"children_count"] integerValue] : 0;
        return err;
    }
    *count = 0;
    return kAXErrorAttributeUnsupported;
}

static NSString *fake_walk_read_value(AXUIElementRef element, int64_t characters, uint64_t deadline, bool *cut,
                                      void *ctx) {
    (void)element;
    (void)characters;
    (void)deadline;
    (void)ctx;
    if (cut) *cut = false;
    return nil;
}

static ax_walk_ops_t make_fake_walk_ops(fake_walk_ctx_t *ctx) {
    ax_walk_ops_t ops = {
        .clock_ms = fake_walk_clock_ms,
        .is_element = fake_walk_is_element,
        .read_attrs = fake_walk_read_attrs,
        .copy_actions = fake_walk_copy_actions,
        .copy_attr = fake_walk_copy_attr,
        .get_attr_count = fake_walk_get_attr_count,
        .read_value = fake_walk_read_value,
        .ctx = ctx,
    };
    return ops;
}

static NSMutableDictionary *make_fake_node(uint64_t *next_id, NSString *role, NSString *title) {
    NSMutableDictionary *node = [NSMutableDictionary dictionary];
    node[@"fake_id"] = @((*next_id)++);
    node[@"role"] = role;
    if (title) node[@"title"] = title;
    return node;
}

static id make_fake_ax_error(AXError err) {
    AXValueRef ref = AXValueCreate(kAXValueAXErrorType, &err);
    return ref ? CFBridgingRelease(ref) : [NSNull null];
}

static int32_t run_fake_walk(id root, uint32_t node_budget, uint32_t depth_budget, dracua_macos_ax_stats_t *stats,
                             fake_walk_ctx_t *ctx) {
    memset(stats, 0, sizeof *stats);
    memset(ctx, 0, sizeof *ctx);
    ctx->now = 1000;
    dracua_macos_ax_req_t req = {
        .pid = 4242,
        .node_budget = node_budget,
        .depth_budget = depth_budget,
        .time_budget_ms = 500,
        .window_id = 777,
    };
    ax_walk_ops_t ops = make_fake_walk_ops(ctx);
    NSMutableData *out = [NSMutableData data];
    return walk_from_root(root, &req, stats, out, ctx->now, &ops);
}

static void v013_walk_from_root_child_honesty(void) {
    forget_everything();
    uint64_t next_id = 1;
    dracua_macos_ax_stats_t stats;
    fake_walk_ctx_t ctx;

    // Case 1: Opus R2 exact repro: AXWindow -> AXScrollArea -> child, empty AXVisibleChildren,
    // fallback AXChildren returns kAXErrorCannotComplete.
    {
        NSMutableDictionary *child = make_fake_node(&next_id, @"AXTable", @"Messages");
        child[@"batched_visible_children"] = @[];
        child[@"copy_children_err"] = @(kAXErrorCannotComplete);
        NSMutableDictionary *scroll = make_fake_node(&next_id, @"AXScrollArea", nil);
        scroll[@"batched_children"] = @[ child ];
        NSMutableDictionary *win = make_fake_node(&next_id, @"AXWindow", @"Main");
        win[@"batched_children"] = @[ scroll ];

        CHECK(run_fake_walk(win, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
        CHECK(stats.nodes_visited == 3);
        CHECK(stats.nodes_pending == 1);
        CHECK(stats.truncated == 1);
        CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_UNRESPONSIVE);
    }

    // Case 2: Same tree with fallback AXChildren returning kAXErrorFailure and kAXErrorInvalidUIElement.
    {
        const AXError errs[2] = {kAXErrorFailure, kAXErrorInvalidUIElement};
        for (size_t i = 0; i < 2; i++) {
            NSMutableDictionary *child = make_fake_node(&next_id, @"AXTable", @"List");
            child[@"batched_visible_children"] = @[];
            child[@"copy_children_err"] = @(errs[i]);
            NSMutableDictionary *scroll = make_fake_node(&next_id, @"AXScrollArea", nil);
            scroll[@"batched_children"] = @[ child ];
            NSMutableDictionary *win = make_fake_node(&next_id, @"AXWindow", @"Main");
            win[@"batched_children"] = @[ scroll ];

            CHECK(run_fake_walk(win, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
            CHECK(stats.nodes_visited == 3);
            CHECK(stats.nodes_pending == 1);
            CHECK(stats.truncated == 1);
            CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_UNRESPONSIVE);
        }
    }

    // Case 3: Same tree with fallback AXChildren returning kAXErrorNoValue and kAXErrorAttributeUnsupported.
    {
        const AXError errs[2] = {kAXErrorNoValue, kAXErrorAttributeUnsupported};
        for (size_t i = 0; i < 2; i++) {
            NSMutableDictionary *child = make_fake_node(&next_id, @"AXTable", @"Empty");
            child[@"batched_visible_children"] = @[];
            child[@"copy_children_err"] = @(errs[i]);
            NSMutableDictionary *scroll = make_fake_node(&next_id, @"AXScrollArea", nil);
            scroll[@"batched_children"] = @[ child ];
            NSMutableDictionary *win = make_fake_node(&next_id, @"AXWindow", @"Main");
            win[@"batched_children"] = @[ scroll ];

            CHECK(run_fake_walk(win, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
            CHECK(stats.nodes_visited == 3);
            CHECK(stats.nodes_pending == 0);
            CHECK(stats.truncated == 0);
            CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_NONE);
        }
    }

    // Case 4: Opus R1 repro: AXWindow -> AXScrollArea -> AXTable, empty AXVisibleChildren,
    // fallback AXChildren returns 52 AXRows; rows must not issue redundant fallback AXChildren calls.
    {
        NSMutableArray *rows = [NSMutableArray arrayWithCapacity:52];
        for (int i = 0; i < 52; i++) {
            NSMutableDictionary *row = make_fake_node(&next_id, @"AXRow", @"Row");
            row[@"batched_children"] = @[];
            row[@"batched_visible_children"] = make_fake_ax_error(kAXErrorAttributeUnsupported);
            row[@"copy_children"] = @[];
            [rows addObject:row];
        }
        NSMutableDictionary *table = make_fake_node(&next_id, @"AXTable", @"Inbox");
        table[@"batched_visible_children"] = @[];
        table[@"copy_children"] = rows;
        NSMutableDictionary *scroll = make_fake_node(&next_id, @"AXScrollArea", nil);
        scroll[@"batched_children"] = @[ table ];
        NSMutableDictionary *win = make_fake_node(&next_id, @"AXWindow", @"Mail");
        win[@"batched_children"] = @[ scroll ];

        CHECK(run_fake_walk(win, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
        CHECK(stats.nodes_visited == 55);
        CHECK(stats.nodes_pending == 0);
        CHECK(stats.truncated == 0);
        CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_NONE);
        CHECK(ctx.copy_attr_children_calls == 1);
    }

    // Case 5: Partial AXVisibleChildren (7 visible of 52 total rows).
    {
        NSMutableArray *vis_rows = [NSMutableArray arrayWithCapacity:7];
        for (int i = 0; i < 7; i++) {
            NSMutableDictionary *row = make_fake_node(&next_id, @"AXRow", @"Row");
            row[@"batched_children"] = @[];
            [vis_rows addObject:row];
        }
        NSMutableDictionary *table = make_fake_node(&next_id, @"AXTable", @"Inbox");
        table[@"batched_visible_children"] = vis_rows;
        table[@"children_count"] = @52;
        NSMutableDictionary *scroll = make_fake_node(&next_id, @"AXScrollArea", nil);
        scroll[@"batched_children"] = @[ table ];
        NSMutableDictionary *win = make_fake_node(&next_id, @"AXWindow", @"Mail");
        win[@"batched_children"] = @[ scroll ];

        CHECK(run_fake_walk(win, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
        CHECK(stats.nodes_visited == 10);
        CHECK(stats.nodes_pending == 45);
        CHECK(stats.truncated == 1);
        CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_NODES);
    }

    // Case 6: Every child visible (7 of 7).
    {
        NSMutableArray *vis_rows = [NSMutableArray arrayWithCapacity:7];
        for (int i = 0; i < 7; i++) {
            NSMutableDictionary *row = make_fake_node(&next_id, @"AXRow", @"Row");
            row[@"batched_children"] = @[];
            [vis_rows addObject:row];
        }
        NSMutableDictionary *table = make_fake_node(&next_id, @"AXTable", @"Small");
        table[@"batched_visible_children"] = vis_rows;
        table[@"children_count"] = @7;
        NSMutableDictionary *scroll = make_fake_node(&next_id, @"AXScrollArea", nil);
        scroll[@"batched_children"] = @[ table ];
        NSMutableDictionary *win = make_fake_node(&next_id, @"AXWindow", @"Mail");
        win[@"batched_children"] = @[ scroll ];

        CHECK(run_fake_walk(win, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
        CHECK(stats.nodes_visited == 10);
        CHECK(stats.nodes_pending == 0);
        CHECK(stats.truncated == 0);
        CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_NONE);
    }

    // Case 7: get_attr_count returning kAXErrorCannotComplete on a visible list fails closed.
    {
        NSMutableArray *vis_rows = [NSMutableArray arrayWithCapacity:2];
        for (int i = 0; i < 2; i++) {
            NSMutableDictionary *row = make_fake_node(&next_id, @"AXRow", @"Row");
            row[@"batched_children"] = @[];
            [vis_rows addObject:row];
        }
        NSMutableDictionary *table = make_fake_node(&next_id, @"AXTable", @"Stalled");
        table[@"batched_visible_children"] = vis_rows;
        table[@"children_count_err"] = @(kAXErrorCannotComplete);
        NSMutableDictionary *scroll = make_fake_node(&next_id, @"AXScrollArea", nil);
        scroll[@"batched_children"] = @[ table ];
        NSMutableDictionary *win = make_fake_node(&next_id, @"AXWindow", @"Mail");
        win[@"batched_children"] = @[ scroll ];

        CHECK(run_fake_walk(win, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
        CHECK(stats.nodes_visited == 5);
        CHECK(stats.nodes_pending == 1);
        CHECK(stats.truncated == 1);
        CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_UNRESPONSIVE);
    }

    // Case 8: Batched AXValue(kAXValueAXErrorType, kAXErrorCannotComplete) in v[ATTR_CHILDREN]
    // on both a normal node and a role_prefers_visible_children node.
    {
        // Normal node (Mode 4).
        NSMutableDictionary *pane = make_fake_node(&next_id, @"AXGroup", @"Pane");
        pane[@"batched_children"] = make_fake_ax_error(kAXErrorCannotComplete);
        NSMutableDictionary *win = make_fake_node(&next_id, @"AXWindow", @"Main");
        win[@"batched_children"] = @[ pane ];

        CHECK(run_fake_walk(win, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
        CHECK(stats.nodes_visited == 2);
        CHECK(stats.nodes_pending == 1);
        CHECK(stats.truncated == 1);
        CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_UNRESPONSIVE);

        // role_prefers_visible_children node directly under AXWindow (Mode 3, no visible children).
        NSMutableDictionary *table = make_fake_node(&next_id, @"AXTable", @"DirectTable");
        table[@"copy_visible_children_err"] = @(kAXErrorNoValue);
        table[@"batched_children"] = make_fake_ax_error(kAXErrorCannotComplete);
        NSMutableDictionary *win2 = make_fake_node(&next_id, @"AXWindow", @"Main2");
        win2[@"batched_children"] = @[ table ];

        CHECK(run_fake_walk(win2, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
        CHECK(stats.nodes_visited == 2);
        CHECK(stats.nodes_pending == 1);
        CHECK(stats.truncated == 1);
        CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_UNRESPONSIVE);

        // role_prefers_visible_children node with visible children and batched AXError on full children (Mode 3).
        NSMutableDictionary *row = make_fake_node(&next_id, @"AXRow", @"Row");
        row[@"batched_children"] = @[];
        NSMutableDictionary *table2 = make_fake_node(&next_id, @"AXTable", @"DirectTableVis");
        table2[@"copy_visible_children"] = @[ row ];
        table2[@"batched_children"] = make_fake_ax_error(kAXErrorCannotComplete);
        NSMutableDictionary *win3 = make_fake_node(&next_id, @"AXWindow", @"Main3");
        win3[@"batched_children"] = @[ table2 ];

        CHECK(run_fake_walk(win3, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
        CHECK(stats.nodes_visited == 3);
        CHECK(stats.nodes_pending == 1);
        CHECK(stats.truncated == 1);
        CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_UNRESPONSIVE);
    }

    // Case 9: Lazy menu item: closed (selected == false) does not fetch children; open (selected == true)
    // with kAXErrorCannotComplete marks unresponsive truncation.
    {
        NSMutableDictionary *closed_item = make_fake_node(&next_id, @"AXMenuItem", @"File");
        closed_item[@"selected"] = @NO;
        closed_item[@"copy_children_err"] = @(kAXErrorCannotComplete);
        NSMutableDictionary *bar = make_fake_node(&next_id, @"AXMenuBar", nil);
        bar[@"batched_children"] = @[ closed_item ];
        NSMutableDictionary *win = make_fake_node(&next_id, @"AXWindow", @"App");
        win[@"batched_children"] = @[ bar ];

        CHECK(run_fake_walk(win, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
        CHECK(stats.nodes_visited == 3);
        CHECK(stats.nodes_pending == 0);
        CHECK(stats.truncated == 0);
        CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_NONE);
        CHECK(ctx.copy_attr_children_calls == 0);

        NSMutableDictionary *open_item = make_fake_node(&next_id, @"AXMenuItem", @"File");
        open_item[@"selected"] = @YES;
        open_item[@"copy_children_err"] = @(kAXErrorCannotComplete);
        NSMutableDictionary *bar2 = make_fake_node(&next_id, @"AXMenuBar", nil);
        bar2[@"batched_children"] = @[ open_item ];
        NSMutableDictionary *win2 = make_fake_node(&next_id, @"AXWindow", @"App");
        win2[@"batched_children"] = @[ bar2 ];

        CHECK(run_fake_walk(win2, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
        CHECK(stats.nodes_visited == 3);
        CHECK(stats.nodes_pending == 1);
        CHECK(stats.truncated == 1);
        CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_UNRESPONSIVE);
        CHECK(ctx.copy_attr_children_calls == 1);
    }

    // Case 10: 3 consecutive fetch_node_children timeouts trigger UNRESPONSIVE_LIMIT early exit
    // with remaining queued nodes left in nodes_pending.
    {
        NSMutableArray *tables = [NSMutableArray arrayWithCapacity:5];
        for (int i = 0; i < 5; i++) {
            NSMutableDictionary *t = make_fake_node(&next_id, @"AXTable", [NSString stringWithFormat:@"T%d", i]);
            t[@"batched_visible_children"] = @[];
            t[@"copy_children_err"] = @(kAXErrorCannotComplete);
            [tables addObject:t];
        }
        NSMutableDictionary *scroll = make_fake_node(&next_id, @"AXScrollArea", nil);
        scroll[@"batched_children"] = tables;
        NSMutableDictionary *win = make_fake_node(&next_id, @"AXWindow", @"Hung");
        win[@"batched_children"] = @[ scroll ];

        CHECK(run_fake_walk(win, 400, 32, &stats, &ctx) == DRACUA_MACOS_OK);
        CHECK(stats.nodes_visited == 5); // win + scroll + first 3 tables; tables 3 and 4 remain queued.
        CHECK(stats.nodes_pending == 5); // 3 skipped child fetches + 2 unvisited queued tables.
        CHECK(stats.truncated == 1);
        CHECK(stats.truncation_reason == DRACUA_MACOS_TRUNCATED_UNRESPONSIVE);
    }

    forget_everything();
}

static bool approx_eq(double a, double b) { return fabs(a - b) < 1e-6; }

static CGImageRef make_test_cgimage_16x16(void) {
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    if (!cs) return NULL;
    CGContextRef ctx = CGBitmapContextCreate(NULL, 16, 16, 8, 16 * 4, cs,
                                             (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs);
    if (!ctx) return NULL;
    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return img;
}

static BOOL test_ocr_perform_yes(VNImageRequestHandler *handler, VNRecognizeTextRequest *req, NSError **error) {
    (void)handler;
    (void)req;
    if (error) *error = nil;
    return YES;
}

static BOOL test_ocr_perform_no(VNImageRequestHandler *handler, VNRecognizeTextRequest *req, NSError **error) {
    (void)handler;
    (void)req;
    if (error) *error = [NSError errorWithDomain:@"dracua.test" code:1 userInfo:nil];
    return NO;
}

static void v02_vision_ocr_abi7(void) {
    CHECK(DRACUA_MACOS_ABI_VERSION == 8);
    CHECK(dracua_macos_abi_version() == 8);
    CHECK(ocr_clamp_boxes(0) == OCR_DEFAULT_MAX_BOXES);
    CHECK(ocr_clamp_boxes(50) == 50);
    CHECK(ocr_clamp_boxes(99999) == OCR_MAX_BOXES_CAP);

    // Coordinate Y-flip: Vision bottom-left normalized [0,1] -> top-left logical_screen points.
    CGRect main_win = CGRectMake(100.0, 200.0, 800.0, 600.0);
    CGRect out = CGRectZero;
    // Top-left corner in Vision: (x=0, y=0.9, w=0.2, h=0.1) -> (100, 200, 160, 60).
    CHECK(ocr_vision_box_to_logical(CGRectMake(0.0, 0.9, 0.2, 0.1), main_win, &out));
    CHECK(approx_eq(out.origin.x, 100.0) && approx_eq(out.origin.y, 200.0));
    CHECK(approx_eq(out.size.width, 160.0) && approx_eq(out.size.height, 60.0));
    // Bottom-right corner in Vision: (x=0.8, y=0.0, w=0.2, h=0.1) -> (740, 740, 160, 60).
    CHECK(ocr_vision_box_to_logical(CGRectMake(0.8, 0.0, 0.2, 0.1), main_win, &out));
    CHECK(approx_eq(out.origin.x, 740.0) && approx_eq(out.origin.y, 740.0));
    CHECK(approx_eq(out.size.width, 160.0) && approx_eq(out.size.height, 60.0));
    // Center on negative-origin secondary display: (-1280, -400, 800, 600).
    CGRect neg_win = CGRectMake(-1280.0, -400.0, 800.0, 600.0);
    CHECK(ocr_vision_box_to_logical(CGRectMake(0.25, 0.25, 0.5, 0.5), neg_win, &out));
    CHECK(approx_eq(out.origin.x, -1080.0) && approx_eq(out.origin.y, -250.0));
    CHECK(approx_eq(out.size.width, 400.0) && approx_eq(out.size.height, 300.0));
    // Reject invalid/non-finite/zero boxes and frames.
    CHECK(!ocr_vision_box_to_logical(CGRectMake(0.0, 0.0, 0.0, 0.1), main_win, &out));
    CHECK(!ocr_vision_box_to_logical(CGRectMake(NAN, 0.0, 0.2, 0.1), main_win, &out));
    CHECK(!ocr_vision_box_to_logical(CGRectMake(0.0, 0.0, 0.2, 0.1), CGRectMake(0, 0, 0, 600), &out));
    CHECK(!ocr_vision_box_to_logical(CGRectMake(0.0, 0.0, 0.2, 0.1), main_win, NULL));

    // JSON escaping, >512-byte text truncation, max_bytes cap, and buffer-too-small semantics.
    NSMutableData *json = [NSMutableData data];
    put(json, "[");
    bool first = true;
    CHECK(ocr_append_box_json(json, &first, @"Save \"Now\"\n\\ok", CGRectMake(10, 20, 80, 24), 0.95, 4096));
    NSMutableString *huge = [NSMutableString stringWithCapacity:700];
    for (int i = 0; i < 600; i++) [huge appendString:@"A"];
    CHECK(ocr_append_box_json(json, &first, huge, CGRectMake(10, 50, 200, 24), 1.5, 4096));
    // Tight byte cap refuses the next box without corrupting JSON.
    CHECK(!ocr_append_box_json(json, &first, @"Overflow", CGRectMake(0, 0, 10, 10), 0.5, json.length + 5));
    put(json, "]");
    NSArray<NSDictionary *> *parsed = [NSJSONSerialization JSONObjectWithData:json options:0 error:NULL];
    CHECK(parsed.count == 2);
    CHECK([parsed[0][@"text"] isEqualToString:@"Save \"Now\"\n\\ok"]);
    CHECK(approx_eq([parsed[0][@"x"] doubleValue], 10.0) && approx_eq([parsed[0][@"y"] doubleValue], 20.0));
    CHECK(((NSString *)parsed[1][@"text"]).length == TEXT_CAP_BYTES);
    CHECK(approx_eq([parsed[1][@"confidence"] doubleValue], 1.0));
    // Buffer-too-small size query leaves tiny buffer untouched.
    uint8_t tiny[4] = {9, 9, 9, 9};
    CHECK(copy_out(json, NULL, 0) == DRACUA_MACOS_ERR_BUFFER_TOO_SMALL);
    CHECK(copy_out(json, tiny, sizeof tiny) == DRACUA_MACOS_ERR_BUFFER_TOO_SMALL);
    CHECK(tiny[0] == 9 && tiny[3] == 9);

    // Invalid-arg checks reject before touching permissions or live windows.
    uint64_t written = 77;
    CHECK(dracua_macos_ocr_window(1, 1280, 200, 1000, tiny, sizeof tiny, NULL) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(dracua_macos_ocr_window(1, 1280, 200, 1000, NULL, 8, &written) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(written == 0);
    CHECK(dracua_macos_ocr_window(0, 1280, 200, 1000, tiny, sizeof tiny, &written) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(dracua_macos_ocr_window((uint64_t)UINT32_MAX + 1, 1280, 200, 1000, tiny, sizeof tiny, &written) ==
          DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(dracua_macos_ocr_window(1, 1280, 200, 0, tiny, sizeof tiny, &written) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(dracua_macos_ocr_window(1, 1280, 200, 60001, tiny, sizeof tiny, &written) == DRACUA_MACOS_ERR_INVALID_ARG);

    // Vision request configuration and ocr_recognize_image_json argument validation (ASan/UBSan safe,
    // zero live desktop/permissions and zero ANE/CoreML runtime hang).
    VNRecognizeTextRequest *req = ocr_make_request();
    CHECK(req != nil);
    CHECK(req.recognitionLevel == VNRequestTextRecognitionLevelFast);
    CHECK(req.usesLanguageCorrection == NO);
    NSMutableData *ocr_out = nil;
    CHECK(ocr_recognize_image_json(NULL, req, main_win, 10, 0, &ocr_out) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(ocr_recognize_image_json(NULL, nil, main_win, 10, 0, &ocr_out) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(ocr_recognize_image_json(NULL, req, CGRectZero, 10, 0, &ocr_out) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(ocr_recognize_image_json(NULL, req, main_win, 10, 0, NULL) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(ocr_out == nil);
    [req cancel];

    // B1 regression test: run_ocr_job success path under ASan+UBSan with __strong out-parameter.
    {
        g_ocr_perform_hook = test_ocr_perform_yes;
        CGImageRef img = make_test_cgimage_16x16();
        CHECK(img != NULL);
        ocr_job *job = calloc(1, sizeof *job);
        CHECK(job != NULL);
        atomic_init(&job->refs, 2);
        atomic_init(&job->settled, 0);
        job->done = dispatch_semaphore_create(0);
        job->req = ocr_make_request();
        job->image = img;
        job->win_frame = main_win;
        job->max_boxes = 10;
        job->deadline_ms = now_ms() + 5000;
        run_ocr_job(job);
        CHECK(job->status == DRACUA_MACOS_OK);
        CHECK(job->json != NULL);
        if (job->json) {
            NSData *data = (__bridge NSData *)job->json;
            NSString *s = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
            CHECK([s isEqualToString:@"[]"]);
        }
        release_ocr_job(job);
        g_ocr_perform_hook = NULL;
    }

    // run_ocr_job error path: perform hook returning NO yields DRACUA_MACOS_ERR_CAPTURE_UNAVAILABLE.
    {
        g_ocr_perform_hook = test_ocr_perform_no;
        CGImageRef img = make_test_cgimage_16x16();
        CHECK(img != NULL);
        ocr_job *job = calloc(1, sizeof *job);
        CHECK(job != NULL);
        atomic_init(&job->refs, 2);
        atomic_init(&job->settled, 0);
        job->done = dispatch_semaphore_create(0);
        job->req = ocr_make_request();
        job->image = img;
        job->win_frame = main_win;
        job->max_boxes = 10;
        job->deadline_ms = now_ms() + 5000;
        run_ocr_job(job);
        CHECK(job->status == DRACUA_MACOS_ERR_CAPTURE_UNAVAILABLE);
        CHECK(job->json == NULL);
        release_ocr_job(job);
        g_ocr_perform_hook = NULL;
    }

    // Single-flight guard: concurrent dracua_macos_ocr_window refuses immediately with CAPTURE_TIMEOUT
    // without touching permissions or spawning threads, and run_ocr_job clears g_ocr_in_flight on exit.
    {
        atomic_store(&g_ocr_in_flight, 1);
        uint64_t sf_written = 99;
        CHECK(dracua_macos_ocr_window(1, 1280, 200, 1000, tiny, sizeof tiny, &sf_written) ==
              DRACUA_MACOS_ERR_CAPTURE_TIMEOUT);
        CHECK(sf_written == 0);
        CHECK(atomic_load(&g_ocr_in_flight) == 1);

        g_ocr_perform_hook = test_ocr_perform_yes;
        CGImageRef img = make_test_cgimage_16x16();
        CHECK(img != NULL);
        ocr_job *job = calloc(1, sizeof *job);
        CHECK(job != NULL);
        atomic_init(&job->refs, 2);
        atomic_init(&job->settled, 0);
        job->done = dispatch_semaphore_create(0);
        job->req = ocr_make_request();
        job->image = img;
        job->win_frame = main_win;
        job->max_boxes = 10;
        job->deadline_ms = now_ms() + 5000;
        run_ocr_job(job);
        CHECK(job->status == DRACUA_MACOS_OK);
        CHECK(atomic_load(&g_ocr_in_flight) == 0);
        release_ocr_job(job);
        g_ocr_perform_hook = NULL;
    }
}

static void v02_focus_window_abi8(void) {
    CHECK(DRACUA_MACOS_ABI_VERSION == 8);
    CHECK(dracua_macos_abi_version() == 8);
    // Reject invalid pid / window_id before touching permissions or live apps.
    CHECK(dracua_macos_focus_window(0, 1) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(dracua_macos_focus_window(-1, 1) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(dracua_macos_focus_window(1, 0) == DRACUA_MACOS_ERR_INVALID_ARG);
    CHECK(dracua_macos_focus_window(1, (uint64_t)UINT32_MAX + 1ull) == DRACUA_MACOS_ERR_INVALID_ARG);
}

int main(void) {
    @autoreleasepool {
        labels_follow_what_names_an_element();
        ids_stay_with_their_element();
        twins_get_their_own_numbers();
        swapped_twins_are_a_change();
        compacting_keeps_live_ids_and_retires_old_ones();
        a_lost_slot_never_repeats_its_ids();
        counters_may_wrap_around();
        own_presses_are_not_a_person();
        a_person_beside_dracua_is_seen();
        presses_macos_does_not_count_hide_nobody();
        more_sends_do_not_hide_a_person_for_longer();
        own_presses_are_taken_out_for_every_window();
        every_event_is_marked_and_counted();
        real_input_reaches_only_the_window_in_front();
        a_frame_must_be_finite_and_have_a_size();
        letters_follow_the_layout();
        the_layout_in_use_gives_one_answer_on_any_thread();
        chromium_and_electron_manual_ax_helpers();
        ax_timeout_is_raised_for_real_apps();
        empty_layout_axgroup_collapse_and_cycles();
        abi5_edge_tolerance_and_symbol_keys();
        v013_ax_speed_and_abi6();
        v013_capture_filter_cache();
        v013_walk_from_root_child_honesty();
        v02_vision_ocr_abi7();
        v02_focus_window_abi8();
    }
    printf("%d shim checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
