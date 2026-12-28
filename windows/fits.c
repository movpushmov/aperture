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

static int digest(const unsigned char *src, int length, unsigned char *out) {
    BCRYPT_ALG_HANDLE provider = NULL;
    if (BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) return 0;
    int ok = BCryptHash(provider, NULL, 0, (PUCHAR)src, (ULONG)length, out, 32) >= 0;
    BCryptCloseAlgorithmProvider(provider, 0);
    return ok;
}

#include "../src/native/packed-fits.h"
#include "../src/native/packed-rgba.h"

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
static int publish_pixels(const wchar_t *path, const unsigned char *data, int length, int create_new) {
    if (!path || !data || length < 1) return 0;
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
        if (ok) ok = MoveFileExW(stage, path, MOVEFILE_WRITE_THROUGH | (create_new ? 0 : MOVEFILE_REPLACE_EXISTING));
        if (!ok) DeleteFileW(stage);
    }
    free(stage);
    return ok;
}

API int ap_fits_publish(const wchar_t *path, const unsigned char *data, int length) {
    if (length < BLOCK || length % BLOCK) return 0;
    return publish_pixels(path, data, length, 0);
}

// The native packer supplied both data and hash. Only retain a read
// lease after comparing all bytes, including FITS padding. Deletion and
// replacement remain possible, and a different file ID invalidates the hit.
API int ap_fits_publish_watched(const wchar_t *path, const unsigned char *data, int length,
                                const unsigned char *hash) {
    if (!ap_fits_publish(path, data, length)) return 0;
    if (!ap_live || !hash) return 1;
    const wchar_t *name = wcsrchr(path, L'\\');
    if (!name) name = wcsrchr(path, L'/');
    if (!name || wcslen(++name) != 69 || wcscmp(name+64, L".fits")) return 1;
    const wchar_t *hex = L"0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        if (name[2*i] != hex[hash[i] >> 4] || name[2*i+1] != hex[hash[i] & 15]) return 1;
    }
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) return 1;
    LARGE_INTEGER size;
    BY_HANDLE_FILE_INFORMATION info;
    int ok = GetFileType(f) == FILE_TYPE_DISK && GetFileInformationByHandle(f, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
        GetFileSizeEx(f, &size) && size.QuadPart == length;
    const int cap = length < 262144 ? length : 262144;
    unsigned char *part = malloc((size_t)cap);
    for (int at = 0; part && ok && at < length;) {
        DWORD got = 0, n = (DWORD)(length - at < cap ? length - at : cap);
        ok = ReadFile(f, part, n, &got, NULL) && got == n && !memcmp(data+at, part, n);
        at += (int)n;
    }
    if (ok && part) ap_keep(f, path, length, hash, NULL);
    free(part);
    CloseHandle(f);
    return 1;
}

API int ap_preview_publish(const wchar_t *path, const unsigned char *data, int length) {
    if (length <= 0 || length > 4096 * 4096 * 4 || length % 4) return 0;
    return publish_pixels(path, data, length, 1);
}
