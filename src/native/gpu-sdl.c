// Compute is independent of the window's SDL renderer. No swapchain, window
// or per-frame work is required. Each worker owns at most one device.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <d3dcompiler.h>
#include "../../windows/d3d11-filter.h"
#include "blur-source.h"
#define API __declspec(dllexport)
#else
#include <pthread.h>
#include <unistd.h>
#define API __attribute__((visibility("default")))
#endif
#include <SDL3/SDL.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "gpu-tiles.h"
#include "blur-spirv.h"

enum { NO_VIDEO = -1, NO_PIPELINE = -2, TEST_FAILED = -3, VULKAN = 1, D3D12 = 2, D3D11 = 3 };

typedef struct {
#ifdef _WIN32
    D3DFilter *dx11;
#endif
    SDL_GPUDevice *device;
    SDL_GPUComputePipeline *pipeline;
    SDL_GPUBuffer *a, *b;
    SDL_GPUTransferBuffer *upload, *download;
    Uint32 capacity;
} Context;

static void release_buffers(Context *c) {
    if (c->a) SDL_ReleaseGPUBuffer(c->device, c->a);
    if (c->b) SDL_ReleaseGPUBuffer(c->device, c->b);
    if (c->upload) SDL_ReleaseGPUTransferBuffer(c->device, c->upload);
    if (c->download) SDL_ReleaseGPUTransferBuffer(c->device, c->download);
    c->a = c->b = NULL;
    c->upload = c->download = NULL;
    c->capacity = 0;
}

static void destroy(Context *c) {
    if (!c->device) return;
    release_buffers(c);
    if (c->pipeline) SDL_ReleaseGPUComputePipeline(c->device, c->pipeline);
    SDL_DestroyGPUDevice(c->device);
    *c = (Context){0};
}

static int reserve(Context *c, Uint32 bytes) {
    if (bytes <= c->capacity) return 1;
    release_buffers(c);
    SDL_GPUBufferCreateInfo buf = {
        .usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,
        .size = bytes
    };
    c->a = SDL_CreateGPUBuffer(c->device, &buf);
    c->b = SDL_CreateGPUBuffer(c->device, &buf);
    SDL_GPUTransferBufferCreateInfo transfer = {.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = bytes};
    c->upload = SDL_CreateGPUTransferBuffer(c->device, &transfer);
    transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    c->download = SDL_CreateGPUTransferBuffer(c->device, &transfer);
    if (!c->a || !c->b || !c->upload || !c->download) {
        release_buffers(c);
        return 0;
    }
    c->capacity = bytes;
    return 1;
}

static int submit(void *ctx, Filter f, const float *input, float *output, int skip, int rows) {
    Context *c = ctx;
    Uint32 bytes = (Uint32)f.width * f.height * sizeof(float);
#ifdef _WIN32
    if (c->dx11) return dx11_dispatch(c->dx11, f, input, output, skip, rows);
#endif
    if (!reserve(c, bytes)) return 0;
    void *mapped = SDL_MapGPUTransferBuffer(c->device, c->upload, false);
    if (!mapped) return 0;
    memcpy(mapped, input, bytes);
    SDL_UnmapGPUTransferBuffer(c->device, c->upload);

    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(c->device);
    if (!cmd) return 0;
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cmd);
    if (!copy) goto cancel;
    SDL_UploadToGPUBuffer(copy, &(SDL_GPUTransferBufferLocation){c->upload, 0},
        &(SDL_GPUBufferRegion){c->a, 0, bytes}, false);
    SDL_EndGPUCopyPass(copy);

    // Separate passes ensure a device barrier between horizontal and vertical reads.
    for (f.vertical = 0; f.vertical < (f.radius < 0 ? 1 : 2); ++f.vertical) {
        SDL_GPUBuffer *src = f.vertical ? c->b : c->a;
        SDL_GPUStorageBufferReadWriteBinding dst = {.buffer = f.vertical ? c->a : c->b};
        SDL_PushGPUComputeUniformData(cmd, 0, &f, sizeof(f));
        SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(cmd, NULL, 0, &dst, 1);
        if (!pass) goto cancel;
        SDL_BindGPUComputePipeline(pass, c->pipeline);
        SDL_BindGPUComputeStorageBuffers(pass, 0, &src, 1);
        SDL_DispatchGPUCompute(pass, (f.width + 15) / 16, (dispatch_rows(&f) + 7) / 8, 1);
        SDL_EndGPUComputePass(pass);
    }

    copy = SDL_BeginGPUCopyPass(cmd);
    if (!copy) goto cancel;
    Uint32 count = (Uint32)rows * f.width * sizeof(float);
    SDL_DownloadFromGPUBuffer(copy, &(SDL_GPUBufferRegion){f.radius < 0 ? c->b : c->a, (Uint32)skip * f.width * sizeof(float), count},
        &(SDL_GPUTransferBufferLocation){c->download, 0});
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (!fence) return 0;
    bool ready = SDL_WaitForGPUFences(c->device, true, &fence, 1);
    SDL_ReleaseGPUFence(c->device, fence);
    if (!ready) return 0;
    mapped = SDL_MapGPUTransferBuffer(c->device, c->download, false);
    if (!mapped) return 0;
    memcpy(output, mapped, count);
    SDL_UnmapGPUTransferBuffer(c->device, c->download);
    return 1;
