// Limits an embedding app puts on the guest, and what it can see of it. See
// host_policy.h and diag.h.

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "debug.h"
#include "kernel/calls.h"
#include "kernel/diag.h"
#include "kernel/host_policy.h"
#include "kernel/task.h"

_Atomic uint64_t ish_guest_forks;
_Atomic uint64_t ish_guest_syscalls;
_Atomic int64_t ish_live_guest_procs;

static uint64_t monotonic_ns(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t) now.tv_sec * 1000000000 + (uint64_t) now.tv_nsec;
}

// ------------------------------------------------------------------- forks

static _Atomic(ish_fork_guard_t) fork_guard;

void ish_set_fork_guard(ish_fork_guard_t guard) {
    fork_guard = guard;
}

// A token bucket every new process draws from. One that finds it empty takes
// its token in advance and sleeps until it would have come, which keeps the
// waiters in order. A process that has forked little lately is let through and
// charged nothing: a loop's backlog must not hold up a new shell.
#define FORK_LIGHT 12.0
#define FORK_SLEEP_MAX_NS 500000000ull
#define FORK_SLICE_NS 20000000ull

static pthread_mutex_t rate_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic unsigned rate_per_sec;
static double rate_burst, rate_tokens;
static uint64_t rate_last_ns;
static _Atomic uint64_t rate_throttled, rate_bypassed, rate_sleep_ns;

void ish_set_fork_rate_limit(unsigned per_sec, unsigned burst) {
    pthread_mutex_lock(&rate_lock);
    rate_burst = burst != 0 ? burst : per_sec;
    rate_tokens = rate_burst;
    rate_last_ns = monotonic_ns();
    rate_per_sec = per_sec;
    pthread_mutex_unlock(&rate_lock);
}

void ish_fork_rate_stats(uint64_t *throttled, uint64_t *bypassed, uint64_t *sleep_ns) {
    if (throttled != NULL)
        *throttled = rate_throttled;
    if (bypassed != NULL)
        *bypassed = rate_bypassed;
    if (sleep_ns != NULL)
        *sleep_ns = rate_sleep_ns;
}

static void fork_rate_wait(void) {
    unsigned rate = rate_per_sec;
    if (rate == 0)
        return;
    uint64_t now = monotonic_ns();
    double since = current->fork_last_ns != 0 ? (double) (now - current->fork_last_ns) / 1e9 : 10;
    current->fork_recent = since >= 8 ? 1 : current->fork_recent / (1 + 2 * since) + 1;
    current->fork_last_ns = now;

    pthread_mutex_lock(&rate_lock);
    if (now > rate_last_ns) {
        rate_tokens += (double) (now - rate_last_ns) / 1e9 * rate;
        rate_last_ns = now;
    }
    if (rate_tokens > rate_burst)
        rate_tokens = rate_burst;
    bool light = rate_tokens < 1 && current->fork_recent < FORK_LIGHT;
    if (!light)
        rate_tokens -= 1;
    double owed = light ? 0 : -rate_tokens / rate * 1e9;
    pthread_mutex_unlock(&rate_lock);
    if (light)
        rate_bypassed++;
    if (owed <= 0)
        return;

    uint64_t left = owed < FORK_SLEEP_MAX_NS ? (uint64_t) owed : FORK_SLEEP_MAX_NS;
    rate_throttled++;
    // In slices: a kill, or a checkpoint, does not wait for it.
    while (left > 0 && !task_wake_signal_pending()) {
        uint64_t slice = left < FORK_SLICE_NS ? left : FORK_SLICE_NS;
        struct timespec ts = {.tv_nsec = (long) slice};
        nanosleep(&ts, NULL);
        left -= slice;
        rate_sleep_ns += slice;
    }
    // The wait was ours, not the task's pace.
    current->fork_last_ns = monotonic_ns();
}

int host_policy_fork(void) {
    ish_fork_guard_t guard = fork_guard;
    int err = guard != NULL ? guard() : 0;
    if (err < 0)
        return err;
    fork_rate_wait();
    return 0;
}

// ------------------------------------------------------------------- ticks

static _Atomic(ish_timer_tick_hook_t) tick_hook;

void ish_set_timer_tick_hook(ish_timer_tick_hook_t hook) {
    tick_hook = hook;
}

void host_policy_tick(void) {
    ish_timer_tick_hook_t hook = tick_hook;
    if (hook != NULL)
        hook();
}

