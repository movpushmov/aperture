// Local graph cache only. The worker opens fresh, canonical cache roots
// for every request. No path from the JSON payload is used as a basename.
// Source frames, shared caches and reads of actual pixels follow the normal
// verification path.
static int local_recipes = -1, local_objects = -1;

API void ap_cache_end(void) {
    if (local_recipes >= 0) close(local_recipes);
    if (local_objects >= 0) close(local_objects);
    local_recipes = local_objects = -1;
}

API int ap_cache_begin(const char *recipes, const char *objects) {
    ap_cache_end();
    if (events < 0 || !recipes || !objects) return 0;
    const int mode = O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW | O_NONBLOCK;
    local_recipes = open(recipes, mode);
    local_objects = open(objects, mode);
    if (local_recipes < 0 || local_objects < 0) { ap_cache_end(); return 0; }
    // A single worker runs one request at a time. Drain kernel notifications
    // once at its boundary. Each hit still checks the current file identity
    // and nanosecond change time. Misses install and drain their own watches.
    drain_changes();
    return 1;
}

static int cache_name(char name[70], const char *key, const char *suffix) {
    if (!key || strlen(key) != 64 || strspn(key, "0123456789abcdef") != 64) return 0;
    memcpy(name, key, 64);
    memcpy(name+64, suffix, 6);
    return 1;
}

// Return the exact record for the Teyra JSON validator. Always inspect the
// current path, even if the same recipe was parsed on a previous request.
API int ap_cache_record(const char *key, unsigned char *out, int limit) {
    char name[70];
    struct stat st, after;
    if (local_recipes < 0 || !out || limit < 1 || limit > 4096 || !cache_name(name, key, ".json") ||
        fstatat(local_recipes, name, &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode) ||
        st.st_size <= 0 || st.st_size > limit) return 0;
    int n = (int)st.st_size;
    int watchable = events >= 0 && (size_t)n <= sizeof(watches[0].record) && AP_CHANGED(st).tv_nsec;
    int records = 0;
    if (watchable) {
        for (int i = 0; i < capacity; ++i) {
            FrameWatch *entry = watches+i;
            if (!entry->record_size) continue;
            ++records;
            if (entry->record_size == n && same_stamp(&entry->stamp, &st)) {
                entry->age = ++sequence;
                memcpy(out, entry->record, n);
                return n;
            }
        }
    }
    int fd = openat(local_recipes, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    int hit = 0;
    FrameWatch *entry = NULL;
    if (!fstat(fd, &after) && same_stamp(&st, &after)) {
        // Reserve the larger half for image data. Small fd limits and full
        // queues simply revert to reading the record again.
        if (watchable && records < capacity/2-8) entry = watch_file(fd, &st, &hit);
        if (!read_all(fd, out, n, 0) || fstat(fd, &after) || !same_stamp(&st, &after)) n = 0;
    } else n = 0;
    if (entry) {
        if (n > 0 && digest(out, n, entry->hash)) {
            entry->record_size = n;
            memcpy(entry->record, out, n);
        } else retire_watch(entry);
    }
    close(fd);
    return n;
}

static int matches_key(const char *key, const unsigned char *hash) {
    const char hex[] = "0123456789abcdef";
    for (int j = 0; j < 32; ++j) {
        unsigned x = hash[j];
        if (hex[x >> 4] != key[2*j] || hex[x & 15] != key[2*j+1]) return 0;
    }
    return 1;
}

// A filename is never evidence of a match. Reuse only a previously
// computed digest of the same watched file. Verify new candidates through
// the open directory instead of probing their format and resolving all
// parents repeatedly. FITS decoding still verifies the bytes it consumes.
API int ap_cache_known(const char *key, int length) {
    char name[70];
    struct stat st;
    if (local_objects < 0 || length <= 0 || !cache_name(name, key, ".fits") ||
        fstatat(local_objects, name, &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode) ||
        st.st_size != length) return 0;
    if (events >= 0 && AP_CHANGED(st).tv_nsec) {
        for (int i = 0; i < capacity; ++i) {
            FrameWatch *entry = watches+i;
            if (!entry->age || !same_stamp(&entry->stamp, &st)) continue;
            entry->age = ++sequence;
            return matches_key(key, entry->hash);
        }
    }
    unsigned char hash[32];
    int fd = openat(local_objects, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    return fd >= 0 && digest_descriptor(fd, length, hash) && matches_key(key, hash);
}
