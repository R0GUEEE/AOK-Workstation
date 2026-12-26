// hostfs: host directories and files the embedding app shows the guest, and the
// file change events it gets back. The interface (fs/fake.h) is ish-arm64's.
//
// ish-arm64 did this inside fakefs, with a table consulted by every operation
// and a metadata row per file. Here each one is a mount of its own over realfs,
// so nothing in fakefs knows about it and the host file is the only truth:
// its mode, its type, its symlinks.
//
// Two ways in. A bind (fakefs_bind_mount) is an ordinary entry in the mount
// table. A route is per process: the app's translate hook sends the same guest
// path to a different host directory depending on the thread group's
// fs_context, so those mounts are never listed, and find_mount_and_trim_path
// asks hostfs_route() first.

#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <Block.h>
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#endif

#include "kernel/calls.h"
#include "kernel/task.h"
#include "fs/fix_path.h"
#include "fs/fd.h"
#include "fs/inode.h"
#include "fs/path.h"
#include "fs/proc.h"
#include "fs/real.h"
#define ISH_INTERNAL
#include "fs/fake.h"
#include "fs/fake-path.h"
#include "fs/sqlutil.h"

typedef char host_path_t[MAX_PATH + 1];

struct hostfs {
    char *point;     // for events: struct mount's own can be moved
    char *leaf;      // a bound file: its name, and root_fd is its directory
    char *root;      // what root_fd was opened from
    pthread_mutex_t lock;
    dev_t dev;
    ino_t ino;
    // Beside the mount flag, which root in the guest can remount away. This is
    // the user's setting for the folder, not the guest's.
    _Atomic bool read_only;
};

// ------------------------------------------------------------------ events

#define CHANGE_RING 1024
static struct fakefs_change_event change_ring[CHANGE_RING];
static uint64_t change_head, change_tail, change_dropped;
static fakefs_change_handler_t change_handler;
static pthread_mutex_t change_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic bool change_on;
#if defined(__APPLE__)
static dispatch_source_t change_source;
#else
static pthread_cond_t change_cond = PTHREAD_COND_INITIALIZER;
#endif

static void record_change(struct mount *mount, const char *path, int op) {
    if (!change_on)
        return;
    struct hostfs *host = mount->data;
    pthread_mutex_lock(&change_lock);
    if (change_head - change_tail == CHANGE_RING) {
        change_tail++;
        change_dropped++;
    }
    struct fakefs_change_event *event = &change_ring[change_head++ % CHANGE_RING];
    snprintf(event->linux_path, sizeof(event->linux_path), "%s%s", host->point, path);
    event->op = op;
#if defined(__APPLE__)
    event->timestamp_ns = (int64_t) mach_absolute_time();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    event->timestamp_ns = (int64_t) now.tv_sec * 1000000000 + now.tv_nsec;
#endif
    event->fs_context = current != NULL && current->group != NULL ? current->group->fs_context : 0;
#if !defined(__APPLE__)
    pthread_cond_signal(&change_cond);
#endif
    pthread_mutex_unlock(&change_lock);
#if defined(__APPLE__)
    dispatch_source_merge_data(change_source, 1);
#endif
}

// Hands over one batch. Only ever run by the one consumer.
static bool change_deliver(void) {
    static struct fakefs_change_event batch[64];
    int n = 0;
    pthread_mutex_lock(&change_lock);
    while (n < 64 && change_tail != change_head)
        batch[n++] = change_ring[change_tail++ % CHANGE_RING];
    fakefs_change_handler_t handler = change_handler;
#if defined(__APPLE__)
    handler = Block_copy(handler);
#endif
    pthread_mutex_unlock(&change_lock);
    if (n > 0)
        handler(batch, n);
#if defined(__APPLE__)
    Block_release(handler);
#endif
    return n > 0;
}

#if !defined(__APPLE__)
static void *change_thread(void *UNUSED(arg)) {
    for (;;) {
        pthread_mutex_lock(&change_lock);
        while (change_tail == change_head)
            pthread_cond_wait(&change_cond, &change_lock);
        pthread_mutex_unlock(&change_lock);
        change_deliver();
    }
    return NULL;
}
#endif

