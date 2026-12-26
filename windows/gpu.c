// Compute is independent of the window's SDL renderer. No swapchain, window
// or per-frame work is required. Each worker owns at most one device.
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <d3dcompiler.h>
#include <SDL3/SDL.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "gpu.h"
#include "blur-spirv.h"
#include "blur-source.h"

#define API __declspec(dllexport)
#define TILE_PIXELS (4 * 1024 * 1024)
enum { NO_VIDEO = -1, NO_PIPELINE = -2, TEST_FAILED = -3, VULKAN = 1, D3D12 = 2, D3D11 = 3 };

#include "d3d11-filter.h"

typedef struct {
    D3DFilter *dx11;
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

static int dispatch(Context *c, Filter f, const float *input, float *output, int skip, int rows) {
    Uint32 bytes = (Uint32)f.width * f.height * sizeof(float);
    if (c->dx11) return dx11_dispatch(c->dx11, f, input, output, skip, rows);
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
        SDL_DispatchGPUCompute(pass, (f.width + 15) / 16, (f.height + 7) / 8, 1);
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

static SDL_GPUComputePipeline *create_pipeline(SDL_GPUDevice *device, ID3DBlob *bytecode) {
    SDL_GPUComputePipelineCreateInfo info = {
        .code = (const Uint8 *)blur_spirv, .code_size = sizeof(blur_spirv),
        .entrypoint = "main", .format = SDL_GPU_SHADERFORMAT_SPIRV,
        .num_readonly_storage_buffers = 1, .num_readwrite_storage_buffers = 1,
        .num_uniform_buffers = 1, .threadcount_x = 16, .threadcount_y = 8, .threadcount_z = 1
    };
    if (bytecode) {
        info.format = SDL_GPU_SHADERFORMAT_DXBC;
        info.code = ID3D10Blob_GetBufferPointer(bytecode);
        info.code_size = ID3D10Blob_GetBufferSize(bytecode);
    }
    return SDL_CreateGPUComputePipeline(device, &info);
}


static int create_direct3d(Context *c, int api) {
    // Missing OS components must not prevent CPU-only startup.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return 0;
    pD3DCompile compile = (pD3DCompile)(void *)GetProcAddress(dll, "D3DCompile");
    ID3DBlob *bytecode = NULL;
    D3D_SHADER_MACRO macros[] = {{"AP_D3D11", "1"}, {NULL, NULL}};
    if (compile && SUCCEEDED(compile(blur_hlsl, blur_hlsl_len, "blur.hlsl", api == D3D11 ? macros : NULL, NULL,
            "main", api == D3D11 ? "cs_5_0" : "cs_5_1", D3DCOMPILE_IEEE_STRICTNESS, 0, &bytecode, NULL))) {
        if (api == D3D11) {
            c->dx11 = dx11_open(ID3D10Blob_GetBufferPointer(bytecode), ID3D10Blob_GetBufferSize(bytecode));
        } else {
            c->pipeline = create_pipeline(c->device, bytecode);
        }
    }
    if (bytecode) ID3D10Blob_Release(bytecode);
    FreeLibrary(dll);
    return c->dx11 || c->pipeline;
}

// A device name alone does not prove compute support. Exercise both passes,
// edge replication, non-finite samples, dispatch bounds and readback.
static int self_test(Context *c) {
    Filter f = {.width = 3, .height = 2, .radius = 1, .weights = {1, 2, 1}};
    const float pixels[] = {0, 4, 0, NAN, 0, 0};
    const float expected[] = {0.75f, 1.5f, 0.75f, 0.25f, 0.5f, 0.25f};
    float result[6];
    if (!dispatch(c, f, pixels, result, 0, 2)) return 0;
    for (int i = 0; i < 6; ++i)
        if (!isfinite(result[i]) || fabsf(result[i] - expected[i]) > 1e-5f) return 0;
    return 1;
}

static int open_sdl(Context *c, int forced) {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return NO_VIDEO;
    int status = 0;
    for (int api = VULKAN; api <= D3D12; ++api) {
        if (forced && forced != api) continue;
        SDL_PropertiesID p = SDL_CreateProperties();
        if (!p) break;
        SDL_SetStringProperty(p, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, api == VULKAN ? "vulkan" : "direct3d12");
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
        SDL_SetBooleanProperty(p, api == VULKAN ? SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN :
            SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXBC_BOOLEAN, true);
        c->device = SDL_CreateGPUDeviceWithProperties(p);
        SDL_DestroyProperties(p);
        if (!c->device) continue;
        if (api == VULKAN) c->pipeline = create_pipeline(c->device, NULL);
        else create_direct3d(c, api);
        if (c->pipeline && self_test(c)) return api;
        if (c->pipeline) status = TEST_FAILED;
        else if (!status) status = NO_PIPELINE;
        destroy(c);
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return status;
}

static void close_gpu(Context *c) {
    if (c->dx11) {
        dx11_close(c->dx11);
        c->dx11 = NULL;
    } else if (c->device) {
        destroy(c);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
}

static int open_gpu(Context *c) {
    // Explicit selection is useful for driver diagnostics. It never overrides CPU.
    const char *requested = getenv("APERTURE_GPU_API");
    int forced = 0;
    if (requested && !strcmp(requested, "direct3d11")) forced = D3D11;
    if (requested && !strcmp(requested, "direct3d12")) forced = D3D12;
    if (requested && !strcmp(requested, "vulkan")) forced = VULKAN;
    int result = forced == D3D11 ? 0 : open_sdl(c, forced);
    if (result > 0 || (forced && forced != D3D11)) return result;
    if (create_direct3d(c, D3D11)) {
        if (self_test(c)) return D3D11;
        close_gpu(c);
        return TEST_FAILED;
    }
    return result;
}

static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static char name[512];
static int status;
static BOOL CALLBACK probe(PINIT_ONCE init, void *param, void **context) {
    (void)init; (void)param; (void)context;
    Context c = {0};
    status = open_gpu(&c);
    if (status > 0) {
        SDL_utf8strlcpy(name, c.dx11 ? dx11_adapter(c.dx11) : SDL_GetStringProperty(SDL_GetGPUDeviceProperties(c.device),
            SDL_PROP_GPU_DEVICE_NAME_STRING, "GPU"), sizeof(name));
        close_gpu(&c);
    }
    return TRUE;
}

API int ap_gpu_status(void) {
    InitOnceExecuteOnce(&once, probe, NULL, NULL);
    return status;
}

API const char *ap_gpu_name(void) {
    ap_gpu_status();
    return name;
}

static Context worker;
static SRWLOCK lock = SRWLOCK_INIT;

int gpu_prepare(void) {
    AcquireSRWLockExclusive(&lock);
    int ready = worker.device != NULL || worker.dx11 != NULL || open_gpu(&worker) > 0;
    ReleaseSRWLockExclusive(&lock);
    return ready;
}

void gpu_shutdown(void) {
    AcquireSRWLockExclusive(&lock);
    close_gpu(&worker);
    ReleaseSRWLockExclusive(&lock);
}

int gpu_blur(float *data, int w, int h, const double *weights, int length) {
    Filter f = {.width = w, .radius = length / 2};
    // The halo around each tile gives identical neighbours at tile boundaries.
    int rows = TILE_PIXELS / w;
    if (rows > 65535 * 8) rows = 65535 * 8;
    if (w > 65535 * 16 || rows <= 2 * f.radius) return 0;
    rows -= 2 * f.radius;
    for (int i = 0; i < length; ++i) f.weights[i] = (float)weights[i];

    // Never publish a partial GPU result. A failed tile can be retried on the
    // CPU with the untouched original, including failures on the final tile.
    size_t bytes = (size_t)w * h * sizeof(float);
    float *output = h > rows ? malloc(bytes) : data;
    if (!output) return 0;
    AcquireSRWLockExclusive(&lock);
    int ok = worker.device != NULL || worker.dx11 != NULL;
    for (int y = 0; ok && y < h; ) {
        int count = h - y < rows ? h - y : rows;
        int top = y > f.radius ? y - f.radius : 0;
        int end = y + count;
        f.height = (h - end > f.radius ? end + f.radius : h) - top;
        ok = dispatch(&worker, f, data + (size_t)top * w, output + (size_t)y * w, y - top, count);
        y = end;
    }
    ReleaseSRWLockExclusive(&lock);
    if (output != data) {
        if (ok) memcpy(data, output, bytes);
        free(output);
    }
    return ok;
}

// A Teyra Float32 sample occupies the low half of an eight-byte scalar.
// Stage into plane-major tiles, commit only after every readback succeeds.
int gpu_points(int op, uint64_t *cells, int count, const double *params, int length) {
    static const int inputs[]  = {0,1,1,1,3,3,3,3,4,2};
    static const int outputs[] = {0,1,1,1,3,3,3,1,3,1};
    static const int args[]    = {0,3,16,2,1,1,1,1,1,1};
    if (op < 1 || op > 9 || length != args[op] || count % inputs[op]) return 0;
    const int n = count / inputs[op], channels = outputs[op];
    const int tile = min(n, TILE_PIXELS / inputs[op]);
    Filter f = {.radius = -op, .width=1024};
    for (int i = 0; i < length; ++i) {
        f.weights[i] = (float)params[i];
        if (!isfinite(f.weights[i])) return 0;
    }
    if (op == 1 && (!(f.weights[0] < f.weights[1]) || !isfinite(f.weights[1]-f.weights[0]) ||
                    !(f.weights[2] > 0 && f.weights[2] < 1))) return 0;
    if (op == 5 && f.weights[0] <= 0) return 0;
    size_t capacity = ((size_t)tile * inputs[op] + 1023) / 1024 * 1024;
    float *stage = calloc(capacity, sizeof(*stage));
    float *out = malloc((size_t)n * channels * sizeof(*out));
    if (!stage || !out) { free(stage); free(out); return 0; }
    AcquireSRWLockExclusive(&lock);
    int ok = worker.device != NULL || worker.dx11 != NULL;
    for (int at = 0; ok && at < n; at += tile) {
        int size = min(n-at, tile);
        f.height = (size * inputs[op] + f.width - 1) / f.width;
        f.weights[75] = (float)size;
        for (int c = 0; c < inputs[op]; ++c) {
            for (int i = 0; i < size; ++i) {
                uint32_t bits = (uint32_t)cells[c*n+at+i];
                memcpy(&stage[c*size+i], &bits, sizeof(bits));
            }
        }
        if (!dispatch(&worker, f, stage, stage, 0, f.height)) { ok = 0; break; }
        for (int c = 0; c < channels; ++c) {
            for (int i = 0; i < size; ++i) {
                float value = stage[c*size+i];
                if (isinf(value) || (isnan(value) && (op == 3 || op == 5) &&
                    ((uint32_t)cells[c*n+at+i] & 0x7f800000u) != 0x7f800000u)) ok = 0;
                out[c*n+at+i] = value;
            }
        }
    }
    ReleaseSRWLockExclusive(&lock);
    if (ok) for (int i = 0; i < n*channels; ++i) {
        uint32_t bits;
        memcpy(&bits, &out[i], sizeof(bits));
        cells[i] = bits;
    }
    free(stage);
    free(out);
    return ok;
}
