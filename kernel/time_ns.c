// Time namespaces: see kernel/time_ns.h.

#include <stdlib.h>
#include <string.h>
#include "fs/proc.h"
#include "kernel/errno.h"
#include "kernel/ipc_ns.h"
#include "kernel/task.h"
#include "kernel/time.h"
#include "kernel/time_ns.h"
#include "kernel/user_ns.h"

#define TIME_NS_SEC INT64_C(1000000000)
// Linux's KTIME_SEC_MAX, the seconds an int64_t of nanoseconds holds. A clock
// may be moved no further than half of it.
#define TIME_NS_SEC_MAX (INT64_MAX / TIME_NS_SEC)

struct time_namespace *time_ns_retain(struct time_namespace *ns) {
    if (ns != NULL)
        atomic_fetch_add(&ns->refcount, 1);
    return ns;
}

void time_ns_release(struct time_namespace *ns) {
    if (ns == NULL || atomic_fetch_sub(&ns->refcount, 1) != 1)
        return;
    user_ns_release(ns->user_ns);
    free(ns);
}

struct time_namespace *time_ns_new(struct time_namespace *from, struct user_namespace *owner) {
    struct time_namespace *ns = calloc(1, sizeof(*ns));
    if (ns == NULL)
        return NULL;
    atomic_init(&ns->refcount, 1);
    ns->inode = ns_alloc_inum();
    ns->user_ns = user_ns_retain(owner);
    lock_init(&ns->lock, "time_ns\0");
    if (from != NULL) {
        atomic_init(&ns->monotonic_ns, atomic_load(&from->monotonic_ns));
        atomic_init(&ns->boottime_ns, atomic_load(&from->boottime_ns));
    }
    return ns;
}

void time_ns_settle(struct time_namespace *ns) {
    if (ns == NULL)
        return;
    lock(&ns->lock, 0);
    ns->in_use = true;
    unlock(&ns->lock);
}

struct time_namespace *time_ns_for_children(struct task *task) {
    return task->time_ns_for_children != NULL ? task->time_ns_for_children : task->time_ns;
}

void time_ns_exec(void) {
    // Only the task itself changes these, so it may look without the lock.
    if (current->time_ns_for_children == NULL)
        return;
    time_ns_settle(current->time_ns_for_children);
    lock(&current->general_lock, 0);
    struct time_namespace *left = current->time_ns;
    current->time_ns = current->time_ns_for_children;
    current->time_ns_for_children = NULL;
    unlock(&current->general_lock);
    time_ns_release(left);
}

int64_t time_ns_offset(unsigned clock) {
    struct time_namespace *ns = current != NULL ? current->time_ns : NULL;
    if (ns == NULL)
        return 0;
    switch (clock) {
        case CLOCK_MONOTONIC_:
        case CLOCK_MONOTONIC_RAW_:
        case CLOCK_MONOTONIC_COARSE_:
            return atomic_load_explicit(&ns->monotonic_ns, memory_order_relaxed);
        case CLOCK_BOOTTIME_:
        case CLOCK_BOOTTIME_ALARM_:
            return atomic_load_explicit(&ns->boottime_ns, memory_order_relaxed);
        default:
            return 0;
    }
}

int64_t time_ns_uptime_offset(void) {
    return time_ns_offset(CLOCK_BOOTTIME_);
}

// An offset as the seconds it was written with, and 0 to 999999999 ns more.
static void time_ns_show_one(struct proc_data *buf, const char *name, int64_t ns) {
    int64_t sec = ns / TIME_NS_SEC, nsec = ns % TIME_NS_SEC;
    if (nsec < 0) {
        nsec += TIME_NS_SEC;
        sec--;
    }
    proc_printf(buf, "%-10s %10lld %9lld\n", name, (long long) sec, (long long) nsec);
}

void time_ns_show_offsets(struct time_namespace *ns, struct proc_data *buf) {
    time_ns_show_one(buf, "monotonic", ns != NULL ? atomic_load(&ns->monotonic_ns) : 0);
    time_ns_show_one(buf, "boottime", ns != NULL ? atomic_load(&ns->boottime_ns) : 0);
}

