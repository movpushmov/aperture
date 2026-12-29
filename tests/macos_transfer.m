// Run explicitly on macOS. The user's general pasteboard and other
// applications are never used by this probe.
#import <AppKit/AppKit.h>
#include <assert.h>
#define API
static NSPasteboard *testBoard;
#define AP_TRANSFER_BOARD testBoard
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

static void pictures(NSPasteboard *board) {
    NSString *dir = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    NSFileManager *fs = [NSFileManager defaultManager];
    assert([fs createDirectoryAtPath:dir withIntermediateDirectories:NO attributes:nil error:nil]);
    @try {
        NSBitmapImageRep *bitmap = [[NSBitmapImageRep alloc]
            initWithBitmapDataPlanes:NULL pixelsWide:1 pixelsHigh:2 bitsPerSample:8
            samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSCalibratedRGBColorSpace
            bytesPerRow:4 bitsPerPixel:32];
        const uint8_t redBlue[] = {255,0,0,255,0,0,255,255};
        memcpy(bitmap.bitmapData,redBlue,sizeof redBlue);
        NSString *png = [dir stringByAppendingPathComponent:@"out.png"];
        NSString *input = [dir stringByAppendingPathComponent:@"clipboard.image"];
        NSString *raw = [dir stringByAppendingPathComponent:@"picture.rgba"];
        assert([[bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:png atomically:YES]);
        assert(!strcmp(ap_transfer(AP_PUBLISH_IMAGE,png.fileSystemRepresentation,NULL,NULL),"+"));
        assert(!strcmp(ap_transfer(AP_READ,NULL,NULL,NULL),"I"));
        assert(!strcmp(ap_transfer(AP_CAPTURE_IMAGE,input.fileSystemRepresentation,NULL,NULL),"+"));
        assert(!strcmp(ap_transfer(AP_CAPTURE_IMAGE,input.fileSystemRepresentation,NULL,NULL),"!"));
        assert(!strcmp(ap_transfer(AP_DECODE_IMAGE,input.fileSystemRepresentation,raw.fileSystemRepresentation,NULL),"+"));
        NSData *bytes = [NSData dataWithContentsOfFile:raw];
        assert(bytes.length==16 && ((const uint32_t *)bytes.bytes)[0]==1 && ((const uint32_t *)bytes.bytes)[1]==2);
        const uint8_t *p = bytes.bytes;
        assert(p[8]>230 && p[10]<20 && p[12]<20 && p[14]>230);
        [board clearContents];
        assert([board setData:bitmap.TIFFRepresentation forType:NSPasteboardTypeTIFF]);
        assert(!strcmp(ap_transfer(AP_READ,NULL,NULL,NULL),"I"));
        NSString *tiff = [dir stringByAppendingPathComponent:@"other.image"];
        assert(!strcmp(ap_transfer(AP_CAPTURE_IMAGE,tiff.fileSystemRepresentation,NULL,NULL),"+"));
        assert(!strcmp(ap_transfer(AP_DECODE_IMAGE,tiff.fileSystemRepresentation,png.stringByDeletingPathExtension.fileSystemRepresentation,NULL),"+"));
    } @finally {
        assert([fs removeItemAtPath:dir error:nil]);
    }
}

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSPasteboard *board = [NSPasteboard pasteboardWithUniqueName];
        testBoard = board;
        @try {
            pictures(board);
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