void fakefs_install_change_consumer(fakefs_change_handler_t handler) {
    if (handler == NULL)
        return;
    pthread_mutex_lock(&change_lock);
    fakefs_change_handler_t old = change_handler;
#if defined(__APPLE__)
    change_handler = Block_copy(handler);
    if (old != NULL)
        Block_release(old);
#else
    change_handler = handler;
#endif
    if (old == NULL) {
#if defined(__APPLE__)
        change_source = dispatch_source_create(DISPATCH_SOURCE_TYPE_DATA_ADD, 0, 0,
                dispatch_queue_create("ish.hostfs.changes", DISPATCH_QUEUE_SERIAL));
        dispatch_source_set_event_handler(change_source, ^{ while (change_deliver()); });
        dispatch_resume(change_source);
#else
        pthread_t thread;
        if (pthread_create(&thread, NULL, change_thread, NULL) == 0)
            pthread_detach(thread);
#endif
        change_on = true;
    }
    pthread_mutex_unlock(&change_lock);
}

uint64_t fakefs_change_dropped_count(void) {
    pthread_mutex_lock(&change_lock);
    uint64_t dropped = change_dropped;
    pthread_mutex_unlock(&change_lock);
    return dropped;
}

// -------------------------------------------------------------- filesystem

static int hostfs_mount(struct mount *mount) {
    char *source = realpath(mount->source, NULL);
    if (source == NULL)
        return errno_map();
    struct stat st;
    struct hostfs *host = calloc(1, sizeof(*host));
    int err = _ENOMEM;
    if (host == NULL)
        goto fail;
    err = _EINVAL;
    if (stat(source, &st) < 0 || (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)))
        goto fail;
    host->point = strdup(mount->point);
    host->root = strdup(source);
    err = _ENOMEM;
    if (host->point == NULL || host->root == NULL)
        goto fail;
    if (S_ISREG(st.st_mode)) {
        // By name in its directory, because the app replaces such a file
        // rather than writing into it.
        char *slash = strrchr(host->root, '/');
        host->leaf = strdup(slash + 1);
        slash[slash == host->root] = '\0';
        if (host->leaf == NULL)
            goto fail;
    }
    mount->root_fd = open(host->root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (mount->root_fd < 0 || fstat(mount->root_fd, &st) < 0) {
        err = errno_map();
        goto fail;
    }
    host->dev = st.st_dev;
    host->ino = st.st_ino;
    host->read_only = (mount->flags & MS_READONLY_) != 0;
    pthread_mutex_init(&host->lock, NULL);
    free((void *) mount->source);
    mount->source = source;
    mount->data = host;
    return 0;
fail:
    if (mount->root_fd >= 0)
        close(mount->root_fd);
    if (host != NULL) {
        free(host->point);
        free(host->root);
        free(host->leaf);
        free(host);
    }
    free(source);
    return err;
}

static int hostfs_umount(struct mount *mount) {
    struct hostfs *host = mount->data;
    close(mount->root_fd);
    pthread_mutex_destroy(&host->lock);
    free(host->point);
    free(host->root);
    free(host->leaf);
    free(host);
    return 0;
}

// The path to give realfs. First makes sure root_fd is still the directory of
// that name: the app may have deleted and recreated it (a restored backup).
static const char *hostfs_path(struct mount *mount, const char *path) {
    struct hostfs *host = mount->data;
    struct stat st;
    pthread_mutex_lock(&host->lock);
    if (stat(host->root, &st) == 0 && (st.st_ino != host->ino || st.st_dev != host->dev)) {
        int fd = open(host->root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd >= 0) {
            if (fstat(fd, &st) == 0 && dup2(fd, mount->root_fd) >= 0) {
                fcntl(mount->root_fd, F_SETFD, FD_CLOEXEC);
                host->ino = st.st_ino;
                host->dev = st.st_dev;
            }
            close(fd);
        }
    }
    pthread_mutex_unlock(&host->lock);
    return host->leaf != NULL && path[0] == '\0' ? host->leaf : path;
}

static bool hostfs_read_only(struct mount *mount) {
    return ((struct hostfs *) mount->data)->read_only;
}

// A change to the name `path`. The mount's own root has none in it.
static int hostfs_may_change(struct mount *mount, const char *path) {
    if (hostfs_read_only(mount))
        return _EROFS;
    return path[0] == '\0' ? _EBUSY : 0;
}

