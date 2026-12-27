/*
 * timer_thread_cpu_early.c -- a CLOCK_THREAD_CPUTIME_ID timer must not fire
 * before its thread has used the CPU time it was armed for.
 *
 * AOK runs such a timer on a host thread that samples the owning thread's CPU
 * clock (posix_timer_thread_cpu_now, kernel/time.c). The sampler counted in
 * jiffies, 10ms steps, and timer_set takes "now" from it at the arming, so an
 * arming was anchored at the last step before it: a 5ms timer armed at 7.3ms
 * of CPU was due at 5ms by that clock, and fired once it read 10ms -- 2.7ms of
 * CPU after it was armed. Linux never fires one before the thread has used
 * the time asked for.
 *
 * A thread that only spins does not show it. The timer thread naps the time
 * left on the WALL clock between samples, and a spinning thread's CPU clock
 * keeps pace with the wall, so by the first sample the whole 5ms has gone and
 * the expiry comes late, by up to a step, rather than early (0 early rounds in
 * 20 on the old binary). A thread that also sleeps runs its CPU clock slower
 * than the wall, and the timer thread samples it with the 5ms not yet used. So
 * after each arming this spins in BURST_NS bursts with a NAP_NS sleep between
 * them, as any thread with work and waits does.
 *
 * Each round spins a random 1-9ms first, to land the arming anywhere in a
 * step, then reads the clock, arms the timer for 5ms, and reads the clock
 * again. It then polls: the pending set first, the clock after, so a signal
 * seen pending was queued before that clock reading. Seen with less than 5ms
 * gone since the reading BEFORE the arming, it fired early, since the arming
 * came after that reading. The signal stays blocked; sigpending is the
 * witness, not the timer under test. The signal must also come, within
 * LATE_NS of CPU after it was due.
 *
 * Before the fix, on the Mac CLI: 11-14 of 30 rounds fired early on each of
 * the six test roots, the earliest with 0.2-2.2ms of the 5ms used. After it,
 * every expiry came 5.016-5.045ms after the reading before the arming. Linux
 * 6.12 (camd, -m64 and -m32) passes, its expiries up to 14ms late.
 *
 * And a timer that is the first thing a new thread makes is timed from that
 * thread's CPU time. For as long as its creator had yet to come back from making
 * it, it was timed from the creator's, and came late by all of that. Those
 * threads, some asking their timers for the time while others are being made,
 * also stopped the whole machine: the timer's lock and the process table's were
 * taken in both orders.
 *
 * A timer on the clock of a thread that has ended never fires, says it has
 * nothing left, and cannot be armed again (ESRCH). It fired at once. And a
 * timer can be made on any thread of the process (pthread_getcpuclockid), which
 * was EINVAL for any but the caller.
 *
 * Exits 0 and prints "timer_thread_cpu_early: PASS" on success.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "test_common.h"

#define NS 1000000000LL
#define ROUNDS 30
/* The random spin before each arming: PRE_MIN_NS plus up to PRE_SPAN_NS. */
#define PRE_MIN_NS 1000000LL
#define PRE_SPAN_NS 8000000LL
#define ARM_NS 5000000LL
/* After the arming: spin this much CPU, then sleep this long, and again. */
#define BURST_NS 250000LL
#define NAP_NS 1000000LL
/* How much CPU past its due time the signal may take. Linux checks CPU timers
 * on the scheduler tick, which a thread that sleeps most of the time is often
 * not running for: it is late there by a few ticks. */
#define LATE_NS 100000000LL

#define SIG SIGUSR2

static long long clock_ns(clockid_t c) {
    struct timespec t;
    clock_gettime(c, &t);
    return (long long) t.tv_sec * NS + t.tv_nsec;
}

static long long cpu_ns(void) {
    return clock_ns(CLOCK_THREAD_CPUTIME_ID);
}

static int sig_pending(void) {
    sigset_t p;
    sigpending(&p);
    return sigismember(&p, SIG);
}

static void drain(void) {
    sigset_t one;
    sigemptyset(&one);
    sigaddset(&one, SIG);
    siginfo_t si;
    struct timespec zero = {0, 0};
    while (sigtimedwait(&one, &si, &zero) > 0)
        ;
}

#define NEW_THREADS 400
#define CREATOR_CPU_NS 300000000LL

/* The most the timer said it had left, or -1. */
static void *new_thread(void *arg) {
    long long *most = arg;
    struct sigevent sev;
    memset(&sev, 0, sizeof(sev));
    sev.sigev_notify = SIGEV_NONE;
    timer_t timer;
    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec = ARM_NS;
    *most = -1;
    if (timer_create(CLOCK_THREAD_CPUTIME_ID, &sev, &timer) != 0)
        return NULL;
    if (timer_settime(timer, 0, &its, NULL) == 0) {
        for (int i = 0; i < 40; i++) {
            timer_gettime(timer, &its);
            long long left = (long long) its.it_value.tv_sec * NS + its.it_value.tv_nsec;
            if (left > *most)
                *most = left;
            sched_yield();
        }
    }
    timer_delete(timer);
    return NULL;
}

