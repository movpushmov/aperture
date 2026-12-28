// Single-threaded request loop. The native filter threads never call this code.
// Reuse a hash only while a retained read handle excludes writers. Reopen by
// path on every lookup and compare file identity: atomic replacement is legal.
// Source leases end before the reply. Only immutable Aperture objects survive.
#define WIN32_LEAN_AND_MEAN
#include "frame-cache.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

// One read lease per graph node prevents a long chain from evicting the
// start of the next pass. The pixel budget below is independent of this cap.
#define LIMIT 512
#define MIB (1024u * 1024u)
typedef struct {
    HANDLE file;
    DWORD volume, high, low;
    int size, object;
    unsigned char hash[32], *bytes;
    uint64_t touched;
} Frame;
static Frame frames[LIMIT];
static uint64_t clock_tick;
static size_t used, budget = 64 * MIB;

static void drop(Frame *f) {
    if (f->file) CloseHandle(f->file);
    if (f->bytes) { used -= f->size; free(f->bytes); }
    *f = (Frame){0};
}

static Frame *find(HANDLE current, int size, BY_HANDLE_FILE_INFORMATION *id) {
    if (!ap_live || !GetFileInformationByHandle(current, id) || !id->dwVolumeSerialNumber ||
        (!id->nFileIndexHigh && !id->nFileIndexLow) || id->nFileSizeHigh || id->nFileSizeLow != (DWORD)size ||
        id->dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) return NULL;
    for (int i = 0; i < LIMIT; ++i) {
        Frame *f = frames + i;
        if (f->file && f->size == size && f->volume == id->dwVolumeSerialNumber &&
            f->high == id->nFileIndexHigh && f->low == id->nFileIndexLow) return f;
    }
    return NULL;
}

int ap_cached(HANDLE current, int size, unsigned char *hash, unsigned char *bytes) {
    BY_HANDLE_FILE_INFORMATION id;
    Frame *f = find(current, size, &id);
    if (!f || (bytes && !f->bytes)) return 0;
    f->touched = ++clock_tick;
    memcpy(hash, f->hash, 32);
    if (bytes) memcpy(bytes, f->bytes, size);
    return 1;
}

static int object_path(const wchar_t *path) {
    const wchar_t *name = wcsrchr(path, L'\\');
    if (!name) name = wcsrchr(path, L'/');
    if (!name || wcslen(name + 1) != 69 || wcscmp(name + 65, L".fits") ||
        wcsspn(name + 1, L"0123456789abcdef") != 64) return 0;
    return wcsstr(path, L"\\.yasip-batch-cache\\objects\\") != NULL ||
           wcsstr(path, L"/.yasip-batch-cache/objects/") != NULL;
}

static int matches_digest(const wchar_t *key, const unsigned char hash[32]) {
    const wchar_t *hex = L"0123456789abcdef";
    for (int i = 0; i < 32; ++i)
        if (key[2*i] != hex[hash[i] >> 4] || key[2*i+1] != hex[hash[i] & 15]) return 0;
    return 1;
}

static Frame *oldest(int with_bytes) {
    Frame *best = NULL;
    for (int i = 0; i < LIMIT; ++i) {
        Frame *f = frames + i;
        if (with_bytes && !f->bytes) continue;
        if (!best || f->touched < best->touched) best = f;
    }
    return best;
}

__declspec(dllexport) void ap_limit_frames(int gb) {
    budget = (gb < 2 ? 32 : gb < 4 ? 64 : 128) * MIB;
    while (used > budget) drop(oldest(1));
}

void ap_keep(HANDLE file, const wchar_t *name, int size, const unsigned char *hash, const unsigned char *bytes) {
    // Do not hold a read lease on a damaged cache object. Some Windows
    // filesystems will not replace an open destination despite SHARE_DELETE.
    int object = object_path(name);
    if (object && !matches_digest(name + wcslen(name) - 69, hash)) return;
    BY_HANDLE_FILE_INFORMATION id = {0};
    Frame *f = find(file, size, &id);
    if (!ap_live || !id.dwVolumeSerialNumber || (!id.nFileIndexHigh && !id.nFileIndexLow) ||
        id.nFileSizeHigh || id.nFileSizeLow != (DWORD)size ||
        id.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) return;
    if (!f) {
        HANDLE pin;
        HANDLE process = GetCurrentProcess();
        if (!DuplicateHandle(process, file, process, &pin, 0, FALSE, DUPLICATE_SAME_ACCESS)) return;
        f = oldest(0);
        drop(f);
        *f = (Frame){.file=pin, .size=size, .volume=id.dwVolumeSerialNumber,
            .high=id.nFileIndexHigh, .low=id.nFileIndexLow, .object=object};
        memcpy(f->hash, hash, 32);
    }
    f->touched = ++clock_tick;
    if (!bytes || f->bytes || !f->object || (size_t)size > budget) return;
    while (used + size > budget) drop(oldest(1));
    if ((f->bytes = malloc(size))) { memcpy(f->bytes, bytes, size); used += size; }
}

