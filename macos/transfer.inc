#import <objc/runtime.h>
#include "../src/native/transfer.h"

#ifndef AP_TRANSFER_BOARD
#define AP_TRANSFER_BOARD NSPasteboard.generalPasteboard
#endif

static NSPasteboardType const APGraphTicket = @"dev.movpushmov.aperture.selection";
static __weak NSView *apDropView;
static char *apTransferBytes;
static NSMutableArray<NSString *> *apPendingDrops;
static BOOL apDropHover;
static BOOL apReportedHover;

static BOOL apLocalFile(NSURL *url) {
    NSString *host = url.host.lowercaseString;
    NSString *path = url.path;
    return url.isFileURL && (!host.length || [host isEqualToString:@"localhost"]) &&
        path.isAbsolutePath && path.length <= 4096 &&
        [path rangeOfCharacterFromSet:NSCharacterSet.newlineCharacterSet].location == NSNotFound;
}

static NSString *apReadPasteboard(NSPasteboard *board, BOOL graph) {
    if (graph) {
        NSString *ticket = [board stringForType:APGraphTicket];
        if (ticket.length && ticket.length < 128) return [@"G" stringByAppendingString:ticket];
    }
    if ([board availableTypeFromArray:@[NSPasteboardTypeFileURL]]) {
        NSArray *urls = [board readObjectsForClasses:@[NSURL.class]
            options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
        if (!urls.count || urls.count > AP_TRANSFER_FILES) return @"!";
        NSMutableArray *paths = [NSMutableArray arrayWithCapacity:urls.count];
        for (NSURL *url in urls) {
            if (!apLocalFile(url)) return @"!";
            [paths addObject:url.path];
        }
        return [@"F" stringByAppendingString:[paths componentsJoinedByString:@"\n"]];
    }
    NSString *text = [board stringForType:NSPasteboardTypeString];
    if (!text.length || text.length > AP_TRANSFER_BYTES) return @"!";
    return [@"T" stringByAppendingString:text];
}

static NSArray<NSPasteboardItem *> *apFileItems(NSString *files, NSString *marker, NSString *label) {
    NSArray<NSString *> *paths = files.length ? [files componentsSeparatedByString:@"\n"] : @[];
    if (paths.count > AP_TRANSFER_FILES || (!paths.count && !marker.length)) return nil;
    NSMutableArray *items = [NSMutableArray array];
    for (NSString *path in paths) {
        if (!path.isAbsolutePath) return nil;
        NSURL *url = [NSURL fileURLWithPath:path isDirectory:NO];
        if (!apLocalFile(url)) return nil;
        NSPasteboardItem *item = [NSPasteboardItem new];
        if (![item setString:url.absoluteString forType:NSPasteboardTypeFileURL] ||
            ![item setString:path forType:NSPasteboardTypeString]) return nil;
        [items addObject:item];
    }
    if (!items.count) {
        NSPasteboardItem *item = [NSPasteboardItem new];
        if (![item setString:label forType:NSPasteboardTypeString]) return nil;
        [items addObject:item];
    }
    if (marker.length && ![items.firstObject setString:marker forType:APGraphTicket]) return nil;
    return items;
}

static BOOL apWritePasteboard(NSPasteboard *board, NSString *files, NSString *marker, NSString *label) {
    NSArray *items = apFileItems(files,marker,label);
    if (!items.count) return NO;
    [board clearContents];
    return [board writeObjects:items];
}

@interface APDragSource : NSObject <NSDraggingSource>
@end
@implementation APDragSource
- (NSDragOperation)draggingSession:(NSDraggingSession *)session sourceOperationMaskForDraggingContext:(NSDraggingContext)context {
    (void)session;
    return context == NSDraggingContextOutsideApplication ? NSDragOperationCopy : NSDragOperationNone;
}
- (BOOL)ignoreModifierKeysForDraggingSession:(NSDraggingSession *)session { (void)session; return YES; }
@end

static APDragSource *apDragSource;
static BOOL apBeginDrag(NSView *view, NSEvent *event, NSString *files) {
    if (!view || event.window != view.window ||
        (event.type != NSEventTypeLeftMouseDragged && event.type != NSEventTypeLeftMouseDown)) return NO;
    NSArray *items = apFileItems(files,@"",@"");
    if (!items.count) return NO;
    NSPoint origin = [view convertPoint:event.locationInWindow fromView:nil];
    NSMutableArray *drag = [NSMutableArray arrayWithCapacity:items.count];
    NSImage *image = [NSImage imageWithSystemSymbolName:@"photo.on.rectangle.angled" accessibilityDescription:nil];
    for (NSPasteboardItem *item in items) {
        NSDraggingItem *object = [[NSDraggingItem alloc] initWithPasteboardWriter:item];
        CGFloat inset = MIN(drag.count,4) * 2.0;
        [object setDraggingFrame:NSMakeRect(origin.x - 16 + inset,origin.y - 16 + inset,32,32) contents:image];
        [drag addObject:object];
    }
    if (!apDragSource) apDragSource = [APDragSource new];
    return [view beginDraggingSessionWithItems:drag event:event source:apDragSource] != nil;
}

// AppKit runs drag callbacks in a nested tracking loop. Ensure the SDK
// exits its wait even when no mouse/key event follows the drop.
static void apWakeEditor(NSView *view) {
    NSEvent *event = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint
        modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:view.window.windowNumber
        context:nil subtype:0 data1:0 data2:0];
    if (event) [NSApp postEvent:event atStart:NO];
}