cancel:
    SDL_CancelGPUCommandBuffer(cmd);
    return 0;
}

static SDL_GPUComputePipeline *create_pipeline(SDL_GPUDevice *device, const void *code, size_t bytes) {
    SDL_GPUComputePipelineCreateInfo info = {
        .code = (const Uint8 *)blur_spirv, .code_size = sizeof(blur_spirv),
        .entrypoint = "main", .format = SDL_GPU_SHADERFORMAT_SPIRV,
        .num_readonly_storage_buffers = 1, .num_readwrite_storage_buffers = 1,
        .num_uniform_buffers = 1, .threadcount_x = 16, .threadcount_y = 8, .threadcount_z = 1
    };
    if (code) {
        info.format = SDL_GPU_SHADERFORMAT_DXBC;
        info.code = code;
        info.code_size = bytes;
    }
    return SDL_CreateGPUComputePipeline(device, &info);
}


#ifdef _WIN32
static int create_direct3d(Context *c, int api) {
    // Missing OS components must not prevent CPU-only startup.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return 0;
    pD3DCompile compile = (pD3DCompile)(void *)GetProcAddress(dll, "D3DCompile");
    ID3DBlob *bytecode = NULL;
    D3D_SHADER_MACRO macros[] = {{"AP_D3D11", "1"}, {NULL, NULL}};
    if (compile && SUCCEEDED(compile(blur_hlsl, blur_hlsl_len, "pixels.hlsl", api == D3D11 ? macros : NULL, NULL,
            "main", api == D3D11 ? "cs_5_0" : "cs_5_1", D3DCOMPILE_IEEE_STRICTNESS, 0, &bytecode, NULL))) {
        if (api == D3D11) {
            c->dx11 = dx11_open(ID3D10Blob_GetBufferPointer(bytecode), ID3D10Blob_GetBufferSize(bytecode));
        } else {
            c->pipeline = create_pipeline(c->device, ID3D10Blob_GetBufferPointer(bytecode),
                                          ID3D10Blob_GetBufferSize(bytecode));
        }
    }
    if (bytecode) ID3D10Blob_Release(bytecode);
    FreeLibrary(dll);
    return c->dx11 || c->pipeline;
}

#endif

static int open_sdl(Context *c, int forced) {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return NO_VIDEO;
    int status = 0;
    for (int api = VULKAN; api <= D3D12; ++api) {
#ifndef _WIN32
        if (api != VULKAN) break;
#endif
        if (forced && forced != api) continue;
        SDL_PropertiesID p = SDL_CreateProperties();
        if (!p) break;
        SDL_SetStringProperty(p, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, api == VULKAN ? "vulkan" : "direct3d12");
#ifdef SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN
        // Filter kernels need no graphics pipeline features. Requiring them can
        // exclude older hardware that still has all the needed compute support.
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_VERBOSE_BOOLEAN, false);
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_PREFERLOWPOWER_BOOLEAN, false);
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, false);
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_D3D12_ALLOW_FEWER_RESOURCE_SLOTS_BOOLEAN, true);
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_REQUIRE_HARDWARE_ACCELERATION_BOOLEAN, true);
#endif
        SDL_SetBooleanProperty(p, api == VULKAN ? SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN :
            SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXBC_BOOLEAN, true);
        c->device = SDL_CreateGPUDeviceWithProperties(p);
        SDL_DestroyProperties(p);
        if (!c->device) continue;
        if (api == VULKAN) c->pipeline = create_pipeline(c->device, NULL, 0);
#ifdef _WIN32
        else create_direct3d(c, api);