// The app's uid is the only owner the host can record, so a file belongs to
// whoever asks, and a chown is accepted and changes nothing. The device is the
// mount's own (0: stat.c stamps it), as this may_block filesystem's must be.
static void hostfs_stat_fix(struct mount *mount, struct statbuf *stat) {
    stat->dev = 0;
    stat->rdev = 0;
    stat->uid = current != NULL ? current->fsuid : 0;
    stat->gid = current != NULL ? current->fsgid : 0;
    if (hostfs_read_only(mount) && !S_ISLNK(stat->mode))
        stat->mode &= ~0222;
}

static int hostfs_stat(struct mount *mount, const char *path, struct statbuf *stat) {
    int err = realfs.stat(mount, hostfs_path(mount, path), stat);
    if (err >= 0)
        hostfs_stat_fix(mount, stat);
    return err;
}

static int hostfs_fstat(struct fd *fd, struct statbuf *stat) {
    int err = realfs.fstat(fd, stat);
    if (err >= 0)
        hostfs_stat_fix(fd->mount, stat);
    return err;
}

static struct fd *hostfs_open(struct mount *mount, const char *path, int flags, int mode) {
    bool writes = flags & (O_CREAT_ | O_TRUNC_ | O_WRONLY_ | O_RDWR_ | O_APPEND_);
    if (writes && hostfs_read_only(mount)) {
        // O_CREAT alone of what is there already changes nothing.
        struct statbuf stat;
        if ((flags & (O_TRUNC_ | O_WRONLY_ | O_RDWR_)) || hostfs_stat(mount, path, &stat) < 0)
            return ERR_PTR(_EROFS);
        flags &= ~O_CREAT_;
        writes = false;
    }
    struct fd *fd = realfs.open(mount, hostfs_path(mount, path), flags, mode);
    if (IS_ERR(fd))
        return fd;
    // realfs's poll and fifo handling go by it.
    if (realfs.fstat(fd, &fd->stat) >= 0)
        hostfs_stat_fix(mount, &fd->stat);
    if (writes)
        record_change(mount, path, FAKEFS_CHANGE_OP_WRITE);
    return fd;
}

static ssize_t hostfs_readlink(struct mount *mount, const char *path, char *buf, size_t size) {
    return realfs.readlink(mount, hostfs_path(mount, path), buf, size);
}

static int hostfs_link(struct mount *mount, const char *src, const char *dst) {
    int err = hostfs_may_change(mount, dst);
    if (err < 0)
        return err;
    err = realfs.link(mount, hostfs_path(mount, src), dst);
    if (err >= 0)
        record_change(mount, dst, FAKEFS_CHANGE_OP_WRITE);
    return err;
}

static int hostfs_unlink(struct mount *mount, const char *path) {
    int err = hostfs_may_change(mount, path);
    if (err < 0)
        return err;
    err = realfs.unlink(mount, hostfs_path(mount, path));
    if (err >= 0)
        record_change(mount, path, FAKEFS_CHANGE_OP_UNLINK);
    return err;
}

static int hostfs_rmdir(struct mount *mount, const char *path) {
    int err = hostfs_may_change(mount, path);
    if (err < 0)
        return err;
    err = realfs.rmdir(mount, hostfs_path(mount, path));
    if (err >= 0)
        record_change(mount, path, FAKEFS_CHANGE_OP_UNLINK);
    return err;
}

static int hostfs_rename(struct mount *mount, const char *src, const char *dst) {
    int err = hostfs_may_change(mount, src);
    if (err >= 0)
        err = hostfs_may_change(mount, dst);
    if (err < 0)
        return err;
    err = realfs.rename(mount, hostfs_path(mount, src), dst);
    if (err >= 0) {
        record_change(mount, src, FAKEFS_CHANGE_OP_UNLINK);
        record_change(mount, dst, FAKEFS_CHANGE_OP_RENAME);
    }
    return err;
}

static int hostfs_exchange(struct mount *mount, const char *a, const char *b) {
    int err = hostfs_may_change(mount, a);
    if (err >= 0)
        err = hostfs_may_change(mount, b);
    if (err < 0)
        return err;
    err = realfs.exchange(mount, hostfs_path(mount, a), b);
    if (err >= 0) {
        record_change(mount, a, FAKEFS_CHANGE_OP_RENAME);
        record_change(mount, b, FAKEFS_CHANGE_OP_RENAME);
    }
    return err;
}

static int hostfs_symlink(struct mount *mount, const char *target, const char *link) {
    int err = hostfs_may_change(mount, link);
    if (err < 0)
        return err;
    err = realfs.symlink(mount, target, hostfs_path(mount, link));
    if (err >= 0)
        record_change(mount, link, FAKEFS_CHANGE_OP_WRITE);
    return err;
}

