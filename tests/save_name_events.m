// Local, opt-in AppKit fixture for graph_window_bench.te. No global events.
// clang -fobjc-arc -dynamiclib -framework AppKit tests/save_name_events.m -o dist/save_name_events.dylib
#import <AppKit/AppKit.h>
#include <time.h>

static NSUInteger step;
static BOOL pending;
static uint64_t start;
static int base;
static BOOL sending;
static BOOL viewer;
static BOOL profile;
static uint64_t cpuStart;
static uint64_t interval = 4;

// The probe's NSWindow can receive unrelated events while it is visible.
// Tag synchronous deliveries from this fixture, never global keyboard input.
int ap_save_name_sending(void) {
    return sending ? (int)step : 0;
}

static NSWindow *probeWindow(void) {
    NSString *title = viewer ? @"Апертура" : @"Aperture input test";
    for (NSWindow *window in NSApp.windows) {
        if ([window.title isEqualToString:title]) return window;
    }
    return nil;
}

static void key(NSWindow *window, NSString *text, unsigned short code, NSUInteger modifiers) {
    for (NSUInteger type = NSEventTypeKeyDown; type <= NSEventTypeKeyUp; type++) {
        NSEvent *event = [NSEvent keyEventWithType:type location:NSZeroPoint modifierFlags:modifiers
            timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:window.windowNumber
            context:nil characters:text charactersIgnoringModifiers:text isARepeat:NO keyCode:code];
        [window sendEvent:event];
    }
}

// Trigger the next stroke only after the previous one has been painted.
// The final marked text and replacement exercise the macOS input client.
int ap_save_name_frame(int length) {
    if (pending) return 0;
    if (step) {
        fprintf(stderr, "%s %lu %llu\n", viewer ? "KEYVALUE" : "KEYPAINT", (unsigned long)step,
            (unsigned long long)((clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start) / 1000));
    }
    if (!step) base = length;
    if (step <= 40 && length != base + (int)(step <= 24 ? step : 48 - step)) {
        fprintf(stderr, "Unexpected name length %d after key %lu\n", length, (unsigned long)step);
        return -1;
    }
    if (profile && step) {
        NSWindow *view = probeWindow();
        fprintf(stderr, "KEYPROFILE %lu %d %d %d %d %llu\n", (unsigned long)step,
            (int)NSApp.active, (int)view.isKeyWindow, (int)view.isVisible,
            !!(view.occlusionState & NSWindowOcclusionStateVisible),
            (unsigned long long)((clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - cpuStart) / 1000));
    }
    if (step == 43) return 1;
    NSWindow *window = probeWindow();
    if (!window) return -1;
    pending = YES;
    const uint64_t delay = (step ? interval : (viewer ? 40 : 350)) * NSEC_PER_MSEC;
    const uint64_t due = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + delay;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delay), dispatch_get_main_queue(), ^{
        step++;
        sending = YES;
        start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (profile) cpuStart = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
        if (step <= 24) key(window, @"x", 7, 0);
        else if (step <= 40) key(window, @"\x7f", 51, 0);
        else if (step == 41) key(window, @"a", 0, NSEventModifierFlagCommand);
        else if (step == 42) [(id<NSTextInputClient>)window.firstResponder setMarkedText:@"Зв" selectedRange:NSMakeRange(2, 0)
            replacementRange:NSMakeRange(NSNotFound, 0)];
        else [(id<NSTextInputClient>)window.firstResponder insertText:@"Звёзды" replacementRange:NSMakeRange(NSNotFound, 0)];
        fprintf(stderr, "KEYSEND %lu %llu\n", (unsigned long)step,
            (unsigned long long)((clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start) / 1000));
        if (viewer) fprintf(stderr, "KEYLATE %lu %llu\n", (unsigned long)step,
            (unsigned long long)(start > due ? (start - due) / 1000 : 0));
        sending = NO;
        pending = NO;
    });
    return 0;
}

// The full viewer runs its own display loop. Observe its accessible controls
// in this process only. A KEYVALUE interval includes the timer polling delay.
static id control(id object, NSString *role, NSString *label, int depth) {
    if (!object || depth > 8) return nil;
    if ([object respondsToSelector:@selector(accessibilityRole)] &&
        [[object accessibilityRole] isEqualToString:role] &&
        ([[object accessibilityLabel] isEqualToString:label] ||
         [[object accessibilityTitle] isEqualToString:label])) return object;
    if ([object respondsToSelector:@selector(accessibilityChildren)]) {
        for (id child in [object accessibilityChildren]) {
            id found = control(child, role, label, depth + 1);
            if (found) return found;
        }
    }
    return nil;
}