// ------------------------------------------------------------------ memory

// Older than this, the feed says nothing: platform/darwin.c's own reading,
// which is always taken, goes on deciding.
#define MEMORY_FEED_STALE_NS 2000000000ull
static _Atomic uint64_t memory_feed_ns;
static _Atomic bool memory_braked;

void ish_set_memory_status(uint64_t limit, uint64_t available, bool critical) {
    bool was = memory_braked;
    bool braked = critical || available < limit / 100 * (was ? 15 : 10);
    memory_feed_ns = monotonic_ns();
    memory_braked = braked;
    if (was != braked)
        printk("memory: %s, %llu of %llu MB left%s\n",
                braked ? "refusing large guest allocations" : "guest allocations allowed again",
                (unsigned long long) (available >> 20), (unsigned long long) (limit >> 20),
                critical ? " (critical pressure)" : "");
}

bool host_policy_memory_low(void) {
    return memory_braked && monotonic_ns() - memory_feed_ns < MEMORY_FEED_STALE_NS;
}

// ------------------------------------------------------------- diagnostics

static _Atomic uint64_t counters[DIAG_COUNTER_COUNT];
static const char *const counter_names[DIAG_COUNTER_COUNT] = {
    [DIAG_EXECS] = "execs",
    [DIAG_EXIT_GROUPS] = "exit_groups",
    [DIAG_OWN_THREADS] = "own_threads",
    [DIAG_BORROWS] = "borrows",
    [DIAG_FORK_REFUSED] = "fork_refused",
    [DIAG_MM_DESTROYED] = "mm_destroyed",
};
static _Atomic int64_t peak_procs;

void ish_diag_add(enum ish_diag_counter counter, uint64_t n) {
    atomic_fetch_add_explicit(&counters[counter], n, memory_order_relaxed);
}

void host_policy_proc_new(void) {
    int64_t live = atomic_fetch_add_explicit(&ish_live_guest_procs, 1, memory_order_relaxed) + 1;
    int64_t seen = peak_procs;
    while (live > seen && !atomic_compare_exchange_weak(&peak_procs, &seen, live));
}

void host_policy_proc_gone(void) {
    atomic_fetch_sub_explicit(&ish_live_guest_procs, 1, memory_order_relaxed);
}

#define EVENTS 64
static struct event {
    _Atomic uint64_t seq; // its index + 1 once written
    uint64_t ns;
    int64_t a, b;
    int32_t pid;
    enum ish_diag_event type;
    char comm[16];
} events[EVENTS];
static _Atomic uint64_t events_head;
static const char *const event_names[] = {
    [DIAG_EV_EXEC] = "exec",
    [DIAG_EV_EXIT_GROUP] = "exit_group",
};

void ish_diag_event(enum ish_diag_event type, int64_t a, int64_t b) {
    uint64_t index = atomic_fetch_add_explicit(&events_head, 1, memory_order_relaxed);
    struct event *event = &events[index % EVENTS];
    atomic_store_explicit(&event->seq, 0, memory_order_release);
    event->ns = monotonic_ns();
    event->type = type;
    event->a = a;
    event->b = b;
    event->pid = current != NULL ? current->pid : -1;
    memset(event->comm, 0, sizeof(event->comm));
    if (current != NULL)
        memcpy(event->comm, current->comm, sizeof(event->comm) - 1);
    atomic_store_explicit(&event->seq, index + 1, memory_order_release);
}

// Which threads run guest code. A pthread key and not __thread: the crash
// handler reads it, and Darwin allocates a thread's __thread block when it is
// first touched.
struct thread_record {
    bool own;
    int32_t borrow_depth;
    uint32_t borrows;
    int32_t last_pid;
};
static pthread_key_t record_key;
static pthread_once_t record_once = PTHREAD_ONCE_INIT;
static _Atomic bool record_ready;

static void record_key_create(void) {
    record_ready = pthread_key_create(&record_key, free) == 0;
}

static struct thread_record *record_get(void) {
    pthread_once(&record_once, record_key_create);
    if (!record_ready)
        return NULL;
    struct thread_record *record = pthread_getspecific(record_key);
    if (record == NULL && (record = calloc(1, sizeof(*record))) != NULL &&
            pthread_setspecific(record_key, record) != 0) {
        free(record);
        record = NULL;
    }
    return record;
}

