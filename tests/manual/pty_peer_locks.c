// The two ends of a pseudo-terminal used at once, and a master closed under a
// program that is using the other end.
//
// AOK keeps a lock for each end. Echo takes the slave's and then the master's;
// TIOCSWINSZ, tcgetattr and tcgetpgrp on the master took them the other way
// round, so a terminal program that types in one thread and resizes in another
// could stop for good, and take everything that touched either end with it. The
// last close of a master told its session of it with the terminal table locked,
// which an exiting process locks second, not first: that stopped the whole
// machine. A writer asleep on a full master slept on in memory the close had
// freed. And a new window size told nobody when the process table was busy.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "test_common.h"

#define SCALE ((int) test_watchdog_secs(1))

static void ck(const char *what, int ok, long got) {
    if (!ok)
        failf(what, (uint64_t) got, 0, 0, 0, 0, 0);
    test_logf("  %-60s %s\n", what, ok ? "ok" : "FAIL");
}

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int open_master(char *path, size_t size) {
    int m = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (m < 0 || grantpt(m) < 0 || unlockpt(m) < 0 || ptsname_r(m, path, size) != 0) {
        test_logf("  no pseudo-terminal: %s\n", strerror(errno));
        exit(1);
    }
    return m;
}

static int wait_for(pid_t pid, double secs) {
    int status;
    for (double end = now() + secs; now() < end; usleep(5000))
        if (waitpid(pid, &status, WNOHANG) == pid)
            return status;
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    return -1;
}

// --- a master closed under a sleeping writer
static void closed_under_writer(void) {
    char path[64];
    int m = open_master(path, sizeof(path));
    int s = open(path, O_RDWR | O_NOCTTY);
    struct termios t;
    tcgetattr(s, &t);
    cfmakeraw(&t);
    tcsetattr(s, TCSANOW, &t);
    int ready[2];
    if (pipe(ready) != 0)
        exit(1);
    pid_t pid = fork();
    if (pid == 0) {
        close(m);
        char buf[4096];
        memset(buf, 'x', sizeof(buf));
        write(ready[1], "r", 1);
        for (int i = 0; i < 1000; i++) {
            ssize_t n = write(s, buf, sizeof(buf));
            if (n < 0)
                _exit(errno == EIO ? 42 : errno);
        }
        _exit(1);
    }
    close(s);
    char c;
    read(ready[0], &c, 1);
    close(ready[0]);
    close(ready[1]);
    usleep(300000);  // full, and the writer asleep
    close(m);
    int status = wait_for(pid, 10 * SCALE);
    ck("a writer asleep on a full master is told it closed",
       status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 42, status);
}

// --- TIOCSCTTY through the master takes the slave
static void ctty_through_master(void) {
    char path[64];
    int m = open_master(path, sizeof(path));
    pid_t pid = fork();
    if (pid == 0) {
        int s = open(path, O_RDWR | O_NOCTTY);
        setsid();
        if (s < 0 || ioctl(m, TIOCSCTTY, 0) != 0)
            _exit(1);
        _exit(tcgetsid(s) == getpid() ? 0 : 2);
    }
    int status = wait_for(pid, 10);
    ck("TIOCSCTTY through the master takes the slave", status == 0, status);
    close(m);
}

// --- both ends at once
static int both_m, both_s;
static volatile int stop;

static void *typist(void *arg) {
    (void) arg;
    while (!stop)
        write(both_m, "abc\n", 4);
    return NULL;
}
static void *resizer(void *arg) {
    (void) arg;
    struct winsize ws = {.ws_row = 24, .ws_col = 80};
    struct termios t;
    pid_t pgrp;
    int n;
    while (!stop) {
        ws.ws_col ^= 1;
        ioctl(both_m, TIOCSWINSZ, &ws);
        tcgetattr(both_m, &t);
        ioctl(both_m, TIOCGPGRP, &pgrp);
        ioctl(both_m, TIOCGSID, &pgrp);
        ioctl(both_m, FIONREAD, &n);
    }
    return NULL;
}
static void *drain(void *arg) {
    int fd = *(int *) arg;
    char buf[4096];
    while (!stop) {
        struct pollfd p = {.fd = fd, .events = POLLIN};
        if (poll(&p, 1, 50) > 0 && read(fd, buf, sizeof(buf)) < 0)
            break;
    }
    return NULL;
}
static void both_ends(void) {
    pid_t pid = fork();
    if (pid == 0) {
        char path[64];
        both_m = open_master(path, sizeof(path));
        both_s = open(path, O_RDWR | O_NOCTTY);
        fcntl(both_m, F_SETFL, O_NONBLOCK);
        fcntl(both_s, F_SETFL, O_NONBLOCK);
        pthread_t t[6];
        pthread_create(&t[0], NULL, typist, NULL);
        pthread_create(&t[1], NULL, resizer, NULL);
        pthread_create(&t[2], NULL, drain, &both_m);
        pthread_create(&t[3], NULL, drain, &both_s);
        pthread_create(&t[4], NULL, typist, NULL);
        pthread_create(&t[5], NULL, resizer, NULL);
        usleep(1500000);
        stop = 1;
        for (int i = 0; i < 6; i++)
            pthread_join(t[i], NULL);
        _exit(0);
    }
    int status = wait_for(pid, 20 * SCALE);
    ck("typing and resizing the master from two threads", status == 0, status);
}

