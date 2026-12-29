// Deliberately compiled instead of aperture-native.m only in a disposable
// test bundle. Drive its own editor, clipboard and synthetic FITS exclusively.
// Production builds do not include this file.
#import <AppKit/AppKit.h>
static NSPasteboard *testBoard;
#define AP_TRANSFER_BOARD testBoard
#define ap_transfer native_transfer
#include "../macos/aperture-native.m"
#undef ap_transfer

@interface GraphProbeDrag : NSObject
@property(nonatomic,strong) NSPasteboard *draggingPasteboard;
@property(nonatomic) NSPoint draggingLocation;
@end
@implementation GraphProbeDrag
- (id)draggingSource { return nil; }
- (NSDragOperation)draggingSourceOperationMask { return NSDragOperationCopy; }
@end

static void key(NSWindow *window, NSString *text, unsigned short code, NSEventModifierFlags modifiers) {
    for (NSUInteger type = NSEventTypeKeyDown; type <= NSEventTypeKeyUp; type++) {
        NSEvent *event = [NSEvent keyEventWithType:type location:NSZeroPoint modifierFlags:modifiers
            timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:window.windowNumber
            context:nil characters:text charactersIgnoringModifiers:text isARepeat:NO keyCode:code];
        [window sendEvent:event];
    }
}

static void snapshot(NSView *view, NSString *folder, NSInteger step) {
    NSBitmapImageRep *bitmap = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
    if (!bitmap) return;
    [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
    NSString *path = [folder stringByAppendingPathComponent:[NSString stringWithFormat:@"step-%ld.png",step]];
    [[bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:path atomically:YES];
}

static void drive(NSView *view, NSString *folder) {
    NSTimeInterval start = NSProcessInfo.processInfo.systemUptime;
    __block NSInteger step = 0;
    __block NSInteger need = 3;
    __block NSTimeInterval changed = start;
    __block BOOL sent = NO;
    const NSEventModifierFlags cmd = NSEventModifierFlagCommand, shift = NSEventModifierFlagShift;
    NSString *path = [folder stringByAppendingPathComponent:@"session.aperture-project"];
    NSString *first = [folder stringByAppendingPathComponent:@"Луна 50%25.fits"];
    NSString *second = [folder stringByAppendingPathComponent:@"Blue+star.fits"];
    [NSTimer scheduledTimerWithTimeInterval:0.12 repeats:YES block:^(NSTimer *timer) {
        NSWindow *window = view.window;
        if (!window) { [timer invalidate]; return; }
        const NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
        if (now - start < 1.0 || now - changed < 0.4) return;
        NSData *data = [NSData dataWithContentsOfFile:path];
        NSDictionary *saved = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
        NSArray *nodes = saved[@"graphs"][0][@"nodes"];
        if (now - changed > 14.0) {
            fprintf(stderr,"PROBE ERROR stage %ld expected %ld nodes, found %lu\n",step,need,(unsigned long)nodes.count);
            snapshot(view,folder,step);
            [timer invalidate];
            [window performClose:nil];
            return;
        }
        if (!sent && step) {
            key(window, @"s", 1, cmd);
            sent = YES;
            changed = now;
            return;
        }
        if ((NSInteger)nodes.count != need) return;
        fprintf(stderr,"PROBE stage %ld: %lu nodes\n",step,(unsigned long)nodes.count);
        if (step == 1 || step == 6) snapshot(view,folder,step);
        NSString *ticket = nil;
        switch (step) {
            case 0:
                key(window, @"a", 0, cmd);
                key(window, @"c", 8, cmd);
                ticket = apReadPasteboard(testBoard,YES);
                if (![ticket hasPrefix:@"Gaperture-"] || ![apReadPasteboard(testBoard,NO) hasPrefix:@"F"]) {
                    fprintf(stderr,"PROBE ERROR missing graph or file representation\n");
                    snapshot(view,folder,step);
                    [timer invalidate]; [window performClose:nil]; return;
                }
                key(window, @"v", 9, cmd);
                need = 6;
                break;
            case 1: key(window, @"z", 6, cmd); need = 3; break;
            case 2: key(window, @"z", 6, cmd|shift); need = 6; break;
            case 3: key(window, @"\x7f", 51, 0); need = 3; break;
            case 4:
                assert(apWritePasteboard(testBoard,first,@"",@""));
                key(window, @"v", 9, cmd);
                need = 4;
                break;
            case 5: {
                assert(apWritePasteboard(testBoard,second,@"",@""));
                GraphProbeDrag *drop = [GraphProbeDrag new];
                drop.draggingPasteboard = testBoard;
                drop.draggingLocation = [view convertPoint:NSMakePoint(328,216) toView:nil];
                id<NSDraggingDestination> editor = (id)view;
                assert([editor draggingEntered:(id)drop] == NSDragOperationCopy);
                assert([editor performDragOperation:(id)drop]);
                need = 5;
                break;
            }
            case 6:
                key(window, @"c", 8, cmd);
                if (![apReadPasteboard(testBoard,NO) isEqual:[@"F" stringByAppendingString:second]]) {
                    fprintf(stderr,"PROBE ERROR wrong file after drop\n");
                    [timer invalidate]; [window performClose:nil]; return;
                }
                key(window, @"v", 9, cmd|shift);
                need = 6;
                break;
            case 7: key(window, @"x", 7, cmd); need = 5; break;
            case 8: key(window, @"v", 9, cmd); need = 6; break;
            case 9:
                fprintf(stderr,"PROBE PASS\n");
                [timer invalidate];
                [window performClose:nil];
                return;
        }
        step++;
        sent = NO;
        changed = now;
    }];
}

API const char *ap_transfer(int command, const char *files, const char *marker, const char *label) {
    const char *value = native_transfer(command,files,marker,label);
    if (command == AP_START) {
        const char *directory = getenv("APERTURE_TRANSFER_FIXTURE");
        if (!directory || !*directory || !apDropView || !value || *value != '+') {
            fprintf(stderr,"PROBE ERROR no fixture or registered window\n");
            return "!";
        }
        fprintf(stderr,"PROBE registered %s\n",NSStringFromClass(apDropView.class).UTF8String);
        testBoard = [NSPasteboard pasteboardWithUniqueName];
        drive(apDropView,@(directory));
    } else if (command == AP_STOP) {
        [testBoard releaseGlobally];
        testBoard = nil;
    }
    return value;
}