static int hostfs_mknod(struct mount *mount, const char *path, mode_t_ mode, dev_t_ dev) {
    int err = hostfs_may_change(mount, path);
    if (err < 0)
        return err;
    err = realfs.mknod(mount, hostfs_path(mount, path), mode, dev);
    if (err >= 0)
        record_change(mount, path, FAKEFS_CHANGE_OP_WRITE);
    return err;
}

static int hostfs_mkdir(struct mount *mount, const char *path, mode_t_ mode) {
    int err = hostfs_may_change(mount, path);
    if (err < 0)
        return err;
    // Usable by the app whatever the guest asked for.
    err = realfs.mkdir(mount, hostfs_path(mount, path), mode | 0700);
    if (err >= 0)
        record_change(mount, path, FAKEFS_CHANGE_OP_WRITE);
    return err;
}

static int hostfs_setattr(struct mount *mount, const char *path, struct attr attr) {
    if (hostfs_read_only(mount))
        return _EROFS;
    if (attr.type == attr_uid || attr.type == attr_gid)
        return 0;
    int err = realfs.setattr(mount, hostfs_path(mount, path), attr);
    if (err >= 0 && attr.type == attr_size)
        record_change(mount, path, FAKEFS_CHANGE_OP_TRUNCATE);
    return err;
}

static int hostfs_fsetattr(struct fd *fd, struct attr attr) {
    if (hostfs_read_only(fd->mount))
        return _EROFS;
    if (attr.type == attr_uid || attr.type == attr_gid)
        return 0;
    return realfs.fsetattr(fd, attr);
}

static int hostfs_utime(struct mount *mount, const char *path, struct timespec atime,
        struct timespec mtime, bool follow_links) {
    if (hostfs_read_only(mount))
        return _EROFS;
    return realfs.utime(mount, hostfs_path(mount, path), atime, mtime, follow_links);
}

static int hostfs_futime(struct fd *fd, struct timespec atime, struct timespec mtime) {
    if (hostfs_read_only(fd->mount))
        return _EROFS;
    return realfs.futime(fd, atime, mtime);
}

// Not in fs/mount.c's list of types: mount(2) must not reach the host with it.
const struct fs_ops hostfs = {
    .name = "hostfs", .magic = 0x7265616c,
    // A folder of a File Provider (iCloud) can take minutes to answer.
    .may_block = true,
    .mount = hostfs_mount,
    .umount = hostfs_umount,
    .statfs = realfs_statfs,
    .open = hostfs_open,
    .readlink = hostfs_readlink,
    .link = hostfs_link,
    .unlink = hostfs_unlink,
    .rmdir = hostfs_rmdir,
    .rename = hostfs_rename,
    .exchange = hostfs_exchange,
    .symlink = hostfs_symlink,
    .mknod = hostfs_mknod,
    .mkdir = hostfs_mkdir,
    .close = realfs_close,
    .stat = hostfs_stat,
    .fstat = hostfs_fstat,
    .setattr = hostfs_setattr,
    .fsetattr = hostfs_fsetattr,
    .utime = hostfs_utime,
    .futime = hostfs_futime,
    .getpath = realfs_getpath,
    .flock = realfs_flock,
};

// ------------------------------------------------------------------ routes

#define ROUTES_MAX 64
static struct route {
    uint64_t context;
    uint64_t used;
    struct mount *mount; // holds a reference
} routes[ROUTES_MAX];
static uint64_t routes_clock;
static pthread_mutex_t routes_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic(fakefs_path_translate_hook_t) translate_hook;

static bool path_below(const char *path, const char *prefix, size_t len) {
    return strncmp(path, prefix, len) == 0 && (path[len] == '/' || path[len] == '\0');
}

static struct mount *route_find_locked(uint64_t context, const char *path) {
    for (int i = 0; i < ROUTES_MAX; i++) {
        struct mount *mount = routes[i].mount;
        if (mount != NULL && routes[i].context == context &&
                path_below(path, mount->point, mount->point_len)) {
            routes[i].used = ++routes_clock;
            mount_retain(mount);
            return mount;
        }
    }
    return NULL;
}

