// Packed buffers belong to the caller. The typed FITS reader in Teyra still
// owns all header, axis, checksum and sample-count policy.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "frame-cache.h"
#include <bcrypt.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define API __declspec(dllexport)
#define BLOCK 2880
#define MAX_HEADER (1024 * BLOCK)
#define MAX_SAMPLES 100000000

static int digest(const unsigned char *src, int length, unsigned char *out) {
    BCRYPT_ALG_HANDLE provider = NULL;
    if (BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) return 0;
    int ok = BCryptHash(provider, NULL, 0, (PUCHAR)src, (ULONG)length, out, 32) >= 0;
    BCryptCloseAlgorithmProvider(provider, 0);
    return ok;
}

// The host passes the address of the first live scalar, never an array
// descriptor. Only eight-byte Teyra cells with Float32 in their low half are
// accepted by the caller. Map infinities to the same missing value as fits.te.
static inline uint32_t sample(uint32_t bits) {
    return (bits & 0x7fffffffU) == 0x7f800000U ? 0x7fc00000U : bits;
}

API int ap_fits_pack(unsigned char *out, int capacity, const uint64_t *pixels,
                     int count, int offset, unsigned char *hash) {
    if (!out || !hash || !pixels || count <= 0 || count > MAX_SAMPLES ||
        offset < BLOCK || offset > MAX_HEADER || offset % BLOCK ||
        capacity != offset + (count * 4 + BLOCK - 1) / BLOCK * BLOCK) return 0;
    uint32_t *dst = (uint32_t *)(out + offset);
    for (int i = 0; i < count; ++i) dst[i] = __builtin_bswap32(sample((uint32_t)pixels[i]));
    memset(out + offset + count * 4, 0, capacity - offset - count * 4);
    return digest(out, capacity, hash);
}

// Use the same row-major bins and double accumulator as reducePreview().
// Never allocate the full expanded raster when the consumer only needs a preview.
static int boundary(int i, int source, int bins, int step) {
    int64_t x = step ? (int64_t)i * step : (int64_t)i * source / bins;
    return x < source ? (int)x : source;
}

API int ap_fits_unpack(uint64_t *pixels, int count, const unsigned char *in, int length, int offset,
                       int width, int height, int channels, int cols, int rows, int step) {
    if (!pixels || !in || offset < 0 || offset % 4 || offset > length ||
        width < 1 || width > MAX_SAMPLES || height < 1 || height > MAX_SAMPLES ||
        (channels != 1 && channels != 3) || cols < 1 || cols > width || rows < 1 || rows > height ||
        step < 0 || step > MAX_SAMPLES || (step && (cols != (width + step - 1) / step ||
                                                   rows != (height + step - 1) / step))) return 0;
    int64_t samples = (int64_t)width * height * channels;
    if (samples > MAX_SAMPLES || samples > (length - offset) / 4 || count != cols * rows * channels) return 0;
    const uint32_t *src = (const uint32_t *)(in + offset);
    if (cols == width && rows == height) {
        for (int i = 0; i < count; ++i) pixels[i] = sample(__builtin_bswap32(src[i]));
        return 1;
    }
    if (ap_reduced(in, pixels, count, cols, rows, step, 0)) return 1;
    int out = 0;
    for (int c = 0; c < channels; ++c) {
        for (int r = 0; r < rows; ++r) {
            int top = boundary(r, height, rows, step), bottom = boundary(r + 1, height, rows, step);
            int left = 0;
            for (int col = 0; col < cols; ++col) {
                int right = boundary(col + 1, width, cols, step);
                double sum = 0;
                int n = 0;
                for (int y = top; y < bottom; ++y) {
                    const uint32_t *row = src + (c * height + y) * width;
                    for (int x = left; x < right; ++x) {
                        uint32_t bits = __builtin_bswap32(row[x]);
                        if ((bits & 0x7f800000U) == 0x7f800000U) continue;
                        float value;
                        memcpy(&value, &bits, sizeof(value));
                        sum += value;
                        ++n;
                    }
                }
                uint32_t bits = 0x7fc00000U;
                if (n) {
                    float value = (float)(sum / n);
                    memcpy(&bits, &value, sizeof(bits));
                }
                pixels[out++] = bits;
                left = right;
            }
        }
    }
    if (out == count) ap_reduced(in, pixels, count, cols, rows, step, 1);
    return out == count;
}

// With a digest, read and verify the entire immutable cache object, including
// its padding. Without one, read a single checked HDU's unscaled Float32 plane.
API int ap_fits_read(const wchar_t *path, unsigned char *data, int length,
                     int expected, int offset, const unsigned char *hash) {
    if (!path || !data || length < 1 || offset < 0 || expected < length || offset > expected - length ||
        (hash && (offset || expected != length))) return 0;
    ap_preview_source(NULL, NULL);
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                            FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER size, pos = {.QuadPart = offset};
    BY_HANDLE_FILE_INFORMATION info;
    int ok = GetFileType(f) == FILE_TYPE_DISK && GetFileInformationByHandle(f, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
        GetFileSizeEx(f, &size) && size.QuadPart == expected &&
        (!offset || SetFilePointerEx(f, pos, NULL, FILE_BEGIN));
    unsigned char actual[32];
    int hit = ok && hash && ap_cached(f, length, actual, data);
    for (int at = 0; !hit && ok && at < length;) {
        DWORD block = (DWORD)(length - at), got;
        if (block > 4194304) block = 4194304;
        ok = ReadFile(f, data + at, block, &got, NULL) && got == block;
        at += (int)block;
    }
    if (ok && hash) {
        ok = (hit || digest(data, length, actual)) && !memcmp(actual, hash, sizeof(actual));
        if (ok && !hit) ap_keep(f, path, length, actual, data);
    }
    CloseHandle(f);
    if (!ok || !hash) return ok;
    ap_preview_source(data, hash);
    // Only copy the small header back through the byte-array FFI.
    for (int at = 0; at < length && at < MAX_HEADER; at += 80)
        if (length - at >= 80 && !memcmp(data + at, "END     ", 8)) return (at / BLOCK + 1) * BLOCK;
    return 0;
}

// Same staging protocol as std/fs/atomic on Windows. No write through a
// symlink and no partial data visible to a concurrent reader.
API int ap_fits_publish(const wchar_t *path, const unsigned char *data, int length) {
    if (!path || !data || length < BLOCK || length % BLOCK) return 0;
    size_t n = wcslen(path);
    if (!n || n > 32700) return 0;
    wchar_t *stage = malloc((n + 64) * sizeof(*stage));
    if (!stage) return 0;
    static LONG serial;
    HANDLE f = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 16; ++i) {
        swprintf(stage, n + 64, L"%ls.%lu.%lu.tmp", path, GetCurrentProcessId(), (DWORD)InterlockedIncrement(&serial));
        f = CreateFileW(stage, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS) break;
    }
    int ok = 0;
    if (f != INVALID_HANDLE_VALUE) {
        DWORD wrote;
        ok = WriteFile(f, data, (DWORD)length, &wrote, NULL) && wrote == (DWORD)length && FlushFileBuffers(f);
        if (!CloseHandle(f)) ok = 0;
        if (ok) ok = MoveFileExW(stage, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!ok) DeleteFileW(stage);
    }
    free(stage);
    return ok;
}
