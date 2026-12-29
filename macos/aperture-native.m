// Narrow native bridge for AppKit layout and the Float32 compute worker.
// State belongs to one graph worker. The window process never processes pixels.
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <mach/mach.h>
#import <math.h>
#import <unistd.h>
#import <stdatomic.h>

#define API __attribute__((visibility("default")))
#include "../src/native/gpu-worker.h"
#include "../src/native/gpu-tiles.h"
#include "../src/native/posix-blur.h"
#include "aperture-shader.h"
#include "transfer.inc"

static _Atomic BOOL englishUI;
static id<MTLDevice> device;
static id<MTLCommandQueue> queue;
static id<MTLComputePipelineState> kernel;
static id<MTLBuffer> planeA, planeB;

static int metalSubmit(void *ctx, Filter f, const float *src, float *out, int skip, int rows) {
    (void)ctx;
    @autoreleasepool {
        size_t bytes = (size_t)f.width*f.height*sizeof(float);
        if (bytes > device.maxBufferLength) return 0;
        if (planeA.length < bytes || planeB.length < bytes) {
            planeA = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
            planeB = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
            if (!planeA || !planeB) return 0;
        }
        memcpy(planeA.contents, src, bytes);
        id<MTLCommandBuffer> cmd = [queue commandBuffer];
        if (!cmd) return 0;
        int groups = (dispatch_rows(&f) + 7) / 8;
        for (f.vertical = 0; f.vertical < (f.radius < 0 ? 1 : 2); ++f.vertical) {
            id<MTLComputeCommandEncoder> encoder = [cmd computeCommandEncoder];
            if (!encoder) return 0;
            [encoder setComputePipelineState:kernel];
            [encoder setBuffer:f.vertical ? planeB : planeA offset:0 atIndex:0];
            [encoder setBuffer:f.vertical ? planeA : planeB offset:0 atIndex:1];
            [encoder setBytes:&f length:sizeof f atIndex:2];
            [encoder dispatchThreadgroups:MTLSizeMake((f.width+15)/16,groups,1)
                    threadsPerThreadgroup:MTLSizeMake(16,8,1)];
            [encoder endEncoding];
        }
        [cmd commit];
        [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted) return 0;
        const float *result = f.radius < 0 ? planeB.contents : planeA.contents;
        memcpy(out, result + (size_t)skip*f.width, (size_t)rows*f.width*sizeof(float));
        return 1;
    }
}

int gpu_prepare(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        device = MTLCreateSystemDefaultDevice();
        if (!device) return;
        NSString *source = [@"#define AP_METAL 1\n" stringByAppendingString:
            [[NSString alloc] initWithBytes:aperture_shader length:aperture_shader_len encoding:NSUTF8StringEncoding]];
        MTLCompileOptions *options = [MTLCompileOptions new];
        if (@available(macOS 15.0,*)) options.mathMode = MTLMathModeSafe;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        else options.fastMathEnabled = NO;
#pragma clang diagnostic pop
        NSError *error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:source options:options error:&error];
        id<MTLFunction> function = [library newFunctionWithName:@"aperture"];
        if (function) kernel = [device newComputePipelineStateWithFunction:function error:&error];
        if (kernel) queue = [device newCommandQueue];
        if (!queue || !probe_filter(NULL, metalSubmit)) {
            if (getenv("APERTURE_GPU_DIAGNOSTICS")) NSLog(@"Aperture Metal probe failed: %@", error);
            queue = nil;
            kernel = nil;
        }
    });
    return kernel && queue;
}

void gpu_shutdown(void) { planeA = nil; planeB = nil; }
int gpu_blur(float *data, int w, int h, const double *weights, int length) {
    return blur_tiles(NULL, metalSubmit, data, w, h, weights, length);
}
int gpu_mask(uint64_t *edited, const uint64_t *original, const uint64_t *weights,
             int count, int size, int w, int h, int flags) {
    return mask_tiles(NULL, metalSubmit, edited, original, weights, count, size, w, h, flags);
}
int gpu_apply(int op, uint64_t *dest, int capacity, const uint64_t *source, int count,
              const double *params, int length) {
    return pixel_tiles(NULL, metalSubmit, op, dest, capacity, source, count, params, length);
}
int ap_gpu_status(void) { return gpu_prepare() ? 4 : 0; }
const char *ap_gpu_name(void) { return device.name.UTF8String ?: ""; }

