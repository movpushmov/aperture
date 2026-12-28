// Bounded cache I/O for the macOS and Linux desktop workers. The Teyra
// reader still selects and validates HDUs and interprets FITS headers.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#else
// The Linux release bundles the same pinned mbed TLS runtime as libgit2.
#include <mbedtls/sha256.h>
#endif

#define API __attribute__((visibility("default")))

static int digest(const unsigned char *src, int length, unsigned char *out) {
#ifdef __APPLE__
    return CC_SHA256(src, (CC_LONG)length, out) != NULL;
#else
    return mbedtls_sha256(src, (size_t)length, out, 0) == 0;
#endif
}

#include "packed-fits.h"
#include "packed-rgba.h"

static int regular_size(int fd, int expected) {
    struct stat st;
    return fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == expected;
}

static int open_expected(const char *path, int expected) {
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd >= 0 && !regular_size(fd, expected)) {
        close(fd);
        return -1;
    }
    return fd;
}

static int read_all(int fd, unsigned char *data, int length, int offset) {
    for (int at = 0; at < length;) {
        int n = length - at;
        if (n > 4194304) n = 4194304;
        ssize_t got = pread(fd, data + at, (size_t)n, (off_t)offset + at);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return 0;
        at += (int)got;
    }
    return 1;
}

#include "frame-watch.h"

// Keep the scratch buffer bounded even when a FITS image is multiple GiB.
static int digest_descriptor(int fd, int expected, unsigned char *out) {
    struct stat before, after;
    if (fstat(fd, &before) || !S_ISREG(before.st_mode) || before.st_size != expected) {
        close(fd); return 0;
    }
    int hit = 0, ok = 1;
    FrameWatch *entry = watch_file(fd, &before, &hit);
    if (hit) {
        memcpy(out, entry->hash, 32);
    } else {
        int n = expected < 262144 ? expected : 262144;
        unsigned char *buf = malloc((size_t)n);
#ifdef __APPLE__
        CC_SHA256_CTX ctx;
        ok = buf && CC_SHA256_Init(&ctx);
#else
        mbedtls_sha256_context ctx;
        mbedtls_sha256_init(&ctx);
        ok = buf && !mbedtls_sha256_starts(&ctx, 0);
#endif
        for (int at = 0; ok && at < expected;) {
            if (n > expected - at) n = expected - at;
            ok = read_all(fd, buf, n, at);
#ifdef __APPLE__
            ok = ok && CC_SHA256_Update(&ctx, buf, (CC_LONG)n);
#else
            ok = ok && !mbedtls_sha256_update(&ctx, buf, (size_t)n);
#endif
            at += n;
        }
#ifdef __APPLE__
        ok = ok && CC_SHA256_Final(out, &ctx);
#else
        ok = ok && !mbedtls_sha256_finish(&ctx, out);
        mbedtls_sha256_free(&ctx);
#endif
        free(buf);
    }
    if (entry) drain_changes();
    ok = ok && (!entry || entry->age) && !fstat(fd, &after) && same_stamp(&before, &after);
    if (entry && ok && !hit) memcpy(entry->hash, out, 32);
    if (entry && !ok) retire_watch(entry);
    close(fd);
    return ok;
}

API int ap_sha256_file(const char *path, int expected, unsigned char *out) {
    if (!path || !out || expected <= 0) return 0;
    int fd = open_expected(path, expected);
    return fd < 0 ? 0 : digest_descriptor(fd, expected, out);
}

#include "cache-scan.h"

// Verify the entire cache object, padding included, before decoding any
// of its samples. A plain, user-selected HDU can be read as a range.
API int ap_fits_read(const char *path, unsigned char *data, int length,
                     int expected, int offset, const unsigned char *hash) {
    if (!path || !data || length < 1 || offset < 0 || expected < length ||
        offset > expected - length || (hash && (offset || expected != length))) return 0;
    int fd = open_expected(path, expected);
    if (fd < 0) return 0;
    if (!hash) {
        int ok = read_all(fd, data, length, offset) && regular_size(fd, expected);
        close(fd);
        return ok;
    }
    // Install the watch before reading. Never serve a saved digest for
    // data being decoded, but retain the one we just verified for the next
    // draft if no change raced the read.
    struct stat before, after;
    int hit = 0;
    if (fstat(fd, &before) || !S_ISREG(before.st_mode) || before.st_size != expected) {
        close(fd); return 0;
    }
    FrameWatch *entry = watch_file(fd, &before, &hit);
    unsigned char actual[32];
    int ok = read_all(fd, data, length, offset) && digest(data, length, actual) &&
             !memcmp(actual, hash, sizeof(actual));
    if (entry) drain_changes();
    ok = ok && (!entry || entry->age) && !fstat(fd, &after) && same_stamp(&before, &after);
    if (entry && ok) memcpy(entry->hash, actual, 32);
    if (entry && !ok) retire_watch(entry);
    close(fd);
    if (!ok) return 0;
    for (int at = 0; at < length && at < MAX_HEADER; at += 80) {
        if (length - at >= 80 && !memcmp(data + at, "END     ", 8)) return (at / BLOCK + 1) * BLOCK;
    }
    return 0;
}