void ish_diag_thread_own(int pid) {
    ish_diag_add(DIAG_OWN_THREADS, 1);
    struct thread_record *record = record_get();
    if (record != NULL) {
        record->own = true;
        record->last_pid = pid;
    }
}

void ish_diag_borrow_begin(void) {
    ish_diag_add(DIAG_BORROWS, 1);
    struct thread_record *record = record_get();
    if (record != NULL) {
        record->borrow_depth++;
        record->borrows++;
    }
}

void ish_diag_borrow_end(void) {
    struct thread_record *record = record_get();
    if (record == NULL)
        return;
    if (current != NULL)
        record->last_pid = current->pid;
    if (record->borrow_depth > 0)
        record->borrow_depth--;
}

// Text that needs no allocation, no lock and no stdio: a crash handler's.
struct text {
    char *buf;
    size_t size, len;
};

static void put(struct text *text, const char *string) {
    while (*string != '\0' && text->len + 1 < text->size) {
        char c = *string++;
        text->buf[text->len++] = (c >= ' ' && c < 127) || c == '\n' ? c : '?';
    }
    if (text->size > 0)
        text->buf[text->len] = '\0';
}

static void put_num(struct text *text, const char *label, int64_t value) {
    char digits[24];
    size_t i = sizeof(digits);
    uint64_t left = value < 0 ? -(uint64_t) value : (uint64_t) value;
    digits[--i] = '\0';
    do
        digits[--i] = (char) ('0' + left % 10);
    while ((left /= 10) != 0);
    put(text, label);
    if (value < 0)
        put(text, "-");
    put(text, digits + i);
}

static void put_counters(struct text *text) {
    put_num(text, "procs=", ish_live_guest_procs);
    put_num(text, " peak_procs=", peak_procs);
    put_num(text, " forks=", (int64_t) ish_guest_forks);
    put_num(text, " syscalls=", (int64_t) ish_guest_syscalls);
    put_num(text, " fork_throttled=", (int64_t) rate_throttled);
    put_num(text, " memory_low=", host_policy_memory_low());
    for (int i = 0; i < DIAG_COUNTER_COUNT; i++) {
        put(text, " ");
        put(text, counter_names[i]);
        put_num(text, "=", (int64_t) counters[i]);
    }
    put(text, "\n");
}

size_t ish_diag_describe(char *buf, size_t size) {
    struct text text = {.buf = buf, .size = size};
    put_counters(&text);
    return text.len;
}

static void put_flush(int fd, struct text *text) {
    size_t done = 0;
    while (done < text->len) {
        ssize_t n = write(fd, text->buf + done, text->len - done);
        if (n <= 0)
            break;
        done += (size_t) n;
    }
    text->len = 0;
}

void ish_diag_write_crash(int fd) {
    if (fd < 0)
        return;
    char buf[1024];
    struct text text = {.buf = buf, .size = sizeof(buf)};
    struct thread_record *record = record_ready ? pthread_getspecific(record_key) : NULL;
    put(&text, "[ish-diag] ");
    if (record == NULL) {
        put(&text, "role=app in_kernel=no ish_history=none\n");
    } else {
        put(&text, record->own ? "role=ish" : "role=app");
        put(&text, record->own || record->borrow_depth > 0 ? " in_kernel=yes" : " in_kernel=no");
        put_num(&text, " borrow_depth=", record->borrow_depth);
        put_num(&text, " borrows=", record->borrows);
        put_num(&text, " last_pid=", record->last_pid);
        // A thread with a record has run kernel code, so `current` exists.
        put_num(&text, " current=", current != NULL ? current->pid : -1);
        put(&text, "\n");
    }
    put(&text, "[ish-diag] ");
    put_counters(&text);
    put_flush(fd, &text);

    uint64_t now = monotonic_ns();
    uint64_t head = events_head;
    for (uint64_t i = head > EVENTS ? head - EVENTS : 0; i < head; i++) {
        struct event *event = &events[i % EVENTS];
        if (atomic_load_explicit(&event->seq, memory_order_acquire) != i + 1)
            continue;
        put(&text, "[ish-diag] ev ");
        put(&text, event_names[event->type]);
        put_num(&text, " ms_ago=", (int64_t) ((now - event->ns) / 1000000));
        put_num(&text, " pid=", event->pid);
        put(&text, " comm=\"");
        put(&text, event->comm);
        put_num(&text, "\" a=", event->a);
        put_num(&text, " b=", event->b);
        put(&text, "\n");
        put_flush(fd, &text);
    }
}