static void watchMemory(uint64_t limit) {
    static dispatch_source_t timer;
    static _Atomic uint64_t currentLimit;
    // A reused preview process may receive new preferences for each job.
    atomic_store(&currentLimit, limit);
    if (timer) return;
    timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
                                   dispatch_get_global_queue(QOS_CLASS_UTILITY,0));
    dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, 100*NSEC_PER_MSEC, 10*NSEC_PER_MSEC);
    dispatch_source_set_event_handler(timer, ^{
        task_vm_info_data_t info;
        mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
        if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) == KERN_SUCCESS &&
            info.phys_footprint > atomic_load(&currentLimit)) {
            const char *message = englishUI
                ? "The graph worker exceeded its memory limit. Adjust the limit in Processing settings.\n"
                : "Превышен лимит памяти процесса графа. Измените его в настройках вычислений.\n";
            (void)write(STDERR_FILENO, message, strlen(message));
            _exit(78);
        }
    });
    dispatch_resume(timer);
}

int aperture_control(int command, int value, int workers, int memory) {
    @autoreleasepool {
        switch (command) {
        case 5: englishUI = value != 0; return 1;
        case 4: {
            englishUI = value != 0;
            if (![NSThread isMainThread]) return 0;
            for (NSWindow *window in NSApp.windows) {
                if (![window isKindOfClass:NSPanel.class] &&
                    ([window.title isEqualToString:@"Апертура"] || [window.title isEqualToString:@"Aperture"])) {
                    window.title = englishUI ? @"Aperture" : @"Апертура";
                    break;
                }
            }
            return 1;
        }
        case 3: {
            NSURL *url = [NSBundle.mainBundle.executableURL.URLByDeletingLastPathComponent
                          URLByAppendingPathComponent:@"aperture-update"];
            if (!url) return 0;
            NSTask *task = [NSTask new];
            task.executableURL = url;
            task.arguments = @[[NSString stringWithFormat:@"%d", getpid()], value ? @"en" : @"ru"];
            task.currentDirectoryURL = [NSURL fileURLWithPath:NSTemporaryDirectory()];
            return [task launchAndReturnError:nil] ? 1 : 0;
        }
        case 0: return MTLCreateSystemDefaultDevice() != nil;
        case 1:
            ap_configure(value, workers);
            if (memory > 0 && memory <= 256) watchMemory((uint64_t)memory << 30);
            return ap_compute_mode() == GPU_RECIPE ? 2 : 1;
        case 2: {
            if (![NSThread isMainThread] || value < 75 || value > 175) return 0;
            NSWindow *window = NSApp.mainWindow ?: NSApp.keyWindow;
            // Tests, background launches and in-app sheets need not have a
            // key or main window yet. Scale only Aperture's document view.
            if (!window || [window isKindOfClass:NSPanel.class]) {
                for (NSWindow *candidate in NSApp.windows) {
                    if (![candidate isKindOfClass:NSPanel.class] && ([candidate.title isEqualToString:@"Апертура"] || [candidate.title isEqualToString:@"Aperture"])) {
                        window = candidate;
                        break;
                    }
                }
            }
            NSView *view = window.contentView;
            if (!view || [window isKindOfClass:NSPanel.class]) return 0;
            NSSize size = view.frame.size;
            size.width *= 100.0/value;
            size.height *= 100.0/value;
            if (size.width < 1 || size.height < 1) return 0;
            if (!NSEqualSizes(view.bounds.size, size)) {
                [view setBoundsSize:size];
                [view setNeedsDisplay:YES];
            }
            return 1;
        }
        default: return 0;
        }
    }
}

int aperture_blur(float *data, int w, int h, const double *weights, int count) {
    return ap_blur(data, w, h, weights, count);
}

char *aperture_folder(const char *current) {
    @autoreleasepool {
        if (![NSThread isMainThread]) return NULL;
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseDirectories = YES;
        panel.canChooseFiles = NO;
        panel.canCreateDirectories = YES;
        panel.allowsMultipleSelection = NO;
        panel.prompt = englishUI ? @"Choose" : @"Выбрать";
        if (current && current[0]) panel.directoryURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:current] isDirectory:YES];
        if ([panel runModal] != NSModalResponseOK || !panel.URL.isFileURL) return NULL;
        const char *path = panel.URL.path.UTF8String;
        return path ? strdup(path) : NULL;
    }
}