struct time_ns_change {
    unsigned clock;
    int64_t sec, nsec;
};

static void skip_blanks(const char **p, const char *end) {
    while (*p < end && (**p == ' ' || (**p >= '\t' && **p <= '\r')))
        (*p)++;
}

// A decimal number, as the kernel's sscanf takes one: no '+', a '-' only
// where one is allowed, and it ends at the first thing that is no digit.
static bool take_number(const char **p, const char *end, bool may_be_negative, int64_t *out) {
    skip_blanks(p, end);
    bool negative = may_be_negative && *p < end && **p == '-';
    if (negative)
        (*p)++;
    if (*p >= end || **p < '0' || **p > '9')
        return false;
    int64_t value = 0;
    for (; *p < end && **p >= '0' && **p <= '9'; (*p)++) {
        // Past any answer but "out of range", which it goes on being.
        if (value <= TIME_NS_SEC_MAX * 2)
            value = value * 10 + (**p - '0');
    }
    *out = negative ? -value : value;
    return true;
}

// One line: a clock by name or number, seconds, nanoseconds. What follows on
// the line is not looked at.
static bool parse_change(const char *p, const char *end, struct time_ns_change *out) {
    skip_blanks(&p, end);
    const char *word = p;
    while (p < end && *p != ' ' && !(*p >= '\t' && *p <= '\r') && p - word < 9)
        p++;
    size_t len = (size_t) (p - word);
    if ((len == 9 && memcmp(word, "monotonic", 9) == 0) || (len == 1 && *word == '1'))
        out->clock = CLOCK_MONOTONIC_;
    else if ((len == 8 && memcmp(word, "boottime", 8) == 0) || (len == 1 && *word == '7'))
        out->clock = CLOCK_BOOTTIME_;
    else
        return false;
    return take_number(&p, end, true, &out->sec) && take_number(&p, end, false, &out->nsec) &&
        out->nsec < TIME_NS_SEC;
}

// Is the clock still between zero and half of what can be counted, with it?
static bool change_in_range(const struct time_ns_change *change) {
    if (change->sec > TIME_NS_SEC_MAX || change->sec < -TIME_NS_SEC_MAX)
        return false;
    struct timespec now = guest_clock_machine_now(change->clock);
    int64_t sec = (int64_t) now.tv_sec + change->sec + (now.tv_nsec + change->nsec) / TIME_NS_SEC;
    return sec >= 0 && sec <= TIME_NS_SEC_MAX / 2;
}

int time_ns_write_offsets(struct time_namespace *ns, const char *text, size_t size,
        struct fd *opened) {
    if (size >= 4096)
        return _EINVAL;
    const char *pos = text, *end = text + size;
    // Two lines at a time, one for each clock there is, each two all or
    // nothing. (Linux takes the first two of a longer write and answers how
    // much that was; its writer then comes back with the rest.)
    do {
        struct time_ns_change change[2];
        unsigned count = 0;
        while (pos < end && count < 2) {
            const char *line_end = memchr(pos, '\n', (size_t) (end - pos));
            if (line_end == NULL)
                line_end = end;
            if (!parse_change(pos, line_end, &change[count++]))
                return _EINVAL;
            pos = line_end < end ? line_end + 1 : end;
        }
        // The right to set the clock, in the user namespace it was made in,
        // asked of whoever opened the file.
        if (!fd_ns_capable(opened, ns != NULL ? ns->user_ns : NULL, CAP_SYS_TIME_))
            return _EPERM;
        for (unsigned i = 0; i < count; i++) {
            if (!change_in_range(&change[i]))
                return _ERANGE;
        }
        if (ns == NULL)
            return _EACCES;
        lock(&ns->lock, 0);
        bool in_use = ns->in_use;
        for (unsigned i = 0; i < count && !in_use; i++) {
            atomic_store(change[i].clock == CLOCK_MONOTONIC_ ? &ns->monotonic_ns : &ns->boottime_ns,
                    change[i].sec * TIME_NS_SEC + change[i].nsec);
        }
        unlock(&ns->lock);
        if (in_use)
            return _EACCES;
    } while (pos < end);
    return 0;
}
