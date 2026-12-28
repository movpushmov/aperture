// Process-local watches for immutable results and selected input frames.
// Only the single-threaded live worker owns this table. No paths, descriptors
// or digests cross the process boundary. A miss always reads and hashes the
// file. Content reads still check the bytes they actually decode.
#ifndef APERTURE_FRAME_WATCH_H
#define APERTURE_FRAME_WATCH_H

#include <time.h>
#ifdef __APPLE__
#include <sys/event.h>
#include <sys/resource.h>
#define AP_MODIFIED(s) ((s).st_mtimespec)
#define AP_CHANGED(s) ((s).st_ctimespec)
#else
#include <sys/inotify.h>
#define AP_MODIFIED(s) ((s).st_mtim)
#define AP_CHANGED(s) ((s).st_ctim)
#endif

#define AP_WATCH_LIMIT 512

typedef struct {
    int token;
    uint64_t age;
    struct stat stamp;
    unsigned char hash[32];
    // Short recipe records share the descriptor budget with full frames.
    // A new token must never inherit the previous file's bytes.
    int record_size;
    unsigned char record[320];
} FrameWatch;

static FrameWatch watches[AP_WATCH_LIMIT];
static int events = -1, capacity;
static uint64_t sequence;

static int same_time(struct timespec a, struct timespec b) {
    return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec;
}

static int same_stamp(const struct stat *a, const struct stat *b) {
    return a->st_ino == b->st_ino && a->st_dev == b->st_dev &&
        a->st_size == b->st_size && a->st_mode == b->st_mode &&
        same_time(AP_MODIFIED(*a), AP_MODIFIED(*b)) && same_time(AP_CHANGED(*a), AP_CHANGED(*b));
}

static void retire_watch(FrameWatch *entry) {
    if (!entry->age) return;
#ifdef __APPLE__
    close(entry->token);
#else
    inotify_rm_watch(events, entry->token);
#endif
    entry->age = 0;
    entry->record_size = 0;
}

API void ap_watch_files(int enable) {
    for (int i = 0; i < capacity; ++i) retire_watch(watches + i);
    if (events >= 0) close(events);
    events = -1;
    capacity = 0;
    if (!enable) return;
#ifdef __APPLE__
    struct rlimit limit;
    if (getrlimit(RLIMIT_NOFILE, &limit) || limit.rlim_cur < 128) return;
    events = kqueue();
    if (events < 0) return;
    if (fcntl(events, F_SETFD, FD_CLOEXEC) < 0) { close(events); events = -1; return; }
    // Keep at least half the descriptor budget available for processing.
    capacity = limit.rlim_cur / 2 < AP_WATCH_LIMIT ? (int)(limit.rlim_cur / 2) : AP_WATCH_LIMIT;
#else
    events = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (events >= 0) capacity = AP_WATCH_LIMIT;
#endif
}

static void changed_file(int token) {
    for (int i = 0; i < capacity; ++i) {
        if (watches[i].age && watches[i].token == token) retire_watch(watches + i);
    }
}

// On overflow, invalid watches or event I/O failure, discard all evidence.
// Descriptor identity and nanosecond change times are also checked on every hit.
static void drain_changes(void) {
    while (events >= 0) {
#ifdef __APPLE__
        struct kevent batch[32];
        const struct timespec zero = {0};
        int count = kevent(events, NULL, 0, batch, 32, &zero);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) { ap_watch_files(0); return; }
        if (!count) return;
        for (int i = 0; i < count; ++i) changed_file((int)batch[i].ident);
#else
        _Alignas(struct inotify_event) unsigned char batch[4096];
        ssize_t count = read(events, batch, sizeof(batch));
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && errno == EAGAIN) return;
        if (count <= 0) { ap_watch_files(0); return; }
        for (size_t i = 0; i < (size_t)count;) {
            const struct inotify_event *ev = (const struct inotify_event *)(batch + i);
            if (ev->mask & IN_Q_OVERFLOW) { ap_watch_files(0); return; }
            changed_file(ev->wd);
            i += sizeof(*ev) + ev->len;
        }
#endif
    }
}

static FrameWatch *watch_file(int fd, const struct stat *stamp, int *hit) {
    if (events < 0 || !stamp->st_ino) return NULL;
    drain_changes();
    if (events < 0) return NULL;
    FrameWatch *victim = watches;
    for (int i = 0; i < capacity; ++i) {
        FrameWatch *entry = watches + i;
        if (entry->age && entry->stamp.st_dev == stamp->st_dev && entry->stamp.st_ino == stamp->st_ino) {
            if (same_stamp(stamp, &entry->stamp)) {
                entry->age = ++sequence;
                *hit = 1;
                return entry;
            }
            retire_watch(entry);
        }
        if (entry->age < victim->age) victim = entry;
    }
    retire_watch(victim);
#ifdef __APPLE__
    int token = fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (token < 0) return NULL;
    struct kevent change;
    EV_SET(&change, token, EVFILT_VNODE, EV_ADD | EV_CLEAR,
           NOTE_DELETE | NOTE_WRITE | NOTE_EXTEND | NOTE_ATTRIB | NOTE_LINK | NOTE_RENAME | NOTE_REVOKE, 0, NULL);
    if (kevent(events, &change, 1, NULL, 0, NULL) < 0) { close(token); return NULL; }
#else
    // Follow the fd, never the original path, while installing the watch.
    char path[48];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
    int token = inotify_add_watch(events, path, IN_MODIFY | IN_ATTRIB | IN_MOVE_SELF |
                                 IN_DELETE_SELF | IN_CLOSE_WRITE | IN_UNMOUNT);
    if (token < 0) return NULL;
#endif
    victim->token = token;
    victim->age = ++sequence;
    victim->stamp = *stamp;
    return victim;
}
#endif
