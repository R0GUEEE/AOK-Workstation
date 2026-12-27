// Which process groups are orphaned, and who hears of what. A background read is
// EIO, and not a stop, when the only member with a parent outside the group has
// ended; a process whose main thread has ended is a way back still; kill(-1) from
// any thread leaves its own process out; and a stop's SIGCHLD says how much CPU the
// child has used. AOK was wrong in each. Measured on Linux 6.18.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "test_common.h"

static void check(int ok, const char *what, long got) {
    if (!ok) {
        failures_total++;
        printf("FAIL: %s: %ld\n", what, got);
    }
}
static void nap(int ms) {
    struct timespec t = {ms / 1000, ms % 1000 * 1000000};
    while (nanosleep(&t, &t) != 0 && errno == EINTR)
        ;
}
static void *sleeper(void *arg) {
    nap(20000);
    return arg;
}
static void only_a_thread_stays(void) {
    pthread_t t;
    pthread_create(&t, NULL, sleeper, NULL);
    syscall(SYS_exit, 0);
}
static char state_of(pid_t pid) {
    char name[64], b[600] = "";
    snprintf(name, sizeof(name), "/proc/%d/stat", (int) pid);
    int fd = open(name, O_RDONLY);
    if (fd < 0)
        return '-';
    ssize_t n = read(fd, b, sizeof(b) - 1);
    close(fd);
    char *paren = n > 0 ? strrchr(b, ')') : NULL;
    return paren != NULL ? paren[2] : '?';
}
static char wait_state(pid_t pid, char want) {
    char s = 0;
    for (int i = 0; i < 300 && (s = state_of(pid)) != want; i++)
        nap(10);
    return s;
}

// A reader in a background group; `way_back` is what becomes of its parent there,
// whose own parent is the session's leader.
enum way_back { ENDED, THREAD_LEFT, THERE };
struct news {
    pid_t reader;
    int err;
};
static int read_in_background(enum way_back way_back) {
    int master = posix_openpt(O_RDWR | O_NOCTTY), out[2], go[2];
    char name[64];
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0 || ptsname(master) == NULL)
        return -1;
    strcpy(name, ptsname(master));
    if (pipe(out) != 0 || pipe(go) != 0)
        return -1;
    fflush(stdout);
    pid_t session = fork();
    if (session == 0) {
        setsid();
        int tty = open(name, O_RDWR);
        ioctl(tty, TIOCSCTTY, 0);
        pid_t member = fork();
        if (member == 0) {
            setpgid(0, 0);
            pid_t reader = fork();
            if (reader == 0) {
                char c;
                (void) !read(go[0], &c, 1);
                struct news n = {getpid(), read(tty, &c, 1) < 0 ? errno : 0};
                (void) !write(out[1], &n, sizeof(n));
                _exit(0);
            }
            struct news n = {reader, 0};
            (void) !write(out[1], &n, sizeof(n));
            if (way_back == THREAD_LEFT)
                only_a_thread_stays();
            if (way_back == THERE)
                nap(20000);
            _exit(0);
        }
        nap(20000);
        _exit(0);
    }
    struct news n = {0, 0};
    (void) !read(out[0], &n, sizeof(n));
    pid_t reader = n.reader;
    nap(200);               // until its parent is what it is to be
    (void) !write(go[1], "g", 1);
    int result = -2;
    fcntl(out[0], F_SETFL, O_NONBLOCK);
    for (int i = 0; i < 300 && result == -2; i++) {
        if (read(out[0], &n, sizeof(n)) == sizeof(n))
            result = n.err;
        else if (state_of(reader) == 'T')
            result = 0;     // stopped
        else
            nap(10);
    }
    kill(reader, SIGKILL);
    kill(session, SIGKILL);
    waitpid(session, NULL, 0);
    close(master);
    close(out[0]), close(out[1]), close(go[0]), close(go[1]);
    return result;
}

