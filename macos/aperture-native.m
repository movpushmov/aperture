// Narrow native bridge for AppKit layout and the separable floating-point filter.
// State belongs to one graph worker. The window process never processes pixels.
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <mach/mach.h>
#import <math.h>
#import <unistd.h>
#import <stdatomic.h>

static int backend = 1, threads;
static _Atomic BOOL englishUI;
static id<MTLDevice> device;
static id<MTLCommandQueue> queue;
static id<MTLComputePipelineState> kernel;

static BOOL prepareMetal(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        device = MTLCreateSystemDefaultDevice();
        if (!device) return;
        NSString *source =
            @"#include <metal_stdlib>\nusing namespace metal;\n"
             "kernel void blur(device const float *a [[buffer(0)]], device float *b [[buffer(1)]],"
             " constant float *weights [[buffer(2)]], constant int4 &shape [[buffer(3)]],"
             " uint2 xy [[thread_position_in_grid]]) {"
             " int2 pos=int2(xy); int r=shape.z; if(any(pos>=shape.xy)) return;"
             " int i = pos.y*shape.x+pos.x; float total=0.f, support=0.f;"
             " for(int k=-r;k<=r;k++){"
             " int2 p=clamp(pos+(shape.w==0?int2(k,0):int2(0,k)),int2(0),shape.xy-1);"
             " float v=a[p.y*shape.x+p.x]; if(!isfinite(v)) continue;"
             " float w=weights[k+r]; total+=v*w; support+=w;"
             " } b[i]=support>0.f?total/support:a[i]; }";
        MTLCompileOptions *options = [MTLCompileOptions new];
        if (@available(macOS 15.0,*)) options.mathMode = MTLMathModeSafe;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        else options.fastMathEnabled = NO;
#pragma clang diagnostic pop
        NSError *error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:source options:options error:&error];
        if (!library) return;
        kernel = [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"blur"] error:&error];
        queue = [device newCommandQueue];
    });
    return kernel && queue;
}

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
            threads = MAX(0, MIN(64, workers));
            backend = (value == 1 || !prepareMetal()) ? 1 : 2;
            if (memory > 0 && memory <= 256) watchMemory((uint64_t)memory << 30);
            return backend;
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

static BOOL gpuBlur(float *data, int w, int h, const double *weights, int count) {
    const size_t length = (size_t)w*h*sizeof(float);
    if (length > device.maxBufferLength || count > 1023) return NO;
    // Rare extremes can overflow a float accumulator. Preserve CPU semantics.
    for (size_t i=0; i<(size_t)w*h; ++i)
        if (isfinite(data[i]) && fabsf(data[i]) > FLT_MAX/(count+1)) return NO;
    float coefficients[1023];
    for (int i=0; i<count; ++i) coefficients[i]=(float)weights[i];
    id<MTLBuffer> a=[device newBufferWithBytes:data length:length options:MTLResourceStorageModeShared];
    id<MTLBuffer> b=[device newBufferWithLength:length options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> cmd=[queue commandBuffer];
    if (!a || !b || !cmd) return NO;
    for (int pass=0; pass<2; ++pass) {
        int spec[]={w,h,count/2,pass};
        id<MTLComputeCommandEncoder> encoder=[cmd computeCommandEncoder];
        if (!encoder) return NO;
        [encoder setComputePipelineState:kernel];
        [encoder setBuffer:pass?b:a offset:0 atIndex:0];
        [encoder setBuffer:pass?a:b offset:0 atIndex:1];
        [encoder setBytes:coefficients length:count*sizeof(float) atIndex:2];
        [encoder setBytes:spec length:sizeof spec atIndex:3];
        [encoder dispatchThreadgroups:MTLSizeMake((w+15)/16,(h+15)/16,1)
                threadsPerThreadgroup:MTLSizeMake(16,16,1)];
        [encoder endEncoding];
    }
    [cmd commit];
    [cmd waitUntilCompleted];
    if (cmd.status != MTLCommandBufferStatusCompleted) return NO;
    memcpy(data,a.contents,length);
    return YES;
}

int aperture_blur(float *data, int w, int h, const double *weights, int count) {
    if (!data || !weights || w<1 || h<1 || (int64_t)w*h>INT_MAX || count<1 || !(count&1) || count>8191) return 0;
    @autoreleasepool {
        if (backend==2 && gpuBlur(data,w,h,weights,count)) return 2;
        float *tmp=malloc((size_t)w*h*sizeof *tmp);
        if (!tmp) return 0;
        const int n=MIN(h,threads?threads:(int)NSProcessInfo.processInfo.activeProcessorCount);
        for (int pass=0; pass<2; ++pass) {
            const float *a=pass?tmp:data;
            float *b=pass?data:tmp;
            dispatch_apply(n,dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^(size_t slot){
                const int end=(int)((slot+1)*h/n), r=count/2;
                for (int y=(int)(slot*h/n);y<end;++y) for (int x=0;x<w;++x) {
                    double total=0, support=0;
                    for (int k=-r;k<=r;++k) {
                        const int xx=pass?x:MAX(0,MIN(w-1,x+k));
                        const int yy=pass?MAX(0,MIN(h-1,y+k)):y;
                        float v=a[yy*w+xx];
                        if (!isfinite(v)) continue;
                        total+=v*weights[k+r]; support+=weights[k+r];
                    }
                    b[y*w+x]=support>0?(float)(total/support):a[y*w+x];
                }
            });
        }
        free(tmp);
        return 1;
    }
}

// A user-selected directory is returned as an owned UTF-8 string. Cancellation
// leaves the previous destination intact.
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
