// Calls that took two of the kernel's locks in opposite orders, run at once.
//
// Each pair here could stop for good, and the first two took every process
// with them: found by recording the order locks are taken in over the whole
// suite (tools/lock-order.py), so what is tested is the pairs, not a report.
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "test_common.h"

#define SCALE ((int) test_watchdog_secs(1))

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void run(const char *what, void (*fn)(void)) {
    pid_t pid = fork();
    if (pid == 0) {
        fn();
        _exit(0);
    }
    int status = -1;
    for (double end = now() + 20 * SCALE; now() < end; usleep(5000)) {
        int s;
        if (waitpid(pid, &s, WNOHANG) == pid) {
            status = s;
            break;
        }
    }
    if (status == -1) {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
    if (status != 0)
        failf(what, (uint64_t) status, 0, 0, 0, 0, 0);
    test_logf("  %-60s %s\n", what, status == 0 ? "ok" : "FAIL");
}

static volatile int stop;
static int sem, msg;

union semun {
    int val;
    struct semid_ds *buf;
    unsigned short *array;
};

static void *ipc_asker(void *arg) {
    (void) arg;
    unsigned short vals[4] = {1, 2, 3, 4};
    struct semid_ds sds;
    struct msqid_ds mds;
    while (!stop) {
        semctl(sem, 0, IPC_STAT, (union semun) {.buf = &sds});
        semctl(sem, 0, SETALL, (union semun) {.array = vals});
        semctl(sem, 0, GETALL, (union semun) {.array = vals});
        semctl(sem, 0, IPC_SET, (union semun) {.buf = &sds});
        msgctl(msg, IPC_STAT, &mds);
        msgctl(msg, IPC_SET, &mds);
    }
    return NULL;
}

// The IPC lock and the address space, which a fork copies attachments under.
static void ipc_and_fork(void) {
    sem = semget(IPC_PRIVATE, 4, 0600);
    msg = msgget(IPC_PRIVATE, 0600);
    if (sem < 0 || msg < 0)
        _exit(1);
    pthread_t t[2];
    for (int i = 0; i < 2; i++)
        pthread_create(&t[i], NULL, ipc_asker, NULL);
    for (double end = now() + 1.5; now() < end;) {
        pid_t child = fork();
        if (child == 0)
            _exit(0);
        waitpid(child, NULL, 0);
    }
    stop = 1;
    for (int i = 0; i < 2; i++)
        pthread_join(t[i], NULL);
    semctl(sem, 0, IPC_RMID);
    msgctl(msg, IPC_RMID, NULL);
}

// A poll's lock and the process table's: the poll asks a pidfd, the exit wakes
// whoever polls the other end of its terminal.
static int poll_fds[2];
static void *poller(void *arg) {
    (void) arg;
    struct pollfd p[2] = {{.fd = poll_fds[0], .events = POLLPRI}, {.fd = poll_fds[1], .events = POLLIN}};
    while (!stop)
        poll(p, 2, 0);
    return NULL;
}
static void poll_and_exit(void) {
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    char path[64];
    if (m < 0 || grantpt(m) < 0 || unlockpt(m) < 0 || ptsname_r(m, path, sizeof(path)) != 0)
        _exit(1);
    pid_t sleeper = fork();
    if (sleeper == 0) {
        pause();
        _exit(0);
    }
    poll_fds[0] = m;
    poll_fds[1] = (int) syscall(SYS_pidfd_open, sleeper, 0);
    pthread_t t[2];
    for (int i = 0; i < 2; i++)
        pthread_create(&t[i], NULL, poller, NULL);
    for (double end = now() + 1.5; now() < end;) {
        pid_t child = fork();
        if (child == 0) {
            close(m);
            setsid();
            int s = open(path, O_RDWR);
            ioctl(s, TIOCSCTTY, 0);
            _exit(0);
        }
        waitpid(child, NULL, 0);
    }
    stop = 1;
    for (int i = 0; i < 2; i++)
        pthread_join(t[i], NULL);
    kill(sleeper, SIGKILL);
    waitpid(sleeper, NULL, 0);
}

// A process whose descriptors are closing, asked what one of them is.
static volatile pid_t asked;
static void *comparer(void *arg) {
    (void) arg;
#ifdef SYS_kcmp
    while (!stop) {
        pid_t pid = asked;
        if (pid != 0)
            syscall(SYS_kcmp, getpid(), pid, 0, 0, 0);
    }
#endif
    return NULL;
}
static void compare_and_exit(void) {
    pthread_t t[2];
    for (int i = 0; i < 2; i++)
        pthread_create(&t[i], NULL, comparer, NULL);
    int fds[16];
    for (int i = 0; i < 16; i++)
        fds[i] = (int) syscall(SYS_pidfd_open, getpid(), 0);
    for (double end = now() + 1.5; now() < end;) {
        pid_t child = fork();
        if (child == 0)
            _exit(fds[0] < 0);
        asked = child;
        waitpid(child, NULL, 0);
    }
    stop = 1;
    for (int i = 0; i < 2; i++)
        pthread_join(t[i], NULL);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(120));
    signal(SIGHUP, SIG_IGN);
    run("semctl and msgctl while the process forks", ipc_and_fork);
    run("polling a terminal and a pidfd while sessions end", poll_and_exit);
    run("kcmp of processes that are exiting", compare_and_exit);
    return finish_suite("lock_inversions");
}
