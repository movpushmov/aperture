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
            .high=id.nFileIndexHigh, .low=id.nFileIndexLow, .object=object_path(name)};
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

void ap_end_request(void) {
    source = NULL;
    for (int i = 0; i < LIMIT; ++i) {
        if (!frames[i].object) drop(frames + i);
    }
}