#endif
        if (c->pipeline && probe_filter(c, submit)) return api;
        if (c->pipeline) status = TEST_FAILED;
        else if (!status) status = NO_PIPELINE;
        destroy(c);
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return status;
}

static void close_gpu(Context *c) {
#ifdef _WIN32
    if (c->dx11) {
        dx11_close(c->dx11);
        c->dx11 = NULL;
    } else
#endif
    if (c->device) {
        destroy(c);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
}

static int open_gpu(Context *c) {
    // Explicit selection is useful for driver diagnostics. It never overrides CPU.
    const char *requested = getenv("APERTURE_GPU_API");
#ifdef _WIN32
    int forced = 0;
    if (requested && !strcmp(requested, "direct3d11")) forced = D3D11;
    if (requested && !strcmp(requested, "direct3d12")) forced = D3D12;
    if (requested && !strcmp(requested, "vulkan")) forced = VULKAN;
    int result = forced == D3D11 ? 0 : open_sdl(c, forced);
    if (result > 0 || (forced && forced != D3D11)) return result;
    if (create_direct3d(c, D3D11)) {
        if (probe_filter(c, submit)) return D3D11;
        close_gpu(c);
        return TEST_FAILED;
    }
    return result;
#else
    // SDL 3.2 can silently use software Vulkan. Avoid competing for CPU
    // cores on machines without render nodes. An explicit diagnostic run
    // can exercise the pipeline with a software ICD, including headless CI.
    int forced = requested && !strcmp(requested, "vulkan");
    if (!forced && access("/dev/nvidiactl", R_OK|W_OK)) {
        int found = 0;
        for (int i = 128; i < 192 && !found; ++i) {
            char path[64];
            SDL_snprintf(path, sizeof path, "/dev/dri/renderD%d", i);
            found = !access(path, R_OK|W_OK);
        }
        if (!found) return 0;
    }
    return open_sdl(c, VULKAN);
#endif
}

static Context worker;
static char name[512];
static int status;
#ifdef _WIN32
static SRWLOCK guard = SRWLOCK_INIT;
static void lock_gpu(void) { AcquireSRWLockExclusive(&guard); }
static void unlock_gpu(void) { ReleaseSRWLockExclusive(&guard); }
#else
static pthread_mutex_t guard = PTHREAD_MUTEX_INITIALIZER;
static void lock_gpu(void) { pthread_mutex_lock(&guard); }
static void unlock_gpu(void) { pthread_mutex_unlock(&guard); }
#endif

static int active(void) {
#ifdef _WIN32
    if (worker.dx11) return 1;
#endif
    return worker.device != NULL;
}

API int ap_gpu_status(void) {
    static int checked;
    lock_gpu();
    if (!checked) {
        Context c = {0};
        status = open_gpu(&c);
        if (status > 0) {
#ifdef _WIN32
            const char *adapter = c.dx11 ? dx11_adapter(c.dx11) :
                SDL_GetStringProperty(SDL_GetGPUDeviceProperties(c.device), SDL_PROP_GPU_DEVICE_NAME_STRING, "GPU");
#else
            const char *adapter = SDL_GetGPUDeviceDriver(c.device);
#endif
            SDL_utf8strlcpy(name, adapter ? adapter : "GPU", sizeof(name));
            close_gpu(&c);
        }
        checked = 1;
    }
    unlock_gpu();
    return status;
}

API const char *ap_gpu_name(void) {
    ap_gpu_status();
    return name;
}

int gpu_prepare(void) {
    lock_gpu();
    int ready = active() || open_gpu(&worker) > 0;
    unlock_gpu();
    return ready;
}

void gpu_shutdown(void) {
    lock_gpu();
    close_gpu(&worker);
    unlock_gpu();
}

int gpu_blur(float *data, int w, int h, const double *weights, int length) {
    lock_gpu();
    int ok = active() && blur_tiles(&worker, submit, data, w, h, weights, length);
    unlock_gpu();
    return ok;
}

int gpu_mask(uint64_t *edited, const uint64_t *original, const uint64_t *weights,
             int count, int size, int w, int h, int flags) {
    lock_gpu();
    int ok = active() && mask_tiles(&worker, submit, edited, original, weights, count, size, w, h, flags);
    unlock_gpu();
    return ok;
}
int gpu_apply(int op, uint64_t *dest, int capacity, const uint64_t *source, int count,
              const double *params, int length) {
    lock_gpu();
    int ok = active() && pixel_tiles(&worker, submit, op, dest, capacity, source, count, params, length);
    unlock_gpu();
    return ok;
}
