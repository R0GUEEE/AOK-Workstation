#ifndef FS_PIPE_H
#define FS_PIPE_H
#include <stdatomic.h>
#include <stdbool.h>
#include <sys/types.h>

// The front of a host pipe, once tee(2) has looked at it.
//
// A guest's pipe is a host pipe, and a host pipe cannot be read without taking
// the bytes out. So what tee looks at is moved here, and this is read before
// the pipe is: the bytes stay in front of whatever the pipe still holds, and
// writers go on writing to the pipe. Only reading, polling, FIONREAD and a
// checkpoint, which all ask what the pipe holds, need to know.
//
// Nearly no pipe is ever teed, so one costs two words until it is. All zeroes
// is a pipe with nothing looked at.
struct pipe_ahead_bytes;
struct pipe_ahead {
    // Reads of the host pipe under way by those who found `bytes` NULL. Such a
    // read never waits. The first look waits for them, or it could take the
    // bytes in front of the ones they are taking.
    atomic_uint reading;
    _Atomic(struct pipe_ahead_bytes *) bytes;
};

// F_GETPIPE_SZ and F_SETPIPE_SZ: how much a pipe or FIFO holds, or EBADF from
// anything else. The host decides how much, so to ask for no more than that is
// to be told what there is, and to ask for more is EPERM, as for a caller past
// fs.pipe-max-size on Linux.
struct fd;
int pipe_capacity(struct fd *fd);
int pipe_set_capacity(struct fd *fd, unsigned size);

// read(2) on a host pipe that is set O_NONBLOCK: a count, or -1 with errno.
ssize_t pipe_ahead_read(struct pipe_ahead *ahead, int real_fd, void *buf, size_t size);
// The same, leaving the bytes to be read. *moved says whether any left the
// host pipe, whose own watchers may then have missed them.
ssize_t pipe_ahead_peek(struct pipe_ahead *ahead, int real_fd, void *buf, size_t size, bool *moved);
// How many bytes are here, in front of the host pipe's.
size_t pipe_ahead_size(struct pipe_ahead *ahead);
void pipe_ahead_destroy(struct pipe_ahead *ahead);

#endif
