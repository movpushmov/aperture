// Windows worker primitives. Keep the CPU recipe byte-compatible with the
// portable implementation, including Float32 rounding between the two passes.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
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

#include "../src/native/gpu-worker.h"

static int cpu_blur(float *data, int w, int h, const double *kernel, int length, int limit) {
    size_t pixels = (size_t)w * h;
    float *temp = malloc(pixels * sizeof(float));
    if (!temp) return 0;
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    int threads = (int)info.dwNumberOfProcessors;
    if (limit > 0 && threads > limit) threads = limit;
    if (threads > MAX_WORKERS) threads = MAX_WORKERS;
    if (threads > h) threads = h;
    // Avoid thread startup on small images and thumbnails.
    while (threads > 1 && pixels / threads < 65536) --threads;
    if (threads < 1) threads = 1;
    run_pass((Stripe){data, temp, kernel, w, h, length/2, 0, 0, 0}, threads);
    run_pass((Stripe){temp, data, kernel, w, h, length/2, 0, 0, 1}, threads);
    free(temp);
    return 1;
}
