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
        if (getenv("APERTURE_TEST_MCP")) {
            if (type == NSEventTypeKeyDown) [window.contentView keyDown:event];
            else [window.contentView keyUp:event];
        } else [window sendEvent:event];
    }
}

// Queue events through the app's own loop. No system input injection or
// synthetic drag sessions may leave the test process.
static void mouse(NSView *view, NSEventType type, CGFloat x, CGFloat y, NSEventModifierFlags flags) {
    NSEvent *event = [NSEvent mouseEventWithType:type
        location:[view convertPoint:NSMakePoint(x,y) toView:nil] modifierFlags:flags
        timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:view.window.windowNumber
        context:nil eventNumber:0 clickCount:1 pressure:1.0];
    [NSApp postEvent:event atStart:NO];
}

static NSArray<NSString *> *exported;
static NSDraggingSession *captureDrag(NSView *view, SEL selector, NSArray<NSDraggingItem *> *items,
                                     NSEvent *event, id<NSDraggingSource> source) {
    (void)selector;
    assert(event.window == view.window && event.type == NSEventTypeLeftMouseDragged);
    NSDraggingSession *session = (NSDraggingSession *)[NSObject new];
    assert([source draggingSession:session sourceOperationMaskForDraggingContext:NSDraggingContextOutsideApplication] == NSDragOperationCopy);
    assert([source draggingSession:session sourceOperationMaskForDraggingContext:NSDraggingContextWithinApplication] == NSDragOperationNone);
    assert([source ignoreModifierKeysForDraggingSession:session]);
    NSMutableArray *paths = [NSMutableArray array];
    for (NSDraggingItem *drag in items) {
        NSPasteboardItem *item = drag.item;
        NSURL *url = [NSURL URLWithString:[item stringForType:NSPasteboardTypeFileURL]];
        assert(url.isFileURL && url.path.isAbsolutePath && drag.draggingFrame.size.width > 0);
        [paths addObject:url.path];
    }
    exported = [paths copy];
    // The native entry point checks that a session was returned.
    return session;
}