void fakefs_set_path_translate_hook(fakefs_path_translate_hook_t hook) {
    translate_hook = hook;
    pthread_mutex_lock(&routes_lock);
    for (int i = 0; i < ROUTES_MAX; i++) {
        if (routes[i].mount != NULL)
            mount_release(routes[i].mount);
        routes[i].mount = NULL;
    }
    pthread_mutex_unlock(&routes_lock);
}

static struct mount *route_make(fakefs_path_translate_hook_t hook, uint64_t context,
        const char *path, char *host) {
    // The hook answers for a path; the mount wants the top of what it routes.
    char top[MAX_PATH], parent[MAX_PATH], parent_host[PATH_MAX];
    strcpy(top, path);
    for (;;) {
        strcpy(parent, top);
        char *slash = strrchr(parent, '/');
        char *host_slash = strrchr(host, '/');
        if (slash == NULL || slash == parent || host_slash == NULL || strcmp(slash, host_slash) != 0)
            break;
        *slash = '\0';
        if (!hook(parent, context, parent_host, sizeof(parent_host)))
            break;
        size_t len = (size_t) (host_slash - host);
        if (strlen(parent_host) != len || strncmp(parent_host, host, len) != 0)
            break;
        *host_slash = '\0';
        strcpy(top, parent);
    }
    struct mount *made = mount_make_unlisted(&hostfs, host, top, 0);
    if (made == NULL)
        return NULL;
    pthread_mutex_lock(&routes_lock);
    struct mount *mount = route_find_locked(context, path);
    if (mount != NULL) {
        pthread_mutex_unlock(&routes_lock);
        mount_release(made);
        return mount;
    }
    // Whoever is using the one that makes way has a reference of their own.
    int slot = 0;
    for (int i = 0; i < ROUTES_MAX && routes[slot].mount != NULL; i++)
        if (routes[i].mount == NULL || routes[i].used < routes[slot].used)
            slot = i;
    struct mount *old = routes[slot].mount;
    routes[slot] = (struct route) {.context = context, .used = ++routes_clock, .mount = made};
    mount_retain(made);
    pthread_mutex_unlock(&routes_lock);
    if (old != NULL)
        mount_release(old);
    return made;
}

bool hostfs_route(char *path, struct mount **mount_out) {
    fakefs_path_translate_hook_t hook = translate_hook;
    if (hook == NULL || current == NULL || current->group == NULL)
        return false;
    uint64_t context = current->group->fs_context;
    if (context == 0 || path[0] != '/')
        return false;
    pthread_mutex_lock(&routes_lock);
    struct mount *mount = route_find_locked(context, path);
    pthread_mutex_unlock(&routes_lock);
    if (mount == NULL) {
        char host[PATH_MAX];
        if (!hook(path, context, host, sizeof(host)))
            return false;
        mount = route_make(hook, context, path, host);
    }
    if (mount != NULL)
        memmove(path, path + mount->point_len, strlen(path + mount->point_len) + 1);
    *mount_out = mount;
    return true;
}

// ------------------------------------------------------------------- binds

// The link left in the data directory at a bind's point, for the app's own
// code, which goes through it by path. Relative: iOS refuses an absolute one.
static int point_link(struct mount *root, const char *name, const char *target) {
    char from[PATH_MAX], rel[PATH_MAX] = "";
    if (snprintf(from, sizeof(from), "%s/%s", root->source, name) >= (int) sizeof(from))
        return _ENAMETOOLONG;
    size_t common = 0;
    for (size_t i = 0; from[i] == target[i] && from[i] != '\0'; i++)
        if (from[i] == '/')
            common = i + 1;
    size_t len = 0;
    for (const char *p = from + common; (p = strchr(p, '/')) != NULL && len < sizeof(rel); p++)
        len += (size_t) snprintf(rel + len, sizeof(rel) - len, "../");
    if (len >= sizeof(rel) || (size_t) snprintf(rel + len, sizeof(rel) - len, "%s", target + common) >= sizeof(rel) - len)
        return _ENAMETOOLONG;

    char old[PATH_MAX];
    ssize_t old_len = readlinkat(root->root_fd, name, old, sizeof(old));
    if (old_len == (ssize_t) strlen(rel) && memcmp(old, rel, (size_t) old_len) == 0)
        return 0;
    // An empty directory, a file or a stale link. Never a tree: the app moves
    // what it wants kept before it binds, and what is left is not ours to lose.
    if (unlinkat(root->root_fd, name, 0) < 0 && errno != ENOENT &&
            unlinkat(root->root_fd, name, AT_REMOVEDIR) < 0)
        return errno_map();
    if (symlinkat(rel, root->root_fd, name) < 0)
        return errno_map();
    return 0;
}