// A stopped process whose parent goes, in the group of one that is a thread only,
// or is a zombie. Its state afterwards: hung up, or stopped still.
static char stopped_after(int thread_left) {
    int out[2];
    if (pipe(out) != 0)
        return '!';
    fflush(stdout);
    pid_t session = fork();
    if (session == 0) {
        setsid();
        pid_t member = fork();
        if (member == 0) {
            setpgid(0, 0);
            if (thread_left)
                only_a_thread_stays();
            _exit(0);
        }
        setpgid(member, member);
        nap(100);
        int in[2];
        (void) !pipe(in);
        pid_t parent = fork();
        if (parent == 0) {
            setpgid(0, 0);
            pid_t job = fork();
            if (job == 0) {
                setpgid(0, member);
                raise(SIGSTOP);
                _exit(0);
            }
            wait_state(job, 'T');
            (void) !write(in[1], &job, sizeof(job));
            _exit(0);
        }
        pid_t job;
        (void) !read(in[0], &job, sizeof(job));
        waitpid(parent, NULL, 0);
        nap(200);
        char s = state_of(job);
        (void) !write(out[1], &s, 1);
        kill(job, SIGKILL);
        kill(member, SIGKILL);
        _exit(0);
    }
    char s = '!';
    (void) !read(out[0], &s, 1);
    waitpid(session, NULL, 0);
    close(out[0]), close(out[1]);
    return s;
}

static volatile sig_atomic_t hits;
static siginfo_t last;
static void on_signal(int sig, siginfo_t *info, void *ctx) {
    (void) sig, (void) ctx;
    hits++;
    last = *info;
}
static void *kill_all(void *arg) {
    kill(-1, SIGUSR1);
    return arg;
}
static void burn(long ms) {
    struct timespec a, b;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &a);
    do
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &b);
    while ((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000 < ms);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(90));
    if (access("/dev/pts/ptmx", F_OK) != 0) {
        mkdir("/dev/pts", 0755);
        mount("devpts", "/dev/pts", "devpts", 0, NULL);
    }
    int r = read_in_background(ENDED);
    if (r == -1) {
        printf("orphaned_pgrp: no terminal here, its reads left out\n");
    } else {
        check(r == EIO, "a read when the way back has ended", r);
        r = read_in_background(THREAD_LEFT);
        check(r == 0, "a read when a thread of the way back is left", r);
        r = read_in_background(THERE);
        check(r == 0, "a read when the way back is there", r);
    }
    char s = stopped_after(0);
    check(s == '-' || s == 'Z', "a job nobody can resume is hung up", s);
    s = stopped_after(1);
    check(s == 'T', "a job a thread can still resume is left stopped", s);

    struct sigaction sa = {.sa_sigaction = on_signal, .sa_flags = SA_SIGINFO | SA_RESTART};
    if (geteuid() == 0) {   // as somebody with no other processes
        pid_t pid = fork();
        if (pid == 0) {
            sigaction(SIGUSR1, &sa, NULL);
            if (setresgid(42429, 42429, 42429) != 0 || setresuid(42429, 42429, 42429) != 0)
                _exit(9);
            pthread_t t;
            pthread_create(&t, NULL, kill_all, NULL);
            pthread_join(t, NULL);
            nap(50);
            _exit(hits);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        check(status == 0, "kill(-1) from a thread, its own process", status);
    }

    sigaction(SIGCHLD, &sa, NULL);
    pid_t pid = fork();
    if (pid == 0) {
        burn(400);
        raise(SIGSTOP);
        burn(200);
        _exit(0);
    }
    waitpid(pid, NULL, WUNTRACED);
    for (int i = 0; i < 100 && hits == 0; i++)
        nap(10);
    // (Linux counts by the tick, and a busy one may count half.)
    long used = (long) (last.si_utime + last.si_stime);
    check(last.si_code == CLD_STOPPED && used >= 10 && used <= 200, "the stop says what was used", used);
    hits = 0;
    kill(pid, SIGCONT);
    waitpid(pid, NULL, 0);
    for (int i = 0; i < 100 && last.si_code != CLD_EXITED; i++)
        nap(10);
    check((long) (last.si_utime + last.si_stime) >= used, "and the end no less", (long) (last.si_utime + last.si_stime));
    return finish_suite("orphaned_pgrp");
}