static void check_new_threads(void) {
    while (cpu_ns() < CREATOR_CPU_NS)
        ;
    int late = 0, unmade = 0;
    long long worst = 0;
    for (int i = 0; i < NEW_THREADS; i += 8) {
        pthread_t th[8];
        long long most[8];
        for (int j = 0; j < 8; j++)
            if (pthread_create(&th[j], NULL, new_thread, &most[j]) != 0) {
                printf("FAIL pthread_create\n");
                exit(1);
            }
        for (int j = 0; j < 8; j++) {
            pthread_join(th[j], NULL);
            unmade += most[j] < 0;
            late += most[j] > ARM_NS;
            if (most[j] > worst)
                worst = most[j];
        }
    }
    if (late != 0 || unmade != 0) {
        printf("FAIL %d of %d new threads' timers for %.1fms of CPU had more left than that, "
               "up to %.3fms; %d could not be made\n",
               late, NEW_THREADS, ARM_NS / 1e6, worst / 1e6, unmade);
        failures_total++;
    }
}

static int arm(timer_t timer, long long value_ns, long long interval_ns) {
    struct itimerspec its = {
        .it_value = {value_ns / NS, value_ns % NS},
        .it_interval = {interval_ns / NS, interval_ns % NS},
    };
    return timer_settime(timer, 0, &its, NULL) == 0 ? 0 : errno;
}

static long long left_ns(timer_t timer, long long *interval) {
    struct itimerspec its;
    memset(&its, 0x55, sizeof(its));
    if (timer_gettime(timer, &its) != 0)
        return -errno;
    *interval = (long long) its.it_interval.tv_sec * NS + its.it_interval.tv_nsec;
    return (long long) its.it_value.tv_sec * NS + its.it_value.tv_nsec;
}

static void expect(const char *what, int ok) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failures_total += !ok;
}

static timer_t ended_timer[2];

static void *makes_timers_and_ends(void *unused) {
    struct sigevent sev;
    memset(&sev, 0, sizeof(sev));
    sev.sigev_notify = SIGEV_SIGNAL;
    sev.sigev_signo = SIG;
    for (int i = 0; i < 2; i++)
        if (timer_create(CLOCK_THREAD_CPUTIME_ID, &sev, &ended_timer[i]) != 0 ||
                arm(ended_timer[i], 50000000, i * 50000000) != 0)
            return "";
    return unused;
}

static void check_ended_thread(void) {
    pthread_t th;
    void *failed;
    if (pthread_create(&th, NULL, makes_timers_and_ends, NULL) != 0) {
        printf("FAIL pthread_create\n");
        exit(1);
    }
    pthread_join(th, &failed);
    expect("a thread makes and arms two timers on its CPU clock, and ends", failed == NULL);
    if (failed != NULL)
        return;
    struct timespec nap = {0, 150000000};
    nanosleep(&nap, NULL);
    expect("neither fires", !sig_pending());
    for (int i = 0; i < 2; i++) {
        long long interval = -1, left = left_ns(ended_timer[i], &interval);
        expect(i ? "the periodic one has nothing left, and no interval" : "the other has nothing left",
               left == 0 && interval == 0);
        expect("arming it is ESRCH", arm(ended_timer[i], 50000000, 0) == ESRCH);
        expect("so is disarming it", arm(ended_timer[i], 0, 0) == ESRCH);
        expect("it can be deleted", timer_delete(ended_timer[i]) == 0);
    }
    drain();
}

static pthread_mutex_t turn_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t turn_cond = PTHREAD_COND_INITIALIZER;
static int turn;

static void turn_to(int n) {
    pthread_mutex_lock(&turn_lock);
    turn = n;
    pthread_cond_broadcast(&turn_cond);
    pthread_mutex_unlock(&turn_lock);
}

static void turn_wait(int n) {
    pthread_mutex_lock(&turn_lock);
    while (turn != n)
        pthread_cond_wait(&turn_cond, &turn_lock);
    pthread_mutex_unlock(&turn_lock);
}

static void *burns_when_told(void *unused) {
    turn_wait(1);
    long long until = cpu_ns() + 100000000;
    while (cpu_ns() < until)
        ;
    turn_to(2);
    turn_wait(3);
    return unused;
}

