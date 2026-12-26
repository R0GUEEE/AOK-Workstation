// netfs: a read-only filesystem served by the embedding app's callbacks. The
// interface and its contract, ish-arm64's, are in fs/netfs.h.

#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "debug.h"
#include "kernel/calls.h"
#include "kernel/errno.h"
#include "kernel/fs.h"
#include "kernel/signal.h"
#include "kernel/task.h"
#include "fs/fd.h"
#include "fs/netfs.h"
#include "fs/poll.h"
#include "fs/proc.h"
#include "util/list.h"

#define NETFS_MAGIC 0x6e657466 // "netf"

static pthread_mutex_t host_lock = PTHREAD_MUTEX_INITIALIZER;
static struct netfs_host_ops host;
static bool host_set;

int netfs_set_host_ops(const struct netfs_host_ops *ops) {
    if (ops != NULL && (ops->abi != NETFS_HOST_ABI || ops->size < sizeof(*ops)))
        return _EINVAL;
    pthread_mutex_lock(&host_lock);
    host_set = ops != NULL;
    if (ops != NULL)
        host = *ops;
    pthread_mutex_unlock(&host_lock);
    return 0;
}

static bool host_get(struct netfs_host_ops *out) {
    pthread_mutex_lock(&host_lock);
    bool set = host_set;
    *out = host;
    pthread_mutex_unlock(&host_lock);
    return set;
}

struct netfs_mount {
    uint64_t handle;
    char name[NAME_MAX + 1]; // in /proc/fs/netfs
    struct list link;
};
static struct list registry = LIST_INITIALIZER(registry);
static pthread_mutex_t registry_lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t mount_handle(struct mount *mount) {
    return ((struct netfs_mount *) mount->data)->handle;
}

// ------------------------------------------------------------------- calls

static _Atomic bool trace_on; // /proc/fs/netfs_trace
static _Atomic uint64_t next_call = 1;

struct host_call {
    uint64_t id;
    sigset_t mask;
    bool was_blocked;
};

// The task's half of a cancel: publish the id, then look for a signal that
// already ends it. A sender queues its signal under sighand->lock before it
// reads the id (signal_wake_task), so one of the two always sees the other.
static int call_begin(struct host_call *call, const char *op, const char *path) {
    *call = (struct host_call) {.id = next_call++};
    if (trace_on)
        printk("netfs: call %llu %s %s\n", (unsigned long long) call->id, op, path);
    current->netfs_call = call->id;
    if (signal_fatal_pending()) {
        current->netfs_call = 0;
        return _EINTR;
    }
    // The wake pokes stay out: the app may be on a small stack of its own
    // (cgo) here. For the same reason nobody may wait for this thread to
    // answer one, which io_block says.
    sigset_t pokes;
    sigemptyset(&pokes);
    sigaddset(&pokes, SIGUSR1);
    sigaddset(&pokes, SIGUSR2);
    pthread_sigmask(SIG_BLOCK, &pokes, &call->mask);
    call->was_blocked = current->io_block;
    task_may_block_start();
    return 0;
}

// Takes the app's result, 0 or a positive Linux errno.
static int call_end(struct host_call *call, int err) {
    if (!call->was_blocked)
        task_may_block_end();
    current->netfs_call = 0;
    pthread_sigmask(SIG_SETMASK, &call->mask, NULL);
    if (trace_on)
        printk("netfs: call %llu ends: %d\n", (unsigned long long) call->id, err);
    return err > 0 ? -err : err;
}

void netfs_cancel_call(uint64_t id) {
    struct netfs_host_ops ops;
    if (id != 0 && host_get(&ops) && ops.cancel != NULL)
        ops.cancel(id);
}

// Whose share of the app's patience a call uses: the chat's, or the session's.
static uint64_t budget_key(void) {
    if (current->group->fs_context != 0)
        return current->group->fs_context;
    return 1ull << 63 | (uint32_t) current->group->sid;
}

// -------------------------------------------------------------- filesystem

// FNV-1a: one number for one path, for as long as the mount lasts.
static ino_t path_inode(const char *path, size_t len) {
    if (len == 0)
        return 1;
    uint64_t hash = 0xcbf29ce484222325;
    for (size_t i = 0; i < len; i++)
        hash = (hash ^ (unsigned char) path[i]) * 0x100000001b3;
    return hash <= 1 ? hash + 2 : hash;
}

