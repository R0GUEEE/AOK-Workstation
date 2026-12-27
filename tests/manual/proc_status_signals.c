// /proc/PID/status read while that process takes signals.
//
// The reader held the process's locks and wanted its signal table; a process
// taking a signal has the table and wanted the same locks, to note a stop or
// to write a handler's frame on a stack page a fork had left shared. `ps` or
// `top` beside a busy shell could stop both for good, and everything that then
// looked at either.
#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "test_common.h"

#define SCALE ((int) test_watchdog_secs(1))

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void handler(int sig) {
    (void) sig;
}

static void reader(pid_t pid) {
    char path[64], buf[4096];
    static const char *const files[] = {"status", "stat", "statm", "maps", "limits", "wchan"};
    for (unsigned i = 0;; i++) {
        snprintf(path, sizeof(path), "/proc/%d/%s", pid, files[i % 6 < 5 ? (i & 1 ? 0 : i % 6) : 5]);
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            read(fd, buf, sizeof(buf));
            close(fd);
        }
    }
}

// A process that is stopped and continued, or takes handled signals on a
// stack every fork leaves to be copied again.
static int round_of(int stops) {
    int up[2];
    if (pipe(up) != 0)
        exit(1);
    pid_t target = fork();
    if (target == 0) {
        struct sigaction sa = {.sa_handler = handler};
        sigaction(SIGUSR1, &sa, NULL);
        write(up[1], "r", 1);
        for (;;) {
            if (stops) {
                usleep(100);
                continue;
            }
            pid_t child = fork();
            if (child == 0)
                _exit(0);
            raise(SIGUSR1);
            while (waitpid(child, NULL, 0) < 0)
                ;
        }
    }
    char c;
    read(up[0], &c, 1);
    pid_t readers[3];
    for (int i = 0; i < 3; i++) {
        readers[i] = fork();
        if (readers[i] == 0)
            reader(target);
    }
    // A helper sends, so that one that stops for good leaves this process to
    // say so.
    pid_t sender = fork();
    if (sender == 0) {
        for (double end = now() + 2; now() < end;) {
            if (!stops) {
                kill(target, SIGUSR1);
                usleep(50);
                continue;
            }
            int fd, state = 0;
            char path[64], buf[512];
            snprintf(path, sizeof(path), "/proc/%d/stat", target);
            kill(target, SIGSTOP);
            for (double by = now() + 10; state != 'T' && now() < by;) {
                fd = open(path, O_RDONLY);
                ssize_t n = read(fd, buf, sizeof(buf) - 1);
                close(fd);
                buf[n > 0 ? n : 0] = '\0';
                char *p = strrchr(buf, ')');
                state = p != NULL ? p[2] : 0;
            }
            if (state != 'T')
                _exit(3);
            kill(target, SIGCONT);
        }
        _exit(0);
    }
    int status = -1;
    for (double end = now() + 25 * SCALE; now() < end; usleep(10000)) {
        int s;
        if (waitpid(sender, &s, WNOHANG) == sender) {
            status = s;
            break;
        }
    }
    if (status == -1) {
        kill(sender, SIGKILL);
        waitpid(sender, NULL, 0);
    }
    for (int i = 0; i < 3; i++) {
        kill(readers[i], SIGKILL);
        waitpid(readers[i], NULL, 0);
    }
    kill(target, SIGKILL);
    waitpid(target, NULL, 0);
    close(up[0]);
    close(up[1]);
    return status;
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(120));
    int status = round_of(1);
    if (status != 0)
        failf("a process stopped and continued while its status is read", (uint64_t) status, 0, 0, 0, 0, 0);
    status = round_of(0);
    if (status != 0)
        failf("a process taking signals while its status is read", (uint64_t) status, 0, 0, 0, 0, 0);
    return finish_suite("proc_status_signals");
}
