// FUTEX_WAIT_REQUEUE_PI and FUTEX_CMP_REQUEUE_PI: a condition variable whose
// waiters go from its word to a PI lock, or come back holding it. AOK said ENOSYS
// to the first, and the second compared the wrong number. Measured on Linux 6.18.
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <linux/futex.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "test_common.h"

static _Atomic uint32_t cond, lock, other, plain;
static _Atomic int holding, inside, most, done, state;

static void ck(const char *label, long got, long want) {
    if (got != want)
        failf(label, (uint64_t) got, 0, 0, (uint64_t) want, 0, 0);
    test_logf("  %-62s got=%ld want=%ld\n", label, got, want);
}
static long fx(_Atomic uint32_t *w, int op, uint32_t val, const void *ts, _Atomic uint32_t *w2, uint32_t val3) {
    long nr = SYS_futex;
#ifdef SYS_futex_time64
    if (sizeof(long) == 4 && sizeof(time_t) == 8)
        nr = SYS_futex_time64;
#endif
    return syscall(nr, w, op, val, ts, w2, val3) < 0 ? -errno : 0;
}
static long requeue_op(int op, int wake, int max, uint32_t val3, _Atomic uint32_t *to) {
    long r = syscall(SYS_futex, &cond, op, wake, (long) max, to, val3);
    return r < 0 ? -errno : r;
}
static long requeue(int max) {
    return requeue_op(FUTEX_CMP_REQUEUE_PI, 1, max, atomic_load(&cond), &lock);
}
static uint32_t tid(void) {
    return (uint32_t) syscall(SYS_gettid);
}
static void take(void) {
    uint32_t free_ = 0;
    if (!atomic_compare_exchange_strong(&lock, &free_, tid()))
        ck("FUTEX_LOCK_PI", fx(&lock, FUTEX_LOCK_PI, 0, NULL, NULL, 0), 0);
}
static void drop(void) {
    uint32_t mine = tid();
    if (!atomic_compare_exchange_strong(&lock, &mine, 0))
        ck("FUTEX_UNLOCK_PI", fx(&lock, FUTEX_UNLOCK_PI, 0, NULL, NULL, 0), 0);
}
static struct timespec in_ms(clockid_t clock, long ms) {
    struct timespec t;
    clock_gettime(clock, &t);
    t.tv_sec += ms / 1000;
    t.tv_nsec += ms % 1000 * 1000000;
    if (t.tv_nsec >= 1000000000) {
        t.tv_sec++;
        t.tv_nsec -= 1000000000;
    }
    return t;
}
static void nap(int ms) {
    usleep(ms * 1000);
}

// Comes back with the lock, whichever way it got it.
static void *waiter(void *arg) {
    (void) arg;
    long r = fx(&cond, FUTEX_WAIT_REQUEUE_PI, 0, NULL, &lock, 0);
    ck("woken with the lock", r, 0);
    ck("and its name is on it", atomic_load(&lock) & FUTEX_TID_MASK, tid());
    int now = atomic_fetch_add(&inside, 1) + 1;
    if (now > atomic_load(&most))
        atomic_store(&most, now);
    nap(2);
    atomic_fetch_sub(&inside, 1);
    drop();
    atomic_fetch_add(&done, 1);
    return NULL;
}
static void start(pthread_t *t, int n, void *(*fn)(void *)) {
    atomic_store(&cond, 0);
    atomic_store(&done, 0);
    atomic_store(&most, 0);
    for (int i = 0; i < n; i++)
        pthread_create(&t[i], NULL, fn, NULL);
    nap(150);   // until they wait: a wait that was not there yet is EAGAIN's
}
static void join(pthread_t *t, int n) {
    for (int i = 0; i < n; i++)
        pthread_join(t[i], NULL);
}

