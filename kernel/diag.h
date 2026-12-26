#ifndef KERNEL_DIAG_H
#define KERNEL_DIAG_H

#include <stddef.h>
#include <stdint.h>

// What an embedding app's crash report says about the guest: which kind of
// thread crashed, some counters, and the last processes to start and end.
// Kept in kernel/host_policy.c.

enum ish_diag_counter {
    DIAG_EXECS,
    DIAG_EXIT_GROUPS,
    DIAG_OWN_THREADS,
    DIAG_BORROWS,
    DIAG_FORK_REFUSED,
    DIAG_MM_DESTROYED,
    DIAG_COUNTER_COUNT
};
void ish_diag_add(enum ish_diag_counter counter, uint64_t n);

enum ish_diag_event {
    DIAG_EV_EXEC,
    DIAG_EV_EXIT_GROUP, // a: wait status, b: threads
};
void ish_diag_event(enum ish_diag_event type, int64_t a, int64_t b);

// A guest thread, once, as it starts.
void ish_diag_thread_own(int pid);
// An app thread is about to run kernel code (become_new_init_child, say), and
// is done with it.
void ish_diag_borrow_begin(void);
void ish_diag_borrow_end(void);

// One line of name=value. Returns its length.
size_t ish_diag_describe(char *buf, size_t size);

// For a signal handler: no allocation, no lock, only write(2).
void ish_diag_write_crash(int fd);

#endif