// The SDK constructs its own NSView class at runtime. Add only the drop
// selectors to this class, never replace an SDK method or steal focus with
// an overlay. The active receiver is tied to the current editor window.
static NSDragOperation apDragEntered(NSView *view, SEL selector, id<NSDraggingInfo> drag) {
    (void)selector;
    if (view != apDropView || (apDragSource && drag.draggingSource == apDragSource) ||
        !(drag.draggingSourceOperationMask & NSDragOperationCopy)) return NSDragOperationNone;
    NSPasteboardType type = [drag.draggingPasteboard availableTypeFromArray:@[NSPasteboardTypeFileURL,NSPasteboardTypeString]];
    if (!type) return NSDragOperationNone;
    if (!apDropHover) { apDropHover = YES; apWakeEditor(view); }
    return NSDragOperationCopy;
}
static void apDragExited(NSView *view, SEL selector, id<NSDraggingInfo> drag) {
    (void)selector; (void)drag;
    if (view == apDropView && apDropHover) { apDropHover = NO; apWakeEditor(view); }
}
static BOOL apAcceptDrop(NSView *view, SEL selector, id<NSDraggingInfo> drag) {
    (void)selector;
    if (view != apDropView || (apDragSource && drag.draggingSource == apDragSource)) return NO;
    apDropHover = NO;
    apWakeEditor(view);
    if (apPendingDrops.count >= 8) return NO;
    NSString *payload = apReadPasteboard(drag.draggingPasteboard,NO);
    NSPoint point = [view convertPoint:drag.draggingLocation fromView:nil];
    if (!view.isFlipped) point.y = NSMaxY(view.bounds) - point.y;
    if ([payload lengthOfBytesUsingEncoding:NSUTF8StringEncoding] + 100 > AP_TRANSFER_BYTES) payload = @"!";
    [apPendingDrops addObject:[NSString stringWithFormat:@"D%ld\n%ld\n%@",(long)llround(point.x),(long)llround(point.y),payload]];
    return ![payload isEqualToString:@"!"];
}
static BOOL apSelector(Class cls, SEL sel, IMP imp, const char *type) {
    return class_addMethod(cls,sel,imp,type) || class_getMethodImplementation(cls,sel) == imp;
}
static BOOL apRegisterView(NSView *view) {
    if (!view || view.class == NSView.class || ![view isKindOfClass:NSView.class]) return NO;
    Class cls = view.class;
    if (!apSelector(cls,@selector(draggingEntered:),(IMP)apDragEntered,"Q@:@") ||
        !apSelector(cls,@selector(draggingUpdated:),(IMP)apDragEntered,"Q@:@") ||
        !apSelector(cls,@selector(draggingExited:),(IMP)apDragExited,"v@:@") ||
        !apSelector(cls,@selector(performDragOperation:),(IMP)apAcceptDrop,"B@:@")) return NO;
    apDropView = view;
    apPendingDrops = [NSMutableArray array];
    [view registerForDraggedTypes:@[NSPasteboardTypeFileURL,NSPasteboardTypeString]];
    return YES;
}

static NSView *apEditorView(void) {
    for (NSWindow *w in NSApp.windows) {
        // Started runs after setContentView: but before setDelegate:.
        // Identify the SDK view in either phase without modifying NSView.
        NSView *view = w.contentView;
        if (!view || [w isKindOfClass:NSPanel.class] ||
            !([w.title isEqualToString:@"Апертура"] || [w.title isEqualToString:@"Aperture"])) continue;
        if (view == (id)w.delegate ||
            (!w.delegate && [NSStringFromClass(view.class) hasPrefix:@"TeyraAppKitView"])) return view;
    }
    return nil;
}

API const char *ap_transfer(int command, const char *files, const char *marker, const char *label) {
    // Poll only our bounded drop queue. Access the system pasteboard solely
    // in response to an explicit Copy, Cut or Paste.
    if (command == AP_POLL && !apPendingDrops.count && apDropHover == apReportedHover) return NULL;
    @autoreleasepool {
        NSString *reply = nil;
        switch (command) {
        case AP_START:
            return apRegisterView(apEditorView()) ? "+" : "!";
        case AP_STOP:
            [apDropView unregisterDraggedTypes];
            apPendingDrops = nil;
            apDropView = nil;
            free(apTransferBytes);
            apTransferBytes = NULL;
            apDragSource = nil;
            apDropHover = apReportedHover = NO;
            return "+";
        case AP_POLL:
            apReportedHover = apDropHover;
            if (!apPendingDrops.count) return apDropHover ? "H" : "L";
            reply = apPendingDrops.firstObject;
            [apPendingDrops removeObjectAtIndex:0];
            break;
        case AP_READ:
        case AP_READ_FILES:
            reply = apReadPasteboard(AP_TRANSFER_BOARD, command == AP_READ);
            break;
        case AP_WRITE:
            return apWritePasteboard(AP_TRANSFER_BOARD,@(files),@(marker),@(label)) ? "+" : "!";
        case AP_DRAG:
            return apBeginDrag(apDropView, NSApp.currentEvent, @(files)) ? "+" : "!";
        default: return "!";
        }
        // NSString can allocate a transient UTF-8 buffer inside this pool.
        // Keep a NUL-terminated copy alive across the Teyra FFI boundary.
        NSUInteger size = [reply lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        if (size >= AP_TRANSFER_BYTES) return "!";
        const char *text = reply.UTF8String;
        if (!text || strlen(text) != size) return "!";
        free(apTransferBytes);
        apTransferBytes = strdup(text);
        return apTransferBytes ?: "!";
    }
}