static void stat_fill(struct statbuf *stat, const char *path, const struct netfs_host_attr *attr) {
    *stat = (struct statbuf) {
        // Whatever the server says: nothing here can be executed.
        .mode = attr->is_dir ? S_IFDIR | 0555 : S_IFREG | 0444,
        .inode = path_inode(path, strlen(path)),
        .nlink = attr->is_dir ? 2 : 1,
        .size = attr->is_dir ? 0 : attr->size,
        .blksize = 4096,
        .atime = (dword_t) attr->mtime_sec,
        .mtime = (dword_t) attr->mtime_sec,
        .ctime = (dword_t) attr->mtime_sec,
        .atime_nsec = (dword_t) attr->mtime_nsec,
        .mtime_nsec = (dword_t) attr->mtime_nsec,
        .ctime_nsec = (dword_t) attr->mtime_nsec,
    };
    stat->blocks = (stat->size + 511) / 512;
}

static int attr_get(struct mount *mount, const char *path, struct netfs_host_attr *attr) {
    *attr = (struct netfs_host_attr) {};
    // The root is known: listing what it is mounted in waits for no server.
    if (path[0] == '\0') {
        attr->is_dir = true;
        return 0;
    }
    struct netfs_host_ops ops;
    if (!host_get(&ops))
        return _ENOTCONN;
    struct host_call call;
    int err = call_begin(&call, "stat", path);
    if (err < 0)
        return err;
    return call_end(&call, ops.stat(mount_handle(mount), path, call.id, budget_key(), attr));
}

struct netfs_file {
    char path[MAX_PATH];
    struct netfs_host_attr attr;
    // A directory's listing, taken when it is opened. Position 0 is ".", 1 is
    // "..".
    struct netfs_host_dirent *entries;
    size_t count, pos;
};
static const struct fd_ops netfs_fdops;

static void file_free(struct netfs_file *file) {
    struct netfs_host_ops ops;
    host_get(&ops); // its last ones will do
    if (file->entries != NULL)
        ops.free_dirents(file->entries);
    free(file);
}

static struct fd *netfs_open(struct mount *mount, const char *path, int flags, int UNUSED(mode)) {
    if ((flags & O_ACCMODE_) != O_RDONLY_ || (flags & O_TRUNC_))
        return ERR_PTR(_EROFS);
    struct netfs_file *file = calloc(1, sizeof(*file));
    if (file == NULL)
        return ERR_PTR(_ENOMEM);
    snprintf(file->path, sizeof(file->path), "%s", path);
    int err = attr_get(mount, path, &file->attr);
    if (err == _ENOENT && (flags & O_CREAT_))
        err = _EROFS;
    struct netfs_host_ops ops;
    if (err >= 0 && file->attr.is_dir) {
        struct host_call call;
        err = host_get(&ops) ? call_begin(&call, "readdir", path) : _ENOTCONN;
        if (err >= 0)
            err = call_end(&call, ops.readdir(mount_handle(mount), path, call.id, budget_key(),
                                              &file->entries, &file->count));
    }
    struct fd *fd = NULL;
    if (err >= 0 && (fd = fd_create(&netfs_fdops)) == NULL)
        err = _ENOMEM;
    if (err < 0) {
        file_free(file);
        return ERR_PTR(err);
    }
    fd->real_fd = -1;
    fd->fs_data = file;
    return fd;
}

static int netfs_stat(struct mount *mount, const char *path, struct statbuf *stat) {
    struct netfs_host_attr attr;
    int err = attr_get(mount, path, &attr);
    if (err >= 0)
        stat_fill(stat, path, &attr);
    return err;
}

static int netfs_fstat(struct fd *fd, struct statbuf *stat) {
    struct netfs_file *file = fd->fs_data;
    stat_fill(stat, file->path, &file->attr);
    return 0;
}

static int netfs_getpath(struct fd *fd, char *buf) {
    strcpy(buf, ((struct netfs_file *) fd->fs_data)->path);
    return 0;
}

static int netfs_fs_mount(struct mount *mount) {
    struct netfs_host_ops ops;
    if (!host_get(&ops))
        return _ENODEV;
    struct netfs_mount *net = calloc(1, sizeof(*net));
    if (net == NULL)
        return _ENOMEM;
    int err = ops.attach(mount->source, mount->info, &net->handle);
    if (err != 0) {
        free(net);
        return err > 0 ? -err : err;
    }
    const char *slash = strrchr(mount->point, '/');
    snprintf(net->name, sizeof(net->name), "%s", slash != NULL ? slash + 1 : mount->point);
    mount->data = net;
    pthread_mutex_lock(&registry_lock);
    list_add_tail(&registry, &net->link);
    pthread_mutex_unlock(&registry_lock);
    return 0;
}

