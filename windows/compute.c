// Windows worker primitives. Keep the CPU recipe byte-compatible with the
// portable implementation, including Float32 rounding between the two passes.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include "gpu.h"
#include "frame-cache.h"

#define API __declspec(dllexport)
#define BLOCK_BYTES (256 * 1024)
#define LANES 64
#define MAX_WORKERS 16

// Hash from a single sequential handle. The caller also checks the original
// path and metadata on both sides of this call.
API int ap_sha256_file(const wchar_t *path, int expected, unsigned char *digest) {
    if (!path || !digest || expected <= 0) return 0;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    if (ap_cached(file, expected, digest, NULL)) { CloseHandle(file); return 1; }
    const int length = expected;
    int ok = 0;
    BCRYPT_ALG_HANDLE provider = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    unsigned char *buf = malloc(BLOCK_BYTES);
    LARGE_INTEGER size;
    DWORD got;
    if (!buf || GetFileType(file) != FILE_TYPE_DISK || !GetFileSizeEx(file, &size) ||
        size.QuadPart != expected ||
        BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0 ||
        BCryptCreateHash(provider, &hash, NULL, 0, NULL, 0, 0) < 0) goto done;
    while (expected > 0) {
        DWORD count = expected > BLOCK_BYTES ? BLOCK_BYTES : expected;
        if (!ReadFile(file, buf, count, &got, NULL) || got != count ||
            BCryptHashData(hash, buf, got, 0) < 0) goto done;
        expected -= (int)got;
    }
    ok = ReadFile(file, buf, 1, &got, NULL) && got == 0 &&
         BCryptFinishHash(hash, digest, 32, 0) >= 0;
done:
    if (ok) ap_keep(file, path, length, digest, NULL);
    if (hash) BCryptDestroyHash(hash);
    if (provider) BCryptCloseAlgorithmProvider(provider, 0);
    free(buf);
    CloseHandle(file);
    return ok;
}

typedef struct {
    const float *input;
    float *output;
    const double *kernel;
    int w, h, radius, start, end, vertical;
} Stripe;

static inline int clamp_index(int x, int limit) {
    return x < 0 ? 0 : x >= limit ? limit - 1 : x;
}

static DWORD WINAPI filter_rows(void *arg) {
    const Stripe *s = arg;
    for (int y = s->start; y < s->end; ++y) {
        for (int x = 0; x < s->w; x += LANES) {
            const int n = s->w - x < LANES ? s->w - x : LANES;
            double sum[LANES] = {0}, support[LANES] = {0};
            // Iterate across contiguous pixels even in the vertical pass.
            // The order of accumulation for each pixel is unchanged.
            for (int k = -s->radius; k <= s->radius; ++k) {
                const double weight = s->kernel[k + s->radius];
                const int yy = s->vertical ? clamp_index(y + k, s->h) : y;
                const float *row = s->input + (size_t)yy * s->w;
                const int base = s->vertical ? x : x + k;
                if (base >= 0 && base + n <= s->w) {
                    for (int i = 0; i < n; ++i) {
                        double v = row[base + i];
                        if (isfinite(v)) { sum[i] += v * weight; support[i] += weight; }
                    }
                } else {
                    for (int i = 0; i < n; ++i) {
                        double v = row[clamp_index(base + i, s->w)];
                        if (isfinite(v)) { sum[i] += v * weight; support[i] += weight; }
                    }
                }
            }
            size_t at = (size_t)y * s->w + x;
            for (int i = 0; i < n; ++i)
                s->output[at+i] = support[i] > 0 ? (float)(sum[i] / support[i]) : s->input[at+i];
        }
    }
    return 0;
}

static void run_pass(Stripe job, int count) {
    Stripe jobs[MAX_WORKERS];
    HANDLE running[MAX_WORKERS];
    int used = 0;
    for (int i = 0; i < count; ++i) {
        jobs[i] = job;
        jobs[i].start = (int)((int64_t)job.h * i / count);
        jobs[i].end = (int)((int64_t)job.h * (i + 1) / count);
        HANDLE thread = i + 1 == count ? NULL : CreateThread(NULL, 0, filter_rows, &jobs[i], 0, NULL);
        if (thread) running[used++] = thread;
        else filter_rows(&jobs[i]);
    }
    for (int i = 0; i < used; ++i) {
        WaitForSingleObject(running[i], INFINITE);
        CloseHandle(running[i]);
    }
}

enum { GPU_RECIPE = 3, NO_DEVICE = -2, DEVICE_FAILED = -1 };
static LONG thread_limit, mode;

