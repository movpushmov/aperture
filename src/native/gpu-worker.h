#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include <limits.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

int gpu_prepare(void);
void gpu_shutdown(void);
int gpu_blur(float *, int, int, const double *, int);
int gpu_mask(uint64_t *, const uint64_t *, const uint64_t *, int, int, int, int, int);
int gpu_apply(int, uint64_t *, int, const uint64_t *, int, const double *, int);
static int cpu_blur(float *, int, int, const double *, int, int);

// Workers execute one request at a time. Initialization is lazy, so a graph
// with only sources, I/O or WASM does not create a device. Remember a missing
// device between slider edits. A real dispatch failure invalidates this job's
// GPU cache identity, including any successful earlier channels.
enum { GPU_RECIPE = 3, NO_DEVICE = -2, DEVICE_FAILED = -1 };
static _Atomic int compute_mode, thread_limit, unavailable;

API int ap_configure(int backend, int threads) {
    thread_limit = threads > 0 ? threads : 0;
    int recipe = backend == 0 || backend == 2 ? GPU_RECIPE : 0;
    compute_mode = recipe && unavailable ? NO_DEVICE : recipe;
    return recipe;
}

static int resolve_mode(void) {
    int requested = compute_mode;
    if (requested == GPU_RECIPE && !gpu_prepare()) {
        unavailable = 1;
        compute_mode = NO_DEVICE;
        return NO_DEVICE;
    }
    return requested;
}
API int ap_compute_mode(void) {
    int active = resolve_mode();
    return active == NO_DEVICE ? 0 : active;
}
API int ap_point_mode(void) {
    int mode = resolve_mode();
    return mode == DEVICE_FAILED ? 5 : mode == GPU_RECIPE ? 4 : 0;
}

API int ap_blur(float *, int, int, const double *, int);

// Convert compact Float32 planes in native code instead of crossing FFI for
// every sample. A failed plane leaves the Teyra array completely untouched.
static int cell_blur(uint64_t *cells, int count, const double *p, int length) {
    if (length < 3 || length > 75 || !(length & 1) ||
        !(p[0] >= 1 && p[0] <= count && p[1] >= 1 && p[1] <= count)) return 0;
    int w = (int)p[0], h = (int)p[1];
    if ((int64_t)w*h > count || count % (w*h)) return 0;
    float *packed = malloc((size_t)count*sizeof(float));
    if (!packed) return 0;
    for (int i = 0; i < count; ++i) {
        uint32_t bits = (uint32_t)cells[i];
        memcpy(packed+i, &bits, sizeof bits);
    }
    int mode = 0;
    for (int offset = 0; offset < count; offset += w*h) {
        mode = ap_blur(packed+offset, w, h, p+2, length-2);
        if (!mode) break;
    }
    if (mode) for (int i = 0; i < count; ++i) {
        uint32_t bits;
        memcpy(&bits, packed+i, sizeof bits);
        cells[i] = bits;
    }
    free(packed);
    return mode;
}

// Original and mask are borrowed only for this call. The destination is
// committed after the last tile, so a failed dispatch can use the CPU path.
API int ap_mask(uint64_t *dest, int count, const uint64_t *original, int length,
                const uint64_t *weights, int size, int width, int height, int flags) {
    // Bit 2 requests a black baseline (Apply Mask). Old callers still
    // have to supply a matching, non-null original for protected edits.
    if (!dest || !weights || count < 1 || count > 100000000 ||
        width < 1 || height < 1 || flags < 0 || flags > 5) return 0;
    if ((flags & 4) ? (original || length != 0) : (!original || count != length)) return 0;
    int64_t area = (int64_t)width * height;
    if (area > count || (count != area && count != 3*area) || (size != area && size != count)) return 0;
    if (ap_point_mode() != 4) return 0;
    if (gpu_mask(dest, original, weights, count, size, width, height, flags)) return 2;
    compute_mode = DEVICE_FAILED;
    return 0;
}

API int ap_apply(int op, uint64_t *cells, int capacity, const uint64_t *source, int count,
                 const double *params, int length) {
    if (!cells || !params || capacity <= 0 || count <= 0 || count > 100000000) return 0;
    if (op == 23) return source || capacity < count ? 0 : cell_blur(cells, count, params, length);
    if (ap_point_mode() == 4) {
        if (gpu_apply(op, cells, capacity, source, count, params, length)) return 2;
        compute_mode = DEVICE_FAILED;
    }
    if (source || count > capacity) return 0;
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

API int ap_points(int op, uint64_t *cells, int count, const double *params, int length) {
    return ap_apply(op, cells, count, NULL, count, params, length);
}

API void ap_finish(void) {
    compute_mode = unavailable = 0;
    gpu_shutdown();
}

API int ap_blur(float *data, int w, int h, const double *kernel, int length) {
    if (!data || !kernel || w < 1 || h < 1 || w > INT_MAX - 256 || h > INT_MAX - 256 ||
        (int64_t)w*h > INT_MAX || length < 1 || length > 73 || !(length & 1)) return 0;
    int requested = resolve_mode();
    if (requested == GPU_RECIPE) {
        if (gpu_blur(data, w, h, kernel, length)) return 2;
        compute_mode = DEVICE_FAILED;
    }
    if (!cpu_blur(data, w, h, kernel, length, thread_limit)) return 0;
    return requested == 0 ? 1 : 3;
}