static int netfs_fs_umount(struct mount *mount) {
    struct netfs_mount *net = mount->data;
    pthread_mutex_lock(&registry_lock);
    list_remove(&net->link);
    pthread_mutex_unlock(&registry_lock);
    struct netfs_host_ops ops;
    if (host_get(&ops) && ops.detach != NULL)
        ops.detach(net->handle);
    free(net);
    return 0;
}

static int netfs_statfs(struct mount *UNUSED(mount), struct statfsbuf *stat) {
    *stat = (struct statfsbuf) {.type = NETFS_MAGIC, .bsize = 4096, .frsize = 4096, .namelen = NAME_MAX};
    return 0;
}

static int refuse_path(struct mount *UNUSED(m), const char *UNUSED(path)) {
    return _EROFS;
}
static int refuse_paths(struct mount *UNUSED(m), const char *UNUSED(a), const char *UNUSED(b)) {
    return _EROFS;
}
static int refuse_mkdir(struct mount *UNUSED(m), const char *UNUSED(path), mode_t_ UNUSED(mode)) {
    return _EROFS;
}
static int refuse_mknod(struct mount *UNUSED(m), const char *UNUSED(path), mode_t_ UNUSED(mode), dev_t_ UNUSED(dev)) {
    return _EROFS;
}
static int refuse_setattr(struct mount *UNUSED(m), const char *UNUSED(path), struct attr UNUSED(attr)) {
    return _EROFS;
}
static int refuse_fsetattr(struct fd *UNUSED(fd), struct attr UNUSED(attr)) {
    return _EROFS;
}
static int refuse_utime(struct mount *UNUSED(m), const char *UNUSED(path), struct timespec UNUSED(atime),
        struct timespec UNUSED(mtime), bool UNUSED(follow)) {
    return _EROFS;
}

// Not in fs/mount.c's list of types: what may be attached is the app's to say.
const struct fs_ops netfs = {
    .name = "netfs", .magic = NETFS_MAGIC,
    .may_block = true,
    .mount = netfs_fs_mount,
    .umount = netfs_fs_umount,
    .statfs = netfs_statfs,
    .open = netfs_open,
    .stat = netfs_stat,
    .fstat = netfs_fstat,
    .getpath = netfs_getpath,
    .link = refuse_paths,
    .unlink = refuse_path,
    .rmdir = refuse_path,
    .rename = refuse_paths,
    .symlink = refuse_paths,
    .mknod = refuse_mknod,
    .mkdir = refuse_mkdir,
    .setattr = refuse_setattr,
    .fsetattr = refuse_fsetattr,
    .utime = refuse_utime,
};

// ------------------------------------------------------------- descriptors

static ssize_t netfs_pread(struct fd *fd, void *buf, size_t size, off_t off) {
    struct netfs_file *file = fd->fs_data;
    if (file->attr.is_dir)
        return _EISDIR;
    if (off < 0)
        return _EINVAL;
    if (size == 0 || (uint64_t) off >= file->attr.size)
        return 0;
    struct netfs_host_ops ops;
    if (!host_get(&ops))
        return _ENOTCONN;
    struct host_call call;
    int err = call_begin(&call, "read", file->path);
    if (err < 0)
        return err;
    size_t n = 0;
    err = call_end(&call, ops.read(mount_handle(fd->mount), file->path, (uint64_t) off, buf, size,
                                   call.id, budget_key(), &n));
    if (err < 0)
        return err;
    return (ssize_t) (n < size ? n : size);
}

static off_t_ netfs_lseek(struct fd *fd, off_t_ off, int whence) {
    struct netfs_file *file = fd->fs_data;
    if (file->attr.is_dir) {
        if (whence != LSEEK_SET || off < 0)
            return _EINVAL;
        file->pos = (size_t) off;
        return off;
    }
    int err = generic_seek(fd, off, whence, file->attr.size);
    return err < 0 ? err : (off_t_) fd->offset;
}

