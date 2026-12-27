#ifndef FS_FASYNC_H
#define FS_FASYNC_H
#include "kernel/errno.h"
#include "fs/fd.h"

// Signal-driven I/O (fs/fasync.c): O_ASYNC, F_SETOWN, F_SETSIG, and the SIGURG
// of out-of-band data.

// Whether Linux sends signals about such a file at all.
bool fasync_supported(struct fd *fd);
// O_ASYNC on or off. `f` is the descriptor asked through: the one a signal names.
int fasync_set(struct fd *fd, fd_t f, bool on);
// The file has another owner.
void fasync_owner_changed(struct fd *fd);
// A write or a connect through `f` returned `res` of `size` bytes. One that has
// been put off, or cut short, is one the owner is told it can go on with.
void fasync_put_off(fd_t f);
static inline int_t fasync_wrote(fd_t f, int_t res, size_t size) {
    if (res == _EAGAIN || res == _EINPROGRESS || (res >= 0 && (size_t) res < size))
        fasync_put_off(f);
    return res;
}
#endif