// Preferences are Auto=0, CPU=1, GPU=2. Recipe IDs remain independent:
// 0 is the existing Windows CPU recipe, 3 is Windows GPU. Do not start
// SDL in a preview or branch worker that never uses a spatial filter.
static LONG points;
API int ap_configure(int backend, int threads) {
    InterlockedExchange(&points, backend == 2);
    InterlockedExchange(&thread_limit, threads > 0 ? threads : 0);
    int recipe = backend == 0 || backend == 2 ? GPU_RECIPE : 0;
    InterlockedExchange(&mode, recipe);
    return recipe;
}

// Resolve only for spatial nodes. On a machine without compute support the
// first lookup can reuse the CPU cache. A mid-operation failure is distinct.
static int resolve_mode(void) {
    int requested = (int)InterlockedCompareExchange(&mode, 0, 0);
    if (requested == GPU_RECIPE && !gpu_prepare()) {
        InterlockedCompareExchange(&mode, NO_DEVICE, GPU_RECIPE);
        return NO_DEVICE;
    }
    return requested;
}

API int ap_compute_mode(void) {
    int active = resolve_mode();
    return active == NO_DEVICE ? 0 : active;
}

// Keep automatic CPU point recipes bit-identical. Explicit GPU operations
// use a distinct cache identity because device arithmetic is Float32.
API int ap_point_mode(void) {
    int requested = (int)InterlockedCompareExchange(&points, 0, 0);
    if (requested < 0) return 5;
    return requested && resolve_mode() == GPU_RECIPE ? 4 : 0;
}

API int ap_points(int op, uint64_t *cells, int count, const double *params, int length) {
    if (!cells || !params || count <= 0 || count > 100000000 || op < 1 || op > 9) return 0;
    if (ap_point_mode() == 4) {
        if (gpu_points(op, cells, count, params, length)) return 2;
        InterlockedExchange(&points, -1);
    }
    // No format conversion or allocation on the CPU midtone path. Preserve
    // the same Double intermediates, order and missing value as tone.te.
    if (op != 1 || length != 3) return 0;
    double black = params[0], white = params[1], mid = params[2];
    if (!(black < white && mid > 0 && mid < 1)) return 0;
    for (int i = 0; i < count; ++i) {
        uint32_t bits = (uint32_t)cells[i];
        float v;
        memcpy(&v, &bits, sizeof(v));
        if (!isfinite(v)) { cells[i] = 0x7fc00000u; continue; }
        double x = v <= black ? 0 : v >= white ? 1 : ((double)v - black) / (white - black);
        if (x > 0 && x < 1 && mid != 0.5) {
            double bright = x * (1.0 - mid);
            x = bright / (bright + (1.0 - x) * mid);
        }
        v = (float)x;
        memcpy(&bits, &v, sizeof(bits));
        cells[i] = bits;
    }
    return 1;
}

API void ap_finish(void) {
    InterlockedExchange(&points, 0);
    InterlockedExchange(&mode, 0);
    gpu_shutdown();
}

API int ap_blur(float *data, int w, int h, const double *kernel, int length) {
    if (!data || !kernel || w < 1 || h < 1 || w > INT_MAX - 256 || h > INT_MAX - 256 ||
        (int64_t)w * h > INT_MAX || length < 1 || length > 73 || !(length & 1)) return 0;
    int requested = resolve_mode();
    if (requested == GPU_RECIPE) {
        if (gpu_blur(data, w, h, kernel, length)) return 2;
        // Stop retrying for each channel and iteration of this worker.
        InterlockedExchange(&mode, DEVICE_FAILED);
    }
    size_t pixels = (size_t)w * h;
    float *temp = malloc(pixels * sizeof(float));
    if (!temp) return 0;
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    int threads = (int)info.dwNumberOfProcessors;
    int limit = (int)InterlockedCompareExchange(&thread_limit, 0, 0);
    if (limit > 0 && threads > limit) threads = limit;
    if (threads > MAX_WORKERS) threads = MAX_WORKERS;
    if (threads > h) threads = h;
    // Avoid thread startup on small images and thumbnails.
    while (threads > 1 && pixels / threads < 65536) --threads;
    if (threads < 1) threads = 1;
    run_pass((Stripe){data, temp, kernel, w, h, length/2, 0, 0, 0}, threads);
    run_pass((Stripe){temp, data, kernel, w, h, length/2, 0, 0, 1}, threads);
    free(temp);
    return requested == 0 ? 1 : 3;
}
