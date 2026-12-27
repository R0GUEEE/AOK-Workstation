// A set-id program does not get its rights when the process that execs it shares
// its working directory (CLONE_FS) with another process, which could move it about
// after it had them: Linux's LSM_UNSAFE_SHARE. AOK gave them. Measured on Linux
// 6.18. Needs root, to make the programs.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "test_common.h"

#define OTHER 77
#define ME 1000
#define RIGHTS 11
#define NONE 12
static char dir[64], by_uid[96], by_gid[96];
static const char *what_to_run;
static int gate[2];
static char stack[2][65536] __attribute__((aligned(16)));

static void check(int got, int want, const char *what) {
    if (got != want) {
        failures_total++;
        printf("FAIL: %s: %d, not %d\n", what, got, want);
    }
}
static int copy_self(const char *to, uid_t uid, gid_t gid, mode_t mode) {
    static char b[65536];
    int in = open("/proc/self/exe", O_RDONLY), out = open(to, O_CREAT | O_WRONLY | O_EXCL, 0700);
    ssize_t n;
    while ((n = read(in, b, sizeof(b))) > 0)
        if (write(out, b, n) != n)
            return -1;
    close(in);
    close(out);
    return chown(to, uid, gid) != 0 ? -1 : chmod(to, mode);
}
static void become_user(void) {
    if (setresgid(ME, ME, ME) != 0 || setresuid(ME, ME, ME) != 0)
        _exit(90);
}
static int run_it(void *arg) {
    (void) arg;
    execl(what_to_run, "exec_shared_fs", "ids", (char *) NULL);
    _exit(91);
}
static int wait_for_gate(void *arg) {
    char c;
    (void) arg;
    (void) !read(gate[0], &c, 1);
    _exit(0);
}
static int nothing(void *arg) {
    (void) arg;
    _exit(0);
}
static void *sleeper(void *arg) {
    pause();
    return arg;
}
static int status_of(pid_t pid) {
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        ;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1000 + status;
}
static pid_t sharing(int (*fn)(void *), int n, int flags) {
    return clone(fn, stack[n] + sizeof(stack[n]), flags | SIGCHLD, NULL);
}

enum how { ALONE, CHILD_SHARES, PARENT_SHARES, SHARER_GONE, UNSHARED, THREAD, FORKED };
static int run(enum how how) {
    fflush(stdout);
    if (pipe(gate) != 0)
        return -1;
    pid_t pid = fork();
    if (pid == 0) {
        become_user();
        pid_t other;
        pthread_t t;
        switch (how) {
            case CHILD_SHARES:  // the program is run by one that shares its parent's
                _exit(status_of(sharing(run_it, 0, CLONE_FS)));
            case PARENT_SHARES: // and by one whose child shares its own
                close(gate[1]);
                if (sharing(wait_for_gate, 0, CLONE_FS) < 0)
                    _exit(92);
                break;
            case SHARER_GONE:
                other = sharing(nothing, 0, CLONE_FS);
                status_of(other);
                break;
            case UNSHARED:
                close(gate[1]);
                if (sharing(wait_for_gate, 0, CLONE_FS) < 0 || unshare(CLONE_FS) != 0)
                    _exit(93);
                break;
            case THREAD:        // its own threads do not count
                if (pthread_create(&t, NULL, sleeper, NULL) != 0)
                    _exit(94);
                break;
            case FORKED:
                _exit(status_of(sharing(run_it, 0, 0)));
            default:
                break;
        }
        run_it(NULL);
    }
    close(gate[0]);
    int got = status_of(pid);
    close(gate[1]);
    return got;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "ids") == 0)
        return geteuid() == OTHER || getegid() == OTHER ? RIGHTS : geteuid() == ME && getegid() == ME ? NONE : 13;
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    if (geteuid() != 0) {
        printf("exec_shared_fs: SKIP: needs root\n");
        return 77;
    }
    strcpy(dir, "/tmp/exec_shared_fs.XXXXXX");
    if (mkdtemp(dir) == NULL || chmod(dir, 0755) != 0)
        return 1;
    snprintf(by_uid, sizeof(by_uid), "%s/uid", dir);
    snprintf(by_gid, sizeof(by_gid), "%s/gid", dir);
    if (copy_self(by_uid, OTHER, 0, 04755) != 0 || copy_self(by_gid, 0, OTHER, 02755) != 0) {
        printf("exec_shared_fs: cannot make the programs: %s\n", strerror(errno));
        return 1;
    }
    const struct {
        enum how how;
        int want;
        const char *what;
    } rows[] = {
        {ALONE, RIGHTS, "alone"},
        {CHILD_SHARES, NONE, "sharing with its parent"},
        {PARENT_SHARES, NONE, "sharing with its child"},
        {SHARER_GONE, RIGHTS, "the other is gone"},
        {UNSHARED, RIGHTS, "shared no longer"},
        {THREAD, RIGHTS, "sharing with its own thread"},
        {FORKED, RIGHTS, "forked"},
    };
    for (unsigned i = 0; i < sizeof(rows) / sizeof(*rows); i++) {
        what_to_run = by_uid;
        check(run(rows[i].how), rows[i].want, rows[i].what);
        what_to_run = by_gid;
        check(run(rows[i].how), rows[i].want, rows[i].what);
    }
    unlink(by_uid);
    unlink(by_gid);
    rmdir(dir);
    return finish_suite("exec_shared_fs");
}
