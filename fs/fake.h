#ifndef ISH_INTERNAL
#error "for internal use only"
#endif

#ifndef FS_FAKE_H
#define FS_FAKE_H

#include "kernel/fs.h"
#include "fs/fake-db.h"
#include "misc.h"

struct fd *fakefs_open_inode(struct mount *mount, ino_t inode);

// ---- For the embedding app (fs/hostfs.c). Same interface as ish-arm64's.

// Show a host directory or regular file at linux_path, which needs a parent
// that exists. Again at the same path: changes read_only or the host path.
// Call from any thread, after mount_root.
int fakefs_bind_mount(const char *linux_path, const char *host_path, bool read_only);
int fakefs_bind_unmount(const char *linux_path);

// Changes the guest makes in bound and routed directories.
#define FAKEFS_CHANGE_OP_WRITE     0 // opened for writing, or created
#define FAKEFS_CHANGE_OP_UNLINK    1 // also the old name of a rename
#define FAKEFS_CHANGE_OP_RENAME    2 // the new name
#define FAKEFS_CHANGE_OP_TRUNCATE  3
struct fakefs_change_event {
    char linux_path[1024];
    int op;
    int64_t timestamp_ns; // mach_absolute_time()
    uint64_t fs_context;  // of the thread group that made it
};
#if defined(__APPLE__)
typedef void (^fakefs_change_handler_t)(const struct fakefs_change_event *batch, int count);
#else
typedef void (*fakefs_change_handler_t)(const struct fakefs_change_event *batch, int count);
#endif
// The handler runs on one serial queue; the batch is only good for the call.
void fakefs_install_change_consumer(fakefs_change_handler_t handler);
uint64_t fakefs_change_dropped_count(void);

// Per-process routing. For a thread group with a nonzero fs_context (struct
// tgroup, inherited by fork) the hook may send a guest path to a host one.
// The top of each routed directory is remembered, so for one context it must
// always lead to the same host path. Called with no kernel lock held.
typedef bool (*fakefs_path_translate_hook_t)(const char *guest_path, uint64_t fs_context,
        char *out_host_path, size_t out_size);
void fakefs_set_path_translate_hook(fakefs_path_translate_hook_t hook);

// For fs/generic.c: whether `path` is routed for the current task. If so it is
// trimmed and *mount is its mount, with a reference, or NULL if that failed.
bool hostfs_route(char *path, struct mount **mount);

#endif
