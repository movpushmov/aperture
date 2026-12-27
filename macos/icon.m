// Render the project mark at each native Finder and Dock icon size.
#import <AppKit/AppKit.h>

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc != 3) return 1;
        NSString *source = [NSString stringWithUTF8String:argv[1]];
        NSString *output = [NSString stringWithUTF8String:argv[2]];
        NSImage *mark = [[NSImage alloc] initWithContentsOfFile:source];
        if (!mark.isValid) return 2;
        for (NSInteger edge = 16; edge <= 512; edge *= 2) {
            if (edge == 64) continue; // 64 px is the 2x version of the 32 pt slot.
            for (NSInteger scale = 1; scale <= 2; ++scale) {
                @autoreleasepool {
                    NSInteger size = edge * scale;
                    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc]
                        initWithBitmapDataPlanes:NULL pixelsWide:size pixelsHigh:size
                        bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                        colorSpaceName:NSCalibratedRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
                    if (!rep) return 3;
                    [NSGraphicsContext saveGraphicsState];
                    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
                    CGFloat margin = round(size * 0.09);
                    [mark drawInRect:NSInsetRect(NSMakeRect(0, 0, size, size), margin, margin)];
                    [NSGraphicsContext restoreGraphicsState];
                    NSString *file = [NSString stringWithFormat:@"icon_%ldx%ld%@.png", edge, edge, scale == 1 ? @"" : @"@2x"];
                    NSData *data = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
                    if (![data writeToFile:[output stringByAppendingPathComponent:file] atomically:YES]) return 4;
                }
            }
        }
    }
    return 0;
}
