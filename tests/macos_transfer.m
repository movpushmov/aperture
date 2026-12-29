// Run explicitly on macOS. The user's general pasteboard and other
// applications are never used by this probe.
#import <AppKit/AppKit.h>
#include <assert.h>
#define API
#include "../macos/transfer.inc"

@interface TeyraAppKitViewProbe : NSView <NSWindowDelegate>
@end
@implementation TeyraAppKitViewProbe
- (BOOL)isFlipped { return YES; }
@end

@interface FileDrag : NSObject
@property(nonatomic,strong) NSPasteboard *draggingPasteboard;
@property(nonatomic) NSPoint draggingLocation;
@end
@implementation FileDrag
- (id)draggingSource { return nil; }
- (NSDragOperation)draggingSourceOperationMask { return NSDragOperationCopy; }
@end

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSPasteboard *board = [NSPasteboard pasteboardWithUniqueName];
        @try {
            NSString *paths = @"/tmp/Луна+RGB 50%25.fits\n/tmp/星 и туманность.xisf";
            assert(apWritePasteboard(board, paths, @"ticket", @"ignored"));
            assert([apReadPasteboard(board, YES) isEqual:@"Gticket"]);
            assert([apReadPasteboard(board, NO) isEqual:[@"F" stringByAppendingString:paths]]);
            NSArray<NSURL *> *urls = [board readObjectsForClasses:@[NSURL.class]
                options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
            assert(urls.count == 2 && [urls.firstObject.path isEqual:@"/tmp/Луна+RGB 50%25.fits"]);
            assert(apWritePasteboard(board, @"", @"selection", @"Hist\nCurves"));
            assert([apReadPasteboard(board, YES) isEqual:@"Gselection"]);
            assert([apReadPasteboard(board, NO) isEqual:@"THist\nCurves"]);
            assert(!apWritePasteboard(board, @"relative.fits", @"", @""));
            assert([apReadPasteboard(board, YES) isEqual:@"Gselection"]);
            assert(apWritePasteboard(board, paths, @"", @""));
            assert([apReadPasteboard(board, YES) isEqual:[@"F" stringByAppendingString:paths]]);

            NSRect r = NSMakeRect(0,0,720,520);
            NSWindow *window = [[NSWindow alloc] initWithContentRect:r styleMask:NSWindowStyleMaskTitled
                backing:NSBackingStoreBuffered defer:NO];
            window.releasedWhenClosed = NO;
            TeyraAppKitViewProbe *view = [[TeyraAppKitViewProbe alloc] initWithFrame:r];
            window.title = @"Aperture";
            window.contentView = view;
            assert(!window.delegate);
            assert(!strcmp(ap_transfer(AP_START,NULL,NULL,NULL),"+"));
            window.delegate = view;
            assert([view.registeredDraggedTypes containsObject:NSPasteboardTypeFileURL]);
            assert(!ap_transfer(AP_POLL,NULL,NULL,NULL));
            FileDrag *drag = [FileDrag new];
            drag.draggingPasteboard = board;
            drag.draggingLocation = [view convertPoint:NSMakePoint(127,219) toView:nil];
            id<NSDraggingInfo> info = (id)drag;
            id<NSDraggingDestination> target = (id)view;
            assert([target draggingEntered:info] == NSDragOperationCopy);
            assert(!strcmp(ap_transfer(AP_POLL,NULL,NULL,NULL),"H"));
            assert([target draggingUpdated:info] == NSDragOperationCopy);
            assert(!ap_transfer(AP_POLL,NULL,NULL,NULL));
            [target draggingExited:info];
            assert(!strcmp(ap_transfer(AP_POLL,NULL,NULL,NULL),"L"));
            assert([target draggingEntered:info] == NSDragOperationCopy);
            assert([target performDragOperation:info]);
            const char *message = ap_transfer(AP_POLL,NULL,NULL,NULL);
            assert(message);
            NSString *received = [NSString stringWithUTF8String:message];
            NSString *expected = [@"D127\n219\nF" stringByAppendingString:paths];
            if (![received isEqual:expected]) NSLog(@"Expected %@, got %@",expected,received);
            assert([received isEqual:expected]);
            assert(!ap_transfer(AP_POLL,NULL,NULL,NULL));
            assert(!strcmp(ap_transfer(AP_STOP,NULL,NULL,NULL),"+"));
            assert(view.registeredDraggedTypes.count == 0);
            window.title = @"Апертура";
            assert(!strcmp(ap_transfer(AP_START,NULL,NULL,NULL),"+"));
            assert(!strcmp(ap_transfer(AP_STOP,NULL,NULL,NULL),"+"));
            window.delegate = nil;
            [window close];
            puts("AppKit private pasteboard, multi-file copy, node fallback, enter/leave, coordinates, restart: OK");
        } @finally {
            [board releaseGlobally];
        }
    }
    return 0;
}