static void snapshot(NSView *view, NSString *folder, NSInteger step) {
    NSBitmapImageRep *bitmap = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
    if (!bitmap) return;
    [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
    NSString *path = [folder stringByAppendingPathComponent:[NSString stringWithFormat:@"step-%ld.png",step]];
    [[bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:path atomically:YES];
}

// Reopen a real project with an image selected inside a collapsed
// subgroup. All events are scoped to this disposable test window.
static void branches(NSView *view, NSString *folder) {
    __block NSInteger step = 30;
    const NSEventModifierFlags cmd = NSEventModifierFlagCommand;
    NSString *path = [folder stringByAppendingPathComponent:@"session.aperture-project"];
    [NSTimer scheduledTimerWithTimeInterval:1.15 repeats:YES block:^(NSTimer *timer) {
        NSWindow *window = view.window;
        if (!window) { [timer invalidate]; return; }
        NSData *saved = [NSData dataWithContentsOfFile:path];
        NSDictionary *project = [NSJSONSerialization JSONObjectWithData:saved options:0 error:nil];
        NSArray *groups = project[@"graphs"][0][@"subgraphs"];
        fprintf(stderr,"PROBE nested %ld %.0f x %.0f\n",step,NSWidth(view.bounds),NSHeight(view.bounds));
        switch (step++) {
            case 30: break;
            case 31:
                assert(groups.count==3 && [groups[1][@"collapsed"] boolValue]);
                snapshot(view,folder,31);
                // Same physical shortcut when the keyboard emits a Cyrillic letter.
                key(window,strcmp(getenv("APERTURE_TEST_GROUPS"),"ru")==0 ? @"п" : @"g",5,cmd);
                break;
            case 32:
                snapshot(view,folder,32);
                key(window,@"s",1,cmd);
                break;
            case 33:
                assert(![groups[1][@"collapsed"] boolValue]);
                key(window,@"g",5,cmd);
                break;
            case 34:
                key(window,@"s",1,cmd);
                [window setContentSize:NSMakeSize(1100,700)];
                break;
            case 35:
                assert([groups[1][@"collapsed"] boolValue]);
                snapshot(view,folder,35);
                [window setContentSize:NSMakeSize(1680,1024)];
                break;
            case 36:
                snapshot(view,folder,36);
                key(window,@"a",0,cmd);
                key(window,@"g",5,cmd);
                break;
            case 37:
                snapshot(view,folder,37);
                key(window,@"g",5,cmd|NSEventModifierFlagShift);
                break;
            case 38:
                key(window,@"s",1,cmd);
                break;
            case 39:
                assert(groups.count==3);
                fprintf(stderr,"PROBE PASS\n");
                [timer invalidate];
                [window performClose:nil];
                return;
        }
    }];
}

// Process-local controls for the opt-in MCP integration test. The two pipes
// are separate: synthetic input goes through AppKit, edits through real MCP.
static void agentControls(NSView *view, NSString *folder) {
    NSString *path = [folder stringByAppendingPathComponent:@"control.json"];
    __block NSUInteger ticks = 0;
    [NSTimer scheduledTimerWithTimeInterval:0.08 repeats:YES block:^(NSTimer *timer) {
        NSWindow *window = view.window;
        if (!window) { [timer invalidate]; return; }
        NSData *contents = [NSData dataWithContentsOfFile:path];
        if (!contents) {
            if (++ticks > 1800) { [timer invalidate]; [window performClose:nil]; }
            return;
        }
        ticks = 0;
        NSDictionary *req = [NSJSONSerialization JSONObjectWithData:contents options:0 error:nil];
        if (!req) return;
        NSString *name = req[@"action"];
        CGFloat x = [req[@"x"] doubleValue], y = [req[@"y"] doubleValue];
        if ([name isEqual:@"click"]) {
            if (!view.isFlipped) y = NSHeight(view.bounds) - y;
            // A background window may drop title bar clicks or route shortcuts
            // to the active responder. Dispatch to this test view exclusively.
            for (NSUInteger type = NSEventTypeLeftMouseDown; type <= NSEventTypeLeftMouseUp; type++) {
                NSEvent *event = [NSEvent mouseEventWithType:type
                    location:[view convertPoint:NSMakePoint(x,y) toView:nil] modifierFlags:0
                    timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:window.windowNumber
                    context:nil eventNumber:0 clickCount:1 pressure:1.0];
                if (type == NSEventTypeLeftMouseDown) [view mouseDown:event];
                else [view mouseUp:event];
            }
            mouse(view,NSEventTypeMouseMoved,x,y,0);
        } else if ([name isEqual:@"size"]) {
            [window setContentSize:NSMakeSize(x,y)];
        } else if ([name isEqual:@"snapshot"]) {
            snapshot(view,folder,[req[@"step"] integerValue]);
        } else if ([name isEqual:@"undo"]) {
            key(window,@"z",6,NSEventModifierFlagCommand);
        } else if ([name isEqual:@"escape"]) {
            key(window,@"\033",53,0);
        }
        fprintf(stderr,"MCP PROBE %s %.0f %.0f in %.0fx%.0f\n",
            name.UTF8String,x,y,NSWidth(view.bounds),NSHeight(view.bounds));
        [[NSFileManager defaultManager] removeItemAtPath:path error:nil];
        if ([name isEqual:@"close"]) {
            [timer invalidate];
            [window performClose:nil];
        }
    }];
}

static void drive(NSView *view, NSString *folder) {
    if (getenv("APERTURE_TEST_MCP")) { agentControls(view,folder); return; }
    if (getenv("APERTURE_TEST_GROUPS")) { branches(view,folder); return; }
    NSTimeInterval start = NSProcessInfo.processInfo.systemUptime;
    SEL begin = @selector(beginDraggingSessionWithItems:event:source:);
    assert(class_addMethod(view.class,begin,(IMP)captureDrag,method_getTypeEncoding(class_getInstanceMethod(NSView.class,begin))));
    __block NSInteger step = -30;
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
        id rawGroups = saved[@"graphs"][0][@"subgraphs"];
        NSArray *groups = [rawGroups isKindOfClass:NSArray.class] ? rawGroups : @[];
        if (now - changed > 14.0) {
            fprintf(stderr,"PROBE ERROR stage %ld expected %ld nodes, found %lu\n",step,need,(unsigned long)nodes.count);
            snapshot(view,folder,step+100);
            [timer invalidate];
            [window performClose:nil];
            return;
        }
        if (step == 13 && !sent) snapshot(view,folder,step);
        if ((!sent || ((step == 10 || step == 13) && (NSInteger)nodes.count != need)) && step > 0 && step != 12) {
            key(window, @"s", 1, cmd);
            if (!sent) changed = now;
            sent = YES;
            return;
        }
        if ((NSInteger)nodes.count != need) return;
        fprintf(stderr,"PROBE stage %ld: %lu nodes\n",step,(unsigned long)nodes.count);
        if (step == 1 || step == 6) snapshot(view,folder,step);
        NSString *ticket = nil;
        const CGFloat x = NSWidth(view.bounds) * 0.36, y = NSHeight(view.bounds) * 0.50;
        const NSEventModifierFlags alt = NSEventModifierFlagOption;
        // Baseline is the default 1440 × 900 graph viewport. Once Hist
        // and its result are collapsed, the remaining source and group
        // span 591 world units. Both stay at actual size.
        const CGFloat graphX = NSWidth(view.bounds) / 2.0 - 183.0;
        const CGFloat entrance = graphX + 49.5, source = graphX - 124.5;
        const CGFloat imageY = y + 18.0, socketY = imageY + 6.0;
        switch (step) {
            case -30:
                mouse(view,NSEventTypeLeftMouseDown,graphX,imageY,shift);
                mouse(view,NSEventTypeLeftMouseUp,graphX,imageY,shift);
                break;
            case -29:
                key(window,@"g",5,cmd);
                break;
            case -28:
                // Open the ellipsis on the collapsed card, then choose Rename.
                mouse(view,NSEventTypeLeftMouseDown,entrance+228,imageY-32,0);
                mouse(view,NSEventTypeLeftMouseUp,entrance+228,imageY-32,0);
                break;
            case -27:
                snapshot(view,folder,step);
                mouse(view,NSEventTypeLeftMouseDown,entrance+300,imageY+30,0);
                mouse(view,NSEventTypeLeftMouseUp,entrance+300,imageY+30,0);
                break;
            case -26:
                snapshot(view,folder,step);
                mouse(view,NSEventTypeLeftMouseDown,NSWidth(view.bounds)/2.0,y+6,0);
                mouse(view,NSEventTypeLeftMouseUp,NSWidth(view.bounds)/2.0,y+6,0);
                break;
            case -25:
                key(window,@"a",0,cmd);
                key(window,@"s",1,0);
                key(window,@"k",40,0);
                key(window,@"y",16,0);
                break;
            case -24:
                snapshot(view,folder,step);
                key(window,@"\r",36,0);
                break;
            case -23:
                key(window,@"s",1,cmd);
                break;
            case -22:
                assert(groups.count==1 && [groups[0][@"title"] isEqualToString:@"sky"]);
                snapshot(view,folder,step);
                // No move or primary click to re-focus the canvas before disconnecting.
                break;
            case -21:
                assert(groups.count==1 && [groups[0][@"members"] count]==2 && [groups[0][@"collapsed"] boolValue]);
                mouse(view,NSEventTypeRightMouseDown,entrance,socketY,0);
                mouse(view,NSEventTypeRightMouseUp,entrance,socketY,0);
                break;
            case -20:
                snapshot(view,folder,step);
                key(window,@"s",1,cmd);
                break;
            case -19:
                if ([saved[@"graphs"][0][@"edges"] count] != 1) {
                    fprintf(stderr,"PROBE ERROR right-click did not disconnect the group input\n");
                    snapshot(view,folder,step);
                    [timer invalidate];
                    [window performClose:nil];
                    return;
                }
                mouse(view,NSEventTypeLeftMouseDown,source,imageY,0);
                mouse(view,NSEventTypeLeftMouseDragged,entrance,socketY,0);
                mouse(view,NSEventTypeLeftMouseUp,entrance,socketY,0);
                break;
            case -18:
                snapshot(view,folder,step);
                key(window,@"s",1,cmd);
                break;
            case -17:
                assert([saved[@"graphs"][0][@"edges"] count]==2);
                for (int n = 0; n < 2; n++) {
                    mouse(view,NSEventTypeLeftMouseDown,entrance+94,imageY-32,0);
                    mouse(view,NSEventTypeLeftMouseUp,entrance+94,imageY-32,0);
                }
                break;
            case -16:
                snapshot(view,folder,step);
                key(window,@"s",1,cmd);
                break;
            case -15:
                assert(groups.count==1 && ![groups[0][@"collapsed"] boolValue]);
                key(window,@"g",5,cmd|shift);
                break;
            case -14:
                // Sweep across all three cards, starting and ending in empty space.
                mouse(view,NSEventTypeLeftMouseDown,104,y-158,0);
                mouse(view,NSEventTypeLeftMouseDragged,x+325,y+148,0);
                break;
            case -13:
                snapshot(view,folder,step);
                mouse(view,NSEventTypeLeftMouseUp,x+325,y+148,0);
                break;
            case -12:
                mouse(view,NSEventTypeLeftMouseDown,x,y,0);
                mouse(view,NSEventTypeLeftMouseDragged,x+57,y-60,0);
                mouse(view,NSEventTypeLeftMouseUp,x+57,y-60,0);
                break;
            case -11:
                key(window,@"s",1,cmd);
                break;
            case -10: {
                if ([nodes[0][@"x"] doubleValue] < 30) return;
                for (NSInteger i = 0; i < 3; i++) {
                    assert(fabs([nodes[i][@"x"] doubleValue] - 255*i - [nodes[0][@"x"] doubleValue]) < 0.1);
                    assert(fabs([nodes[i][@"y"] doubleValue] - [nodes[0][@"y"] doubleValue]) < 0.1);
                }
                key(window,@"z",6,cmd);
                break;
            }
            case -9:
                mouse(view,NSEventTypeLeftMouseDown,122,y-140,0);
                mouse(view,NSEventTypeLeftMouseUp,122,y-140,0);
                break;
            case -8:
                mouse(view,NSEventTypeLeftMouseDown,x,y,alt);
                mouse(view,NSEventTypeLeftMouseDragged,x-120,y-180,alt);
                break;
            case -7:
                snapshot(view,folder,step);
                mouse(view,NSEventTypeLeftMouseUp,x-120,y-180,alt);
                break;
            case -6:
                key(window,@"s",1,cmd);
                need = 5;
                break;
            case -5:
                assert([nodes[0][@"x"] doubleValue] == 0 && [nodes[1][@"x"] doubleValue] == 255);
                assert([nodes[3][@"kind"] isEqual:@"stretch"] && [nodes[4][@"kind"] isEqual:@"image"]);
                assert([saved[@"graphs"][0][@"edges"] count] == 4);
                key(window,@"z",6,cmd);
                break;
            case -4:
                mouse(view,NSEventTypeLeftMouseDown,x-255,y,0);
                mouse(view,NSEventTypeLeftMouseDragged,-8,y,0);
                break;
            case -3:
                if (exported.count != 1 || ![exported[0].lastPathComponent isEqual:@"field.fits"]) {
                    fprintf(stderr,"PROBE ERROR outbound file drag: %lu items\n",(unsigned long)exported.count);
                    snapshot(view,folder,step);
                    [timer invalidate]; [window performClose:nil]; return;
                }
                mouse(view,NSEventTypeLeftMouseUp,-8,y,0);
                key(window,@"s",1,cmd);
                need = 3;
                break;
            case -2:
                assert([nodes[0][@"x"] doubleValue] == 0);
                mouse(view,NSEventTypeRightMouseDown,185,142,0);
                mouse(view,NSEventTypeRightMouseUp,185,142,0);
                break;
            case -1:
                snapshot(view,folder,step);
                mouse(view,NSEventTypeLeftMouseDown,270,301,0);
                mouse(view,NSEventTypeLeftMouseUp,270,301,0);
                break;
            case 0:
                snapshot(view,folder,step);
                key(window,@"\x1b",53,0);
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
            case 9: {
                key(window,@"a",0,cmd);
                key(window,@"c",8,cmd|shift);
                assert([apReadPasteboard(testBoard,YES) hasPrefix:@"F"]);
                NSArray<NSURL *> *urls = [testBoard readObjectsForClasses:@[NSURL.class]
                    options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
                // Four distinct files despite two nodes referring to Blue,
                // and an operation and its result sharing the same artifact.
                assert(urls.count == 4);
                NSString *result = nil;
                for (NSURL *url in urls) if ([url.path containsString:@"/.yasip-batch-cache/objects/"]) result = url.path;
                assert(result && apWritePasteboard(testBoard,result,@"",@""));
                key(window,@"v",9,cmd);
                need = 7;
                break;
            }
            case 10: {
                NSString *retained = nodes.lastObject[@"path"];
                assert([retained containsString:@"/Frames/"] && ![retained containsString:@".yasip-batch-cache"]);
                assert([[NSFileManager defaultManager] fileExistsAtPath:retained]);
                key(window,@"z",6,cmd);
                need = 6;
                break;
            }
            case 11:
                // After undo the focused node is an evaluated source.
                key(window,@"c",8,cmd|alt);
                break;
            case 12:
                if (![apReadPasteboard(testBoard,YES) isEqual:@"I"]) return;
                assert([testBoard dataForType:NSPasteboardTypePNG].length > 40);
                key(window,@"v",9,cmd);
                need = 7;
                break;
            case 13: {
                NSString *retained = nodes.lastObject[@"path"];
                assert([retained containsString:@"/Frames/"] && [nodes.lastObject[@"channels"] intValue]==3);
                assert([[NSFileManager defaultManager] fileExistsAtPath:retained]);
                snapshot(view,folder,step);
                key(window,@"z",6,cmd);
                need = 6;
                break;
            }
            case 14:
                assert(!groups.count);
                key(window,@"a",0,cmd);
                key(window,@"g",5,cmd);
                break;
            case 15:
                if (!groups.count) return;
                assert(groups.count==1 && [groups[0][@"members"] count]==6 && [groups[0][@"collapsed"] boolValue]);
                snapshot(view,folder,step);
                key(window,@"с",8,cmd); // Russian layout on the C and V keys.
                key(window,@"м",9,cmd);
                need = 12;
                break;
            case 16: {
                assert(groups.count==2 && [groups[1][@"members"] count]==6);
                assert(![groups[0][@"id"] isEqual:groups[1][@"id"]]);
                NSSet *existing = [NSSet setWithArray:groups[0][@"members"]];
                assert(![existing intersectsSet:[NSSet setWithArray:groups[1][@"members"]]]);
                snapshot(view,folder,step);
                key(window,@"z",6,cmd);
                need = 6;
                break;
            }
            case 17:
                assert(groups.count==1 && [groups[0][@"collapsed"] boolValue]);
                key(window,@"g",5,cmd);
                break;
            case 18:
                if ([groups[0][@"collapsed"] boolValue]) return;
                assert([groups[0][@"members"] count]==6);
                snapshot(view,folder,step);
                key(window,@"g",5,cmd|shift);
                break;
            case 19:
                if (groups.count) return;
                key(window,@"z",6,cmd);
                break;
            case 20:
                if (!groups.count) return;
                assert(![groups[0][@"collapsed"] boolValue]);
                key(window,@"z",6,cmd|shift);
                break;
            case 21:
                if (groups.count) return;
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
    if (command == AP_CAPTURE_IMAGE || command == AP_DECODE_IMAGE || command == AP_PUBLISH_IMAGE)
        fprintf(stderr, "PROBE image command %d: %s\n", command, value ?: "nil");
    if (command == AP_DRAG)
        fprintf(stderr,"PROBE outgoing event %lu: %s\n",(unsigned long)NSApp.currentEvent.type,value ?: "nil");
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