static int netfs_readdir(struct fd *fd, struct dir_entry *entry) {
    struct netfs_file *file = fd->fs_data;
    if (!file->attr.is_dir)
        return _ENOTDIR;
    if (file->pos >= file->count + 2)
        return 0;
    size_t pos = file->pos++;
    size_t len = strlen(file->path);
    entry->type = dir_entry_type_for_mode(S_IFDIR);
    if (pos < 2) {
        strcpy(entry->name, pos == 0 ? "." : "..");
        while (pos == 1 && len > 0 && file->path[--len] != '/');
        entry->inode = path_inode(file->path, len);
        return 1;
    }
    struct netfs_host_dirent *dirent = &file->entries[pos - 2];
    char path[MAX_PATH + sizeof(dirent->name) + 1];
    int path_len = snprintf(path, sizeof(path), "%s/%.*s", file->path,
            (int) sizeof(dirent->name) - 1, dirent->name);
    entry->inode = path_inode(path, (size_t) path_len);
    if (!dirent->attr.is_dir)
        entry->type = dir_entry_type_for_mode(S_IFREG);
    strcpy(entry->name, path + len + 1);
    return 1;
}

static unsigned long netfs_telldir(struct fd *fd) {
    return ((struct netfs_file *) fd->fs_data)->pos;
}

static void netfs_seekdir(struct fd *fd, unsigned long pos) {
    ((struct netfs_file *) fd->fs_data)->pos = pos;
}

static int netfs_poll(struct fd *UNUSED(fd)) {
    return POLL_READ | POLL_WRITE;
}

static int netfs_close(struct fd *fd) {
    if (fd->fs_data != NULL)
        file_free(fd->fs_data);
    fd->fs_data = NULL;
    return 0;
}

// No mmap: ENODEV for the guest.
static const struct fd_ops netfs_fdops = {
    .name = "netfs",
    .pread = netfs_pread,
    .lseek = netfs_lseek,
    .readdir = netfs_readdir,
    .telldir = netfs_telldir,
    .seekdir = netfs_seekdir,
    .poll = netfs_poll,
    .close = netfs_close,
};

// ----------------------------------------------------------------- the app

int netfs_mount(const char *point, const char *source, const char *options) {
    static pthread_mutex_t mount_lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mount_lock);
    int err = _EBUSY;
    if (!mount_exists_at_point(point))
        err = mount_attach(&netfs, source, point, options != NULL ? options : "", MS_READONLY_);
    pthread_mutex_unlock(&mount_lock);
    return err;
}

int netfs_umount(const char *point) {
    return mount_detach(point);
}

void netfs_log_transition(const char *line) {
    printk("netfs: %s\n", line);
}

// ---------------------------------------------------------------- /proc/fs

static void proc_netfs_getname(struct proc_entry *entry, char *buf) {
    strcpy(buf, entry->name);
}

static int proc_netfs_show(struct proc_entry *entry, struct proc_data *data) {
    struct netfs_host_ops ops;
    bool set = host_get(&ops) && ops.status != NULL;
    char text[2048] = "";
    int err = _ENOENT;
    struct netfs_mount *net;
    pthread_mutex_lock(&registry_lock); // status never waits
    list_for_each_entry(&registry, net, link) {
        if (strcmp(net->name, entry->name) == 0) {
            err = set ? ops.status(net->handle, text, sizeof(text)) : _ENOTCONN;
            break;
        }
    }
    pthread_mutex_unlock(&registry_lock);
    if (err != 0)
        return err > 0 ? -err : err;
    proc_buf_append(data, text, strnlen(text, sizeof(text)));
    return 0;
}

static struct proc_dir_entry proc_netfs_entry = {
    .getname = proc_netfs_getname, .show = proc_netfs_show,
};

static bool proc_netfs_readdir(struct proc_entry *UNUSED(entry), unsigned long *index, struct proc_entry *next_entry) {
    char *name = NULL;
    unsigned long i = 0;
    struct netfs_mount *net;
    pthread_mutex_lock(&registry_lock);
    list_for_each_entry(&registry, net, link) {
        if (i++ == *index) {
            name = strdup(net->name);
            break;
        }
    }
    pthread_mutex_unlock(&registry_lock);
    if (name == NULL)
        return false;
    (*index)++;
    *next_entry = (struct proc_entry) {.meta = &proc_netfs_entry, .name = name};
    return true;
}

static int proc_trace_show(struct proc_entry *UNUSED(entry), struct proc_data *data) {
    proc_printf(data, "%d\n", trace_on);
    return 0;
}

static int proc_trace_update(struct proc_entry *UNUSED(entry), struct proc_data *data) {
    if (data->size < 1)
        return _EINVAL;
    trace_on = data->data[0] == '1';
    return 0;
}

struct proc_children proc_fs_children = PROC_CHILDREN({
    {"netfs", S_IFDIR, .readdir = proc_netfs_readdir},
    {"netfs_trace", S_IFREG | 0644, .show = proc_trace_show, .update = proc_trace_update},
});