static void check_other_thread(void) {
    pthread_t th;
    clockid_t clock;
    if (pthread_create(&th, NULL, burns_when_told, NULL) != 0 ||
            pthread_getcpuclockid(th, &clock) != 0) {
        printf("FAIL pthread_create or pthread_getcpuclockid\n");
        exit(1);
    }
    struct sigevent sev;
    memset(&sev, 0, sizeof(sev));
    sev.sigev_notify = SIGEV_SIGNAL;
    sev.sigev_signo = SIG;
    timer_t timer;
    int made = timer_create(clock, &sev, &timer) == 0;
    expect("a timer can be made on another thread's CPU clock", made);
    if (made) {
        expect("and armed", arm(timer, 50000000, 0) == 0);
        long long until = cpu_ns() + 100000000, interval;
        while (cpu_ns() < until)
            ;
        expect("this thread's CPU time does not count",
               !sig_pending() && left_ns(timer, &interval) > 40000000);
    }
    turn_to(1);
    turn_wait(2);
    struct timespec nap = {0, 100000000};
    nanosleep(&nap, NULL);
    if (made) {
        expect("that thread's does", sig_pending());
        struct itimerspec at;
        memset(&at, 0, sizeof(at));
        clock_gettime(clock, &at.it_value);
        at.it_value.tv_sec += 5;
        long long interval;
        expect("an absolute time is one on that clock",
               timer_settime(timer, TIMER_ABSTIME, &at, NULL) == 0 &&
                       left_ns(timer, &interval) > 4500000000LL &&
                       left_ns(timer, &interval) <= 5000000000LL);
    }
    turn_to(3);
    pthread_join(th, NULL);
    if (made)
        timer_delete(timer);
    drain();
    expect("none can be made on the clock of a thread that has ended",
           timer_create(clock, &sev, &timer) != 0 && errno == EINVAL);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    setvbuf(stdout, NULL, _IONBF, 0);
    alarm(test_watchdog_secs(60));

    sigset_t block;
    sigemptyset(&block);
    sigaddset(&block, SIG);
    sigprocmask(SIG_BLOCK, &block, NULL);

    struct sigevent sev;
    memset(&sev, 0, sizeof(sev));
    sev.sigev_notify = SIGEV_SIGNAL;
    sev.sigev_signo = SIG;
    timer_t timer;
    if (timer_create(CLOCK_THREAD_CPUTIME_ID, &sev, &timer) != 0) {
        printf("FAIL timer_create(CLOCK_THREAD_CPUTIME_ID): %s\n", strerror(errno));
        return 1;
    }

    unsigned seed = (unsigned) (getpid() ^ clock_ns(CLOCK_MONOTONIC));
    srand(seed);
    test_logf("seed %u\n", seed);

    int early = 0;
    long long earliest = ARM_NS, cpu_after = 0, wall_after = 0;
    for (int round = 0; round < ROUNDS; round++) {
        drain();
        long long pre = cpu_ns() + PRE_MIN_NS + rand() % PRE_SPAN_NS;
        while (cpu_ns() < pre)
            ;

        struct itimerspec its;
        memset(&its, 0, sizeof(its));
        its.it_value.tv_nsec = ARM_NS;
        long long w0 = clock_ns(CLOCK_MONOTONIC);
        long long t0 = cpu_ns();
        if (timer_settime(timer, 0, &its, NULL) != 0) {
            printf("FAIL timer_settime: %s\n", strerror(errno));
            return 1;
        }
        long long t1 = cpu_ns();

        long long seen = -1, burst_from = t1;
        for (;;) {
            int pending = sig_pending();
            long long c = cpu_ns();
            if (pending) {
                seen = c;
                break;
            }
            if (c - t1 > ARM_NS + LATE_NS)
                break;
            if (c - burst_from >= BURST_NS) {
                struct timespec nap = {0, NAP_NS};
                nanosleep(&nap, NULL);
                burst_from = cpu_ns();
            }
        }
        cpu_after += (seen >= 0 ? seen : cpu_ns()) - t0;
        wall_after += clock_ns(CLOCK_MONOTONIC) - w0;

        if (seen < 0) {
            printf("FAIL round %d: armed for %.1fms of CPU, and not fired after %.1fms\n",
                   round, ARM_NS / 1e6, (cpu_ns() - t1) / 1e6);
            failures_total++;
            memset(&its, 0, sizeof(its));
            timer_settime(timer, 0, &its, NULL);
            continue;
        }
        long long used = seen - t0;
        if (used < ARM_NS) {
            printf("FAIL round %d: armed for %.1fms of CPU, fired with at most %.3fms "
                   "used (armed at %.3fms of CPU)\n",
                   round, ARM_NS / 1e6, used / 1e6, t0 / 1e6);
            failures_total++;
            early++;
            if (used < earliest)
                earliest = used;
        } else {
            test_logf("round %2d: armed at %9.3fms of CPU, seen fired %.3fms after\n",
                      round, t0 / 1e6, used / 1e6);
        }
    }
    timer_delete(timer);
    drain();
    check_new_threads();
    check_ended_thread();
    check_other_thread();

    /* What makes an early expiry visible at all: see the top. */
    test_logf("after the armings: %.1fms of CPU in %.1fms\n", cpu_after / 1e6,
              wall_after / 1e6);
    if (early != 0)
        printf("%d of %d rounds fired early, the earliest with %.3fms of %.1fms used\n",
               early, ROUNDS, earliest / 1e6, ARM_NS / 1e6);
    return finish_suite("timer_thread_cpu_early");
}
