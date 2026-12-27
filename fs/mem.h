#ifndef FS_NULL_H
#define FS_NULL_H

#include <stdbool.h>
#include "kernel/fs.h"
#include "fs/dev.h"

extern struct dev_ops mem_dev;

// /dev/null or /dev/zero: a write never looks at its data, so a bad buffer is no
// error.
bool mem_dev_looks_at_nothing(struct fd *fd);

// The kernel-log stream behind /dev/kmsg and /proc/kmsg. *pos is an absolute
// position (kernel/log.h) that the caller keeps; the read blocks until there
// is something past it unless nonblock.
ssize_t kmsg_stream_read(unsigned long *pos, void *buf, size_t bufsize, bool nonblock);
int kmsg_stream_poll(unsigned long pos);
// Have anything watching /dev/kmsg woken, by a thread of its own: ish_vprintk's
// caller may hold any lock.
void kmsg_notify_readers(void);

#endif