int ap_viewer_save_begin(const char *directory) {
    if (!directory || setenv("APERTURE_HOME", directory, 1) != 0) return 0;
    viewer = YES;
    // A slow accessibility poll can reflect window occlusion or host scheduling.
    // Include both the AppKit state and CPU time on the event thread if requested.
    profile = getenv("APERTURE_BENCH_PROFILE") != NULL;
    // Default to a stress test. Set 33 for key repeat or 100 for ordinary typing.
    const char *pace = getenv("APERTURE_BENCH_INTERVAL_MS");
    if (pace) {
        char *end = NULL;
        unsigned long value = strtoul(pace, &end, 10);
        if (end == pace || *end || value > 250) return 0;
        interval = value;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        __block int stage = 0;
        const double deadline = NSProcessInfo.processInfo.systemUptime + 20;
        // Set APERTURE_BENCH_SETTLE for a control run after the graph has settled.
        __block double openAt = 0;
        const BOOL settle = getenv("APERTURE_BENCH_SETTLE") != NULL;
        [NSTimer scheduledTimerWithTimeInterval:0.003 repeats:YES block:^(NSTimer *timer) {
            NSWindow *window = probeWindow();
            if (NSProcessInfo.processInfo.systemUptime > deadline) {
                id active = control(window.contentView, NSAccessibilityTextFieldRole, @"Название проекта", 0);
                fprintf(stderr, "Viewer timeout at stage %d, edit %lu, window %d, field %d, focus %d, length %lu\n",
                    stage, (unsigned long)step, window != nil, active != nil, [active isAccessibilityFocused],
                    (unsigned long)[[active accessibilityValue] length]);
                [timer invalidate];
                [window performClose:nil];
                return;
            }
            if (!window || pending) return;
            if (stage == 0) {
                if (![window.contentView.accessibilityChildren count]) return;
                if (settle) {
                    if (openAt == 0) openAt = NSProcessInfo.processInfo.systemUptime + 2.5;
                    if (NSProcessInfo.processInfo.systemUptime < openAt) return;
                }
                stage = 1;
                key(window, @"s", 1, NSEventModifierFlagCommand);
                return;
            }
            id field = control(window.contentView, NSAccessibilityTextFieldRole, @"Название проекта", 0);
            if (stage == 3) {
                if (!field) { [timer invalidate]; [window performClose:nil]; }
                return;
            }
            if (!field) return;
            if (stage == 1) {
                if (![[field accessibilityValue] isEqual:@"Орион"]) return;
                [field setAccessibilityFocused:YES];
                stage = 2;
                return;
            }
            if (![field isAccessibilityFocused]) return;
            NSString *value = [field accessibilityValue];
            if (step >= 1 && step <= 40 && value.length != base + (step <= 24 ? step : 48 - step)) return;
            if (step == 43 && ![value isEqualToString:@"Звёзды"]) return;
            int result = ap_save_name_frame((int)value.length);
            if (result == 1) {
                id save = control(window.contentView, NSAccessibilityButtonRole, @"Сохранить", 0);
                if (save && [save accessibilityPerformPress]) { stage = 3; return; }
            }
            if (result != 0) {
                fprintf(stderr, "Could not complete the viewer test\n");
                [timer invalidate];
                [window performClose:nil];
            }
        }];
    });
    return 1;
}

// Schedule only a snapshot of the isolated regression-test window. No screen
// recording permission or pixels from other apps or documents are involved.
int ap_test_snapshot(void) {
    const char *path = getenv("APERTURE_TEST_SNAPSHOT");
    if (!path || !*path) return 0;
    NSString *target = [NSString stringWithUTF8String:path];
    dispatch_async(dispatch_get_main_queue(), ^{
        for (NSWindow *window in NSApp.windows) {
            if (![window.title isEqualToString:@"Aperture · tone test"]) continue;
            NSView *view = window.contentView;
            NSBitmapImageRep *bitmap = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
            if (!bitmap) return;
            [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
            NSData *png = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            [png writeToFile:target atomically:YES];
            return;
        }
    });
    return 1;
}