static int publish_pixels(const char *path, const unsigned char *data, int length, int create_new) {
    if (!path || !*path || !data || length < 1) return 0;
    struct stat st;
    if (lstat(path, &st) == 0 ? !S_ISREG(st.st_mode) : errno != ENOENT) return 0;
    size_t n = strlen(path);
    if (n > 32700) return 0;
    char *stage = malloc(n + sizeof(".XXXXXX"));
    if (!stage) return 0;
    memcpy(stage, path, n);
    memcpy(stage + n, ".XXXXXX", sizeof(".XXXXXX"));
    int fd = mkstemp(stage);
    if (fd < 0) { free(stage); return 0; }
    int ok = fcntl(fd, F_SETFD, FD_CLOEXEC) >= 0;
    for (int at = 0; ok && at < length;) {
        int nbytes = length - at;
        if (nbytes > 4194304) nbytes = 4194304;
        ssize_t wrote = write(fd, data + at, (size_t)nbytes);
        if (wrote < 0 && errno == EINTR) continue;
        if (wrote <= 0) { ok = 0; break; }
        at += (int)wrote;
    }
    if (close(fd) != 0) ok = 0;
    // Preview paths are single-use. An existing destination must win even
    // if it appeared while the staging file was being filled.
    if (ok) ok = (create_new ? link(stage, path) : rename(stage, path)) == 0;
    if (create_new || !ok) unlink(stage);
    free(stage);
    return ok;
}

API int ap_fits_publish(const char *path, const unsigned char *data, int length) {
    if (length < BLOCK || length % BLOCK) return 0;
    return publish_pixels(path, data, length, 0);
}

// For the producer only, the digest and bytes are the two immutable outputs
// of a single ap_fits_pack call. The first lookup must still be able to find
// a replacement or a concurrent edit. Compare every byte under a fresh watch
// while those bytes are resident, avoiding another SHA pass on the next job.
// Return 1 for ordinary publication, 2 for publication with a validated watch.
API int ap_fits_publish_watched(const char *path, const unsigned char *data, int length, const unsigned char *hash) {
    if (!ap_fits_publish(path, data, length)) return 0;
    if (events < 0 || local_objects < 0 || !hash) return 1;
    const char *name = strrchr(path, '/');
    if (!name || strlen(++name) != 69 || strcmp(name+64, ".fits") || !matches_key(name, hash)) return 1;
    struct stat st, actual;
    // A shared mirror must not displace the local object's watch.
    if (fstatat(local_objects, name, &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode) ||
        st.st_size != length || !AP_CHANGED(st).tv_nsec || lstat(path, &actual) || !same_stamp(&st, &actual)) return 1;
    int fd = openat(local_objects, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 1;
    int hit = 0, admitted = 0;
    FrameWatch *entry = NULL;
    if (!fstat(fd, &actual) && same_stamp(&st, &actual)) entry = watch_file(fd, &actual, &hit);
    if (entry && !hit) {
        const int cap = length < 262144 ? length : 262144;
        unsigned char *part = malloc((size_t)cap);
        int ok = part != NULL;
        for (int at = 0; ok && at < length;) {
            int n = length - at < cap ? length - at : cap;
            ok = read_all(fd, part, n, at) && !memcmp(data+at, part, (size_t)n);
            at += n;
        }
        free(part);
        drain_changes();
        if (ok && entry->age && !fstat(fd, &actual) && same_stamp(&st, &actual)) {
            memcpy(entry->hash, hash, 32);
            admitted = 1;
        } else retire_watch(entry);
    }
    close(fd);
    return 1 + admitted;
}

API int ap_preview_publish(const char *path, const unsigned char *data, int length) {
    if (length <= 0 || length > 4096 * 4096 * 4 || length % 4) return 0;
    return publish_pixels(path, data, length, 1);
}
