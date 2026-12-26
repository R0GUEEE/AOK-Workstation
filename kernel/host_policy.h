#ifndef KERNEL_HOST_POLICY_H
#define KERNEL_HOST_POLICY_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

// What an embedding app may impose on the guest. The interface is ish-arm64's.
// None of it does anything until the app sets it.

// Called on the forking thread for each new process (not for a thread). A
// negative guest errno refuses it. Must not take kernel locks.
typedef int (*ish_fork_guard_t)(void);
void ish_set_fork_guard(ish_fork_guard_t guard);

// New processes a second, over all of the guest; 0 for no limit. Those over it
// are delayed, never refused, and a process that forks little is not delayed.
void ish_set_fork_rate_limit(unsigned per_sec, unsigned burst);
void ish_fork_rate_stats(uint64_t *throttled, uint64_t *bypassed, uint64_t *sleep_ns);

// Called on each guest thread now and then while it runs guest code, holding
// nothing; it may sleep there, which is how the app throttles the guest.
typedef int (*ish_timer_tick_hook_t)(void);
void ish_set_timer_tick_hook(ish_timer_tick_hook_t hook);

// The app's reading of its memory: what it may use in all, and what is left of
// that. Under a tenth left, or critical, the guest gets no more large mappings,
// until there is over 15%. It adds to host_mem_headroom_low(), which takes its
// own reading and does not depend on this one.
void ish_set_memory_status(uint64_t limit, uint64_t available, bool critical);

// Progress, for a watchdog that must not take a lock (kernel/freeze_watch.h).
extern _Atomic uint64_t ish_guest_forks;
extern _Atomic uint64_t ish_guest_syscalls;
extern _Atomic int64_t ish_live_guest_procs;

// ---- For the kernel.
int host_policy_fork(void);
void host_policy_tick(void);
bool host_policy_memory_low(void);
void host_policy_proc_new(void);
void host_policy_proc_gone(void);

#endif