static void *timed(void *arg) {
    struct timespec t = in_ms(CLOCK_MONOTONIC, 400);
    (void) arg;
    atomic_store(&holding, (int) fx(&cond, FUTEX_WAIT_REQUEUE_PI, 0, &t, &lock, 0));
    return NULL;
}
static void on_signal(int sig) {
    (void) sig;
    atomic_fetch_add(&state, 1);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    pthread_t t[5];
    struct timespec past = in_ms(CLOCK_MONOTONIC, 0), soon = in_ms(CLOCK_REALTIME, 50);

    // What is refused.
    ck("nobody waiting", requeue(INT_MAX), 0);
    ck("and the lock is left alone", atomic_load(&lock), 0);
    ck("the word is another", requeue_op(FUTEX_CMP_REQUEUE_PI, 1, 1, 9, &lock), -EAGAIN);
    ck("to wake two", requeue_op(FUTEX_CMP_REQUEUE_PI, 2, 1, 0, &lock), -EINVAL);
    ck("to wake none", requeue_op(FUTEX_CMP_REQUEUE_PI, 0, 1, 0, &lock), -EINVAL);
    ck("onto itself", requeue_op(FUTEX_CMP_REQUEUE_PI, 1, 1, 0, &cond), -EINVAL);
    ck("by the other clock", requeue_op(FUTEX_CMP_REQUEUE_PI | FUTEX_CLOCK_REALTIME, 1, 1, 0, &lock), -ENOSYS);
    ck("wait for itself", fx(&cond, FUTEX_WAIT_REQUEUE_PI, 0, &past, &cond, 0), -EINVAL);
    ck("wait, the word is another", fx(&cond, FUTEX_WAIT_REQUEUE_PI, 7, &past, &lock, 0), -EAGAIN);
    ck("wait, too late", fx(&cond, FUTEX_WAIT_REQUEUE_PI, 0, &past, &lock, 0), -ETIMEDOUT);
    ck("wait, by the clock on the wall",
       fx(&cond, FUTEX_WAIT_REQUEUE_PI | FUTEX_CLOCK_REALTIME, 0, &soon, &lock, 0), -ETIMEDOUT);
    ck("the lock is as it was", atomic_load(&lock), 0);

    // The lock free: the first is given it, the others wait for it.
    start(t, 5, waiter);
    ck("another wake", requeue_op(FUTEX_WAKE, 1, 0, 0, NULL), -EINVAL);
    ck("another requeue", requeue_op(FUTEX_CMP_REQUEUE, 1, 1, 0, &plain), -EINVAL);
    ck("another lock", requeue_op(FUTEX_CMP_REQUEUE_PI, 1, 1, 0, &other), -EINVAL);
    ck("one alone", requeue(0), 1);
    nap(100);
    ck("came back", atomic_load(&done), 1);
    ck("and the rest", requeue(INT_MAX), 4);
    join(t, 5);
    ck("one at a time", atomic_load(&most), 1);
    ck("the lock is free", atomic_load(&lock), 0);

    // The lock held, as a broadcast has it.
    take();
    start(t, 5, waiter);
    ck("all five to a lock that is held", requeue(INT_MAX), 5);
    nap(50);
    ck("none has it", atomic_load(&done), 0);
    ck("the word says they wait", atomic_load(&lock), tid() | FUTEX_WAITERS);
    drop();
    join(t, 5);
    ck("one at a time again", atomic_load(&most), 1);
    ck("free again", atomic_load(&lock), 0);

    // Requeued, and the time is up before the lock is free.
    take();
    start(t, 1, timed);
    ck("requeue one", requeue(0), 1);
    join(t, 1);
    ck("its time is up at the lock", atomic_load(&holding), -ETIMEDOUT);
    drop();

    // A signal is taken, and the wait goes on.
    struct sigaction sa = {.sa_handler = on_signal};
    sigaction(SIGUSR1, &sa, NULL);
    start(t, 1, waiter);
    pthread_kill(t[0], SIGUSR1);
    nap(50);
    ck("a handler ran", atomic_load(&state), 1);
    ck("and it waits still", requeue(0), 1);
    join(t, 1);

    // A lock that nobody has.
    start(t, 1, waiter);
    atomic_store(&lock, 0x3ffffff0);
    ck("its owner is no thread", requeue(0), -ESRCH);
    atomic_store(&lock, 0);
    ck("given up", requeue(0), 1);
    join(t, 1);
    return finish_suite("futex_requeue_pi");
}