// --- tcgetpgrp in one thread, opens and forks in others
static char own_path[64];
static void *asker(void *arg) {
    int fd = *(int *) arg;
    while (!stop) {
        tcgetpgrp(fd);
        tcgetsid(fd);
    }
    return NULL;
}
static void *opener(void *arg) {
    (void) arg;
    while (!stop) {
        int fd = open(own_path, O_RDWR);
        if (fd >= 0)
            close(fd);
    }
    return NULL;
}
static void own_terminal(void) {
    int m = open_master(own_path, sizeof(own_path));
    pid_t pid = fork();
    if (pid == 0) {
        close(m);
        setsid();
        int s = open(own_path, O_RDWR);
        ioctl(s, TIOCSCTTY, 0);
        pthread_t t[4];
        for (int i = 0; i < 4; i++)
            pthread_create(&t[i], NULL, i & 1 ? opener : asker, &s);
        for (double end = now() + 1.5; now() < end;) {
            pid_t child = fork();
            if (child == 0)
                _exit(0);
            waitpid(child, NULL, 0);
        }
        stop = 1;
        for (int i = 0; i < 4; i++)
            pthread_join(t[i], NULL);
        _exit(0);
    }
    int status = wait_for(pid, 20 * SCALE);
    ck("asking who has the terminal while it is opened", status == 0, status);
    close(m);
}

// --- masters closed while sessions end
static void close_and_exit(int rounds) {
    char path[64];
    for (int i = 0; i < rounds; i++) {
        int m = open_master(path, sizeof(path));
        pid_t pid = fork();
        if (pid == 0) {
            close(m);
            setsid();
            int s = open(path, O_RDWR);
            ioctl(s, TIOCSCTTY, 0);
            if (i & 1)
                usleep(i * 37 % 1000);
            _exit(0);
        }
        usleep(i * 53 % 1500);
        close(m);
        waitpid(pid, NULL, 0);
    }
}
static void closing(void) {
    pid_t pids[4];
    for (int i = 0; i < 4; i++) {
        pids[i] = fork();
        if (pids[i] == 0) {
            close_and_exit(100);
            _exit(0);
        }
    }
    int bad = 0;
    for (int i = 0; i < 4; i++)
        bad |= wait_for(pids[i], 40 * SCALE);
    ck("masters closed while their sessions end", bad == 0, bad);
}

// --- a new size reaches the program every time
static void winch(int sig) {
    (void) sig;
}
static void sizes(void) {
    char path[64];
    int m = open_master(path, sizeof(path));
    int up[2];
    if (pipe(up) != 0)
        exit(1);
    pid_t pid = fork();
    if (pid == 0) {
        close(m);
        setsid();
        int s = open(path, O_RDWR);
        ioctl(s, TIOCSCTTY, 0);
        sigset_t set, old;
        sigemptyset(&set);
        sigaddset(&set, SIGWINCH);
        sigprocmask(SIG_BLOCK, &set, &old);
        signal(SIGWINCH, winch);
        write(up[1], "r", 1);
        for (;;) {
            sigsuspend(&old);
            write(up[1], "w", 1);
        }
    }
    char c;
    read(up[0], &c, 1);
    // Something for the process table to be busy with.
    pid_t busy[3];
    for (int i = 0; i < 3; i++) {
        busy[i] = fork();
        if (busy[i] == 0)
            for (;;) {
                pid_t child = fork();
                if (child == 0)
                    _exit(0);
                waitpid(child, NULL, 0);
            }
    }
    int lost = 0;
    for (int i = 0; i < 300; i++) {
        struct winsize ws = {.ws_row = 24, .ws_col = 81 + i};
        ioctl(m, TIOCSWINSZ, &ws);
        struct pollfd p = {.fd = up[0], .events = POLLIN};
        if (poll(&p, 1, 1000 * SCALE) == 1)
            read(up[0], &c, 1);
        else if (++lost == 3)
            break;
    }
    for (int i = 0; i < 3; i++) {
        kill(busy[i], SIGKILL);
        waitpid(busy[i], NULL, 0);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    close(m);
    ck("every new size is told to the program", lost == 0, lost);
}

// --- a write says how much the other end had room for
static void short_writes(int to_master, int post) {
    char path[64], out[6000], in[8192];
    int m = open_master(path, sizeof(path));
    int s = open(path, O_RDWR | O_NOCTTY);
    struct termios t;
    tcgetattr(s, &t);
    cfmakeraw(&t);
    if (post)
        t.c_oflag |= OPOST | ONLCR;
    tcsetattr(s, TCSANOW, &t);
    int w = to_master ? s : m, r = to_master ? m : s;
    fcntl(w, F_SETFL, O_NONBLOCK);
    fcntl(r, F_SETFL, O_NONBLOCK);
    for (int i = 0; i < (int) sizeof(out); i++)
        out[i] = post && i % 7 == 3 ? '\n' : 'a' + i % 26;
    long claimed = 0, lines = 0, got = 0;
    int full = 0;
    for (int i = 0; i < 100 && !full; i++) {
        ssize_t n = write(w, out, sizeof(out));
        if (n < 0) {
            full = errno == EAGAIN;
            break;
        }
        claimed += n;
        for (int j = 0; post && j < n; j++)
            lines += out[j] == '\n';
    }
    for (int idle = 0; idle < 20;) {
        ssize_t n = read(r, in, sizeof(in));
        if (n > 0)
            got += n, idle = 0;
        else
            idle++, usleep(5000);
    }
    char what[96];
    snprintf(what, sizeof(what), "a full %s takes what it says%s", to_master ? "master" : "slave",
             post ? ", newlines counted once" : "");
    ck("a full terminal refuses more", full, claimed);
    ck(what, got == claimed + lines, claimed + lines - got);
    close(s);
    close(m);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(120));
    signal(SIGHUP, SIG_IGN);
    closed_under_writer();
    ctty_through_master();
    short_writes(0, 0);
    short_writes(1, 0);
    short_writes(1, 1);
    both_ends();
    own_terminal();
    closing();
    sizes();
    return finish_suite("pty_peer_locks");
}