// One hot reduced plane set per process. The key identifies both the
// validated bytes and the exact reduction layout, including partial bins.
static const unsigned char *source;
static unsigned char source_hash[32], saved_hash[32];
static uint64_t *reduced;
static int saved_count, saved_cols, saved_rows, saved_step;
void ap_preview_source(const unsigned char *buffer, const unsigned char *hash) {
    source = hash && ap_live ? buffer : NULL;
    if (source) memcpy(source_hash, hash, 32);
}
int ap_reduced(const unsigned char *buffer, uint64_t *values, int count, int cols, int rows, int step, int store) {
    if (buffer != source || count < 1 || count > 720 * 720 * 3) return 0;
    size_t length = (size_t)count * sizeof(*values);
    if (!store) {
        if (!reduced || saved_count != count || cols != saved_cols || rows != saved_rows ||
            step != saved_step || memcmp(source_hash, saved_hash, 32)) return 0;
        memcpy(values, reduced, length);
    } else {
        uint64_t *next = realloc(reduced, length);
        if (!next) return 0;
        reduced = next;
        saved_count = count; saved_cols = cols; saved_rows = rows; saved_step = step;
        memcpy(saved_hash, source_hash, 32);
        memcpy(reduced, values, length);
    }
    source = NULL;
    return 1;
}

// One pair of canonical, local cache directories per synchronous graph scan.
// Only validated SHA-256 basenames are appended. File IDs are still checked
// on every lookup, even when the lease for a previous file remains open.
typedef struct {
    HANDLE file;
    wchar_t *name;
    size_t length;
} CacheDirectory;
static CacheDirectory recipes, objects;

static void close_directory(CacheDirectory *dir) {
    if (dir->file && dir->file != INVALID_HANDLE_VALUE) CloseHandle(dir->file);
    free(dir->name);
    *dir = (CacheDirectory){0};
}

__declspec(dllexport) void ap_cache_end(void) {
    close_directory(&recipes);
    close_directory(&objects);
}

static int open_directory(CacheDirectory *dir, const wchar_t *path) {
    if (!path || wcslen(path) < 4 || path[1] != L':' || path[2] != L'\\') return 0;
    const size_t length = wcslen(path);
    if (length > 32690) return 0;
    // The existing session validates the parent. Deny rename of the
    // directory while the file records are being scanned.
    HANDLE f = CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    dir->file = f;
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(f, &info) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    dir->name = malloc((length + 71) * sizeof(wchar_t));
    if (!dir->name || GetFinalPathNameByHandleW(f, dir->name, (DWORD)length+5, FILE_NAME_NORMALIZED) != length+4 ||
        wcsncmp(dir->name, L"\\\\?\\", 4) || wcscmp(dir->name+4, path)) return 0;
    memcpy(dir->name, path, length*sizeof(wchar_t));
    dir->name[length] = L'\\';
    dir->length = length+1;
    return 1;
}

__declspec(dllexport) int ap_cache_begin(const wchar_t *a, const wchar_t *b) {
    ap_cache_end();
    if (!ap_live || !open_directory(&recipes, a) || !open_directory(&objects, b)) {
        ap_cache_end();
        return 0;
    }
    return 1;
}

static HANDLE open_entry(CacheDirectory *dir, const wchar_t *key, const wchar_t *suffix, DWORD access) {
    if (!dir->file || !key || wcslen(key) != 64 || wcsspn(key, L"0123456789abcdef") != 64)
        return INVALID_HANDLE_VALUE;
    wchar_t *leaf = dir->name + dir->length;
    memcpy(leaf, key, 64*sizeof(wchar_t));
    memcpy(leaf+64, suffix, 6*sizeof(wchar_t));
    return CreateFileW(dir->name, access, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT, NULL);
}

__declspec(dllexport) int ap_cache_record(const wchar_t *key, unsigned char *out, int bound) {
    if (!out || bound < 1 || bound > 4096) return 0;
    HANDLE f = open_entry(&recipes, key, L".json", GENERIC_READ);
    if (f == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION info;
    DWORD got = 0;
    int ok = GetFileInformationByHandle(f, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
        !info.nFileSizeHigh && info.nFileSizeLow > 0 && info.nFileSizeLow <= (DWORD)bound &&
        ReadFile(f, out, info.nFileSizeLow, &got, NULL) && got == info.nFileSizeLow;
    CloseHandle(f);
    return ok ? (int)got : 0;
}

__declspec(dllexport) int ap_cache_known(const wchar_t *key, int size) {
    if (size <= 0) return 0;
    HANDLE f = open_entry(&objects, key, L".fits", FILE_READ_ATTRIBUTES);
    if (f == INVALID_HANDLE_VALUE) return 0;
    unsigned char hash[32];
    int ok = ap_cached(f, size, hash, NULL) && matches_digest(key, hash);
    CloseHandle(f);
    return ok;
}

void ap_end_request(void) {
    ap_cache_end();
    source = NULL;
    for (int i = 0; i < LIMIT; ++i) {
        if (!frames[i].object) drop(frames + i);
    }
}
