// clone3(CLONE_INTO_CGROUP): Linux uses bit 33 (0x200000000). A cgroupfd
// naming a cgroup2 directory places the child directly in that cgroup,
// subject to delegation and pids.max on the target. Linux 6.18 semantics.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef CLONE_INTO_CGROUP
#define CLONE_INTO_CGROUP (1ULL << 33)
#endif
struct clone_args_local {
    uint64_t flags, pidfd, child_tid, parent_tid, exit_signal, stack, stack_size, tls, set_tid, set_tid_size, cgroup;
};

static int failures;
#define check(cond, fmt, ...) do { \
    if (!(cond)) { failures++; fprintf(stderr, "FAIL: " fmt "\n", ##__VA_ARGS__); } \
} while (0)

static char *slurp(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    static char buf[2048];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n < 0) return NULL;
    buf[n] = '\0';
    return buf;
}
static void write_str(const char *path, const char *s) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) { perror(path); exit(1); }
    if (write(fd, s, strlen(s)) < 0) { perror("write"); exit(1); }
    close(fd);
}

static pid_t clone_into(int cgroupfd, uint64_t flags) {
    static char stack[65536];
    struct clone_args_local args = {
        .flags = flags | CLONE_INTO_CGROUP,
        .exit_signal = SIGCHLD,
        .stack = (uint64_t) (stack + sizeof(stack)),
        .cgroup = (uint64_t) cgroupfd,
    };
    return (pid_t) syscall(SYS_clone3, &args, sizeof(args));
}

int main(void) {
    if (geteuid() != 0) { printf("cgroup_into_cgroup: SKIP (needs root)\n"); return 0; }
    char mnt[128], cg[256], procs[256], ctl[256];
    snprintf(mnt, sizeof(mnt), "/tmp/cginto.%d", getpid());
    if (mkdir(mnt, 0755) < 0 || mount("cgroup2", mnt, "cgroup2", 0, NULL) < 0) {
        printf("cgroup_into_cgroup: SKIP (cannot mount cgroup2: %s)\n", strerror(errno));
        return 0;
    }
    snprintf(cg, sizeof(cg), "%s/inner", mnt);
    check(mkdir(cg, 0755) == 0, "create cgroup inner");
    snprintf(ctl, sizeof(ctl), "%s/cgroup.subtree_control", mnt);
    write_str(ctl, "+pids");
    snprintf(ctl, sizeof(ctl), "%s/cgroup.subtree_control", cg);
    write_str(ctl, "+pids");
    snprintf(procs, sizeof(procs), "%s/cgroup.procs", mnt);
    write_str(procs, "0");

    int cfd = open(cg, O_RDONLY | O_DIRECTORY);
    check(cfd >= 0, "open cgroupfd for inner");
    if (cfd >= 0) {
        pid_t child = clone_into(cfd, 0);
        check(child > 0, "clone3(CLONE_INTO_CGROUP) succeeded: %s", strerror(errno));
        if (child > 0) {
            char path[128], line[256] = "";
            snprintf(path, sizeof(path), "/proc/%d/cgroup", child);
            char *p = slurp(path);
            if (p != NULL) snprintf(line, sizeof(line), "%s", p);
            check(strstr(line, "/inner\n") != NULL, "child is in inner: %s", line);
            kill(child, SIGKILL);
            waitpid(child, NULL, 0);
        }
        struct clone_args_local bad = {.flags = CLONE_INTO_CGROUP, .cgroup = 99999};
        check(syscall(SYS_clone3, &bad, sizeof(bad)) < 0 && errno == EBADF,
                "bad cgroupfd -> EBADF");
        // cgroup is ignored when CLONE_INTO_CGROUP is not set.
        struct clone_args_local ignored = {.flags = 0, .exit_signal = SIGCHLD,
            .cgroup = 99999};
        pid_t plain = (pid_t) syscall(SYS_clone3, &ignored, sizeof(ignored));
        check(plain >= 0, "cgroup ignored when flag is clear: %s", strerror(errno));
        if (plain > 0) waitpid(plain, NULL, 0);
        close(cfd);
    }
    umount(mnt);
    rmdir(cg);
    rmdir(mnt);
    printf(failures ? "cgroup_into_cgroup: FAIL failures=%d\n" : "cgroup_into_cgroup: all checks passed\n", failures);
    return failures != 0;
}