#if ISH_FAKEFS_RAW_NAMES
// ish-arm64 kept a bound file's mode, and that it was a symlink at all, only in
// meta.db: on the host such a link is a file holding its target. Carry both
// over, once for each point, leaving the rows for that kernel to find.
static bool link_from_file(const char *file) {
    char target[MAX_PATH], tmp[PATH_MAX];
    int fd = open(file, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return false;
    ssize_t len = read(fd, target, sizeof(target));
    close(fd);
    if (len <= 0 || len == (ssize_t) sizeof(target) ||
            memchr(target, '\0', (size_t) len) != NULL || memchr(target, '\n', (size_t) len) != NULL)
        return false;
    target[len] = '\0';
    if (snprintf(tmp, sizeof(tmp), "%s.ishlink", file) >= (int) sizeof(tmp) || symlink(target, tmp) < 0)
        return false;
    if (rename(tmp, file) < 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

static int import_metadata(struct fakefs_db *fs, const char *point, const char *source) {
    struct row { char *path; uint32_t mode; } *rows = NULL;
    size_t count = 0;
    sqlite3 *db = fs->db;
    sqlite3_stmt *stmt = NULL;
    size_t len = strlen(point);
    char low[MAX_PATH + 2], high[MAX_PATH + 2];
    snprintf(low, sizeof(low), "%s/", point);
    snprintf(high, sizeof(high), "%s0", point); // '0' is '/' + 1

    db_begin_write(fs);
    db_txn_begin_sql();
    bool ok = sqlite3_exec(db, "create table if not exists hostfs_imported (path blob primary key)",
            NULL, NULL, NULL) == SQLITE_OK;
    ok = ok && sqlite3_prepare_v2(db, "insert or ignore into hostfs_imported values (?)", -1, &stmt, NULL) == SQLITE_OK;
    if (ok) {
        sqlite3_bind_blob(stmt, 1, point, (int) len, SQLITE_TRANSIENT);
        ok = sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db) == 1;
    }
    sqlite3_finalize(stmt);
    stmt = NULL;
    if (ok && sqlite3_prepare_v2(db, "select path, stat from paths natural join stats "
            "where path >= ? and path < ? order by path", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_blob(stmt, 1, low, (int) len + 1, SQLITE_TRANSIENT);
        sqlite3_bind_blob(stmt, 2, high, (int) len + 1, SQLITE_TRANSIENT);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            struct ish_stat st;
            if (sqlite3_column_bytes(stmt, 1) != sizeof(st))
                continue;
            memcpy(&st, sqlite3_column_blob(stmt, 1), sizeof(st));
            if (!S_ISLNK(st.mode) && !(S_ISREG(st.mode) && (st.mode & 0111)))
                continue;
            struct row *grown = realloc(rows, (count + 1) * sizeof(*rows));
            if (grown == NULL)
                break;
            rows = grown;
            rows[count].path = strndup(sqlite3_column_blob(stmt, 0), (size_t) sqlite3_column_bytes(stmt, 0));
            rows[count].mode = st.mode;
            if (rows[count].path != NULL)
                count++;
        }
    }
    sqlite3_finalize(stmt);
    db_commit(fs);

    int done = 0;
    for (size_t i = 0; i < count; i++) {
        char file[PATH_MAX];
        struct stat st;
        if (snprintf(file, sizeof(file), "%s%s", source, rows[i].path + len) < (int) sizeof(file) &&
                lstat(file, &st) == 0 && S_ISREG(st.st_mode)) {
            if (S_ISLNK(rows[i].mode))
                done += link_from_file(file);
            else
                done += chmod(file, (st.st_mode & 07777) | (rows[i].mode & 0111)) == 0;
        }
        free(rows[i].path);
    }
    free(rows);
    return done;
}
#endif

static pthread_mutex_t binds_lock = PTHREAD_MUTEX_INITIALIZER;

static struct mount *root_fakefs(void) {
    char path[MAX_PATH] = "";
    struct mount *root = mount_find(path);
    if (root != NULL && root->fs != &fakefs) {
        mount_release(root);
        root = NULL;
    }
    return root;
}

// The bind at exactly `point`, with a reference.
static struct mount *bind_at(const char *point) {
    struct mount *mount, *found = NULL;
    lock(&mounts_lock, 0);
    list_for_each_entry(&mounts, mount, mounts) {
        if (mount->fs == &hostfs && mount->bind_origin == NULL && !mount->detached &&
                strcmp(mount->point, point) == 0) {
            found = mount;
            found->refcount++;
            break;
        }
    }
    unlock(&mounts_lock);
    return found;
}

static void bind_detach(const char *point) {
    lock(&mounts_lock, 0);
    int err = do_umount_lazy(point);
    unlock(&mounts_lock);
    if (err >= 0)
        proc_mountinfo_notify_changed();
}

static int bind_locked(struct mount *root, const char *point, const char *host_path, bool read_only) {
    char source[PATH_MAX];
    struct stat st;
    host_path_t name;
    if (realpath(host_path, source) == NULL || stat(source, &st) < 0)
        return errno_map();
    if (point[0] != '/' || point[1] == '\0' || !path_is_normalized(point) || strlen(point) >= MAX_PATH)
        return _EINVAL;
    if (fake_path_to_host(point + 1, name, sizeof(name)) == NULL)
        return _ENAMETOOLONG;

    struct mount *old = bind_at(point);
    if (old != NULL) {
        bool same = strcmp(old->source, source) == 0;
        if (same) {
            struct hostfs *host = old->data;
            lock(&mounts_lock, 0);
            host->read_only = read_only;
            old->flags = read_only ? old->flags | MS_READONLY_ : old->flags & ~MS_READONLY_;
            unlock(&mounts_lock);
        }
        mount_release(old);
        if (same)
            return point_link(root, name, source);
        bind_detach(point);
    }

    int err = point_link(root, name, source);
    if (err < 0)
        return err;
    // The point has to be a name in the filesystem it is mounted on.
    struct fakefs_db *fs = fakefs_db_thread(&root->fakefs);
    struct ish_stat want = {.mode = S_ISDIR(st.st_mode) ? S_IFDIR | 0755 : S_IFREG | 0644};
    struct ish_stat have;
    db_begin_write(fs);
    ino_t inode = 0;
    if (!path_read_stat(fs, point, &have, &inode))
        path_create(fs, point, &want);
    else if ((have.mode & S_IFMT) != (want.mode & S_IFMT))
        inode_write_stat(fs, inode, &want);
    db_commit(fs);
#if ISH_FAKEFS_RAW_NAMES
    if (!read_only && S_ISDIR(st.st_mode)) {
        int imported = import_metadata(fs, point, source);
        if (imported > 0)
            printk("hostfs: %s: %d modes and symlinks carried over from meta.db\n", point, imported);
    }
#endif
    err = mount_attach(&hostfs, source, point, "", read_only ? MS_READONLY_ : 0);
    if (err >= 0)
        mount_set_display_source(point, "minis"); // not the app's container path
    return err;
}

int fakefs_bind_mount(const char *linux_path, const char *host_path, bool read_only) {
    struct mount *root = root_fakefs();
    if (root == NULL)
        return _ENODEV;
    pthread_mutex_lock(&binds_lock);
    int err = bind_locked(root, linux_path, host_path, read_only);
    pthread_mutex_unlock(&binds_lock);
    mount_release(root);
    if (err < 0)
        printk("hostfs: cannot bind %s: %d\n", linux_path, err);
    return err;
}

int fakefs_bind_unmount(const char *linux_path) {
    struct mount *root = root_fakefs();
    if (root == NULL)
        return _ENODEV;
    int err = _ENOENT;
    pthread_mutex_lock(&binds_lock);
    struct mount *mount = bind_at(linux_path);
    if (mount != NULL) {
        mount_release(mount);
        bind_detach(linux_path);
        host_path_t name;
        struct stat st;
        if (fake_path_to_host(linux_path + 1, name, sizeof(name)) != NULL &&
                fstatat(root->root_fd, name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode))
            unlinkat(root->root_fd, name, 0);
        struct fakefs_db *fs = fakefs_db_thread(&root->fakefs);
        db_begin_write(fs);
        ino_t inode = path_unlink(fs, linux_path);
        db_commit(fs);
        if (inode != 0)
            inode_check_orphaned(root, inode);
        err = 0;
    }
    pthread_mutex_unlock(&binds_lock);
    mount_release(root);
    return err;
}
