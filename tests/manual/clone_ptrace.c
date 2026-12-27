// clone(2) with CLONE_PTRACE: the child is traced by whoever traces the caller,
// though the tracer asked for none of its forks. The tracer gets the child's first
// stop and no event. AOK refused the flag. Measured on Linux 6.18.
#define _GNU_SOURCE
#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include "test_common.h"

static void check(int ok, const char *what, long got) {
    if (!ok) {
        failures_total++;
        printf("FAIL: %s: %#lx (%s)\n", what, got, strerror(errno));
    }
}
static pid_t clone_flags(unsigned long flags) {
    return (pid_t) syscall(SYS_clone, flags | SIGCHLD, 0, 0, 0, 0);
}

// What a tracer sees of a child that makes one of its own with `flags`.
static void run(unsigned long flags, int follow) {
    pid_t pid = fork();
    if (pid == 0) {
        ptrace(PTRACE_TRACEME, 0, NULL, NULL);
        raise(SIGSTOP);
        pid_t child = clone_flags(flags);
        if (child == 0)
            _exit(7);
        int status = -1;
        while (waitpid(child, &status, 0) < 0 && errno == EINTR)
            ;
        _exit(child > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 99);
    }
    int status, others = 0, stops = 0, events = 0, ended = 0, last = -1;
    waitpid(pid, &status, 0);
    if (follow)
        ptrace(PTRACE_SETOPTIONS, pid, NULL, (void *) (long) PTRACE_O_TRACEFORK);
    ptrace(PTRACE_CONT, pid, NULL, NULL);
    pid_t got;
    while ((got = waitpid(-1, &status, __WALL)) > 0) {
        if (WIFSTOPPED(status)) {
            events += (status >> 16) != 0;
            if (got != pid) {
                stops += WSTOPSIG(status) == SIGSTOP;
                others = 1;
            }
            int sig = WSTOPSIG(status);
            ptrace(PTRACE_CONT, got, NULL, (void *) (long) (sig == SIGSTOP || sig == SIGTRAP ? 0 : sig));
        } else if (got == pid) {
            last = status;
        } else {
            ended = WIFEXITED(status) && WEXITSTATUS(status) == 7;
        }
    }
    int traced = (flags & CLONE_PTRACE) || (follow && !(flags & CLONE_UNTRACED));
    check(others == traced, "the child is traced", others);
    check(stops == traced && ended == traced, "one stop, and its end", stops);
    check(events == (follow && !(flags & CLONE_UNTRACED)), "events", events);
    check(WIFEXITED(last) && WEXITSTATUS(last) == 7, "its parent waited for it", last);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    run(CLONE_PTRACE, 0);
    run(0, 0);
    run(CLONE_PTRACE, 1);
    run(CLONE_UNTRACED, 1);
    run(CLONE_PTRACE | CLONE_UNTRACED, 1);
    // By nobody traced, it asks for nothing.
    pid_t pid = clone_flags(CLONE_PTRACE);
    if (pid == 0)
        _exit(3);
    int status = -1;
    check(pid > 0 && waitpid(pid, &status, 0) == pid && WEXITSTATUS(status) == 3, "untraced", pid);
    return finish_suite("clone_ptrace");
}
