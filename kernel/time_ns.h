#ifndef KERNEL_TIME_NS_H
#define KERNEL_TIME_NS_H

// Time namespaces (CLONE_NEWTIME, Linux 5.6): two offsets, added to what the
// tasks in one read of the clocks that count from boot. CLOCK_MONOTONIC, with
// its _RAW and _COARSE forms, is moved by one; CLOCK_BOOTTIME, with its _ALARM
// form, by the other, and so is everything that says how long the machine has
// been up (/proc/uptime, sysinfo, btime in /proc/stat, a process's start time
// in /proc/PID/stat). Everything that takes an absolute time on one of those
// clocks takes it with the offset in it. CLOCK_REALTIME is the machine's.
//
// A task is in one namespace and makes its children in one, which differ
// after unshare(CLONE_NEWTIME): that makes a namespace for the children and
// leaves the caller where it was. A process enters the one set aside for it
// when it gets an address space of its own, at a fork without CLONE_VM or at
// an exec -- Linux's clocks are partly a page mapped into the process.
//
// The offsets are written before anyone is in the namespace, through
// /proc/PID/timens_offsets, and never after (EACCES).
//
// The initial namespace is `task->time_ns == NULL`, and its offsets are none.
// `task->time_ns_for_children` is NULL when it is the namespace the task is in.

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "misc.h"
#include "util/sync.h"

struct fd;
struct proc_data;
struct task;
struct user_namespace;

struct time_namespace {
    atomic_uint refcount;
    unsigned long inode;            // its identity in /proc/<pid>/ns/time
    struct user_namespace *user_ns; // the user namespace it was made in. Owns a reference.
    lock_t lock;                    // held to write the offsets, and to end that
    bool in_use;                    // some task has been in it; guarded by lock
    _Atomic int64_t monotonic_ns, boottime_ns;
};

// NULL-is-initial pointers: retain and release accept NULL.
struct time_namespace *time_ns_retain(struct time_namespace *ns);
void time_ns_release(struct time_namespace *ns);
// A new one with nobody in it, starting with the offsets of `from`, owned by
// `owner`; NULL when out of memory.
struct time_namespace *time_ns_new(struct time_namespace *from, struct user_namespace *owner);
// A task is about to be in it: the offsets are what they are from here on.
void time_ns_settle(struct time_namespace *ns);

// Where `task`'s children are made. (Its general_lock, or the task itself.)
struct time_namespace *time_ns_for_children(struct task *task);
// The calling task has a new address space of its own (exec): it enters the
// namespace set aside for its children, if one was.
void time_ns_exec(void);

// What the calling task's namespace adds to guest clock `clock` (CLOCK_*_), in
// ns: 0 off a task, in the initial namespace, and for a clock no offset moves.
int64_t time_ns_offset(unsigned clock);
// The one for uptime: CLOCK_BOOTTIME's.
int64_t time_ns_uptime_offset(void);

// /proc/<pid>/timens_offsets, for the namespace that process's children are
// made in. `opened` is the file the write came through.
void time_ns_show_offsets(struct time_namespace *ns, struct proc_data *buf);
int time_ns_write_offsets(struct time_namespace *ns, const char *text, size_t size,
        struct fd *opened);

#endif
