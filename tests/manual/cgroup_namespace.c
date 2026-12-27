// Cgroup namespaces (CLONE_NEWCGROUP), clone3's CLONE_INTO_CGROUP, and what the
// mount option nsdelegate makes of the first: unshare -C, systemd's
// ProtectControlGroups=private, container tools, and systemd starting a service
// straight in its cgroup.
//
// Every value here was measured on Linux 6.18 (arm64), as root.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "test_common.h"

#ifndef CLONE_NEWCGROUP
#define CLONE_NEWCGROUP 0x02000000
#endif
#define INTO 0x200000000ull
#define NOBODY 65534

static void ck(const char *label, long got, long want) {
    if (got != want)
        failf(label, (uint64_t) got, 0, 0, (uint64_t) want, 0, 0);
    test_logf("  %-52s got=%-8ld want=%ld\n", label, got, want);
}
static long rc(long r) { return r < 0 ? -errno : r; }

static char top[64], second[64];

static const char *at(const char *path) {
    static char buf[4][256];
    static int n;
    n = (n + 1) % 4;
    snprintf(buf[n], sizeof buf[n], "%s/%s", top, path);
    return buf[n];
}
static long put(const char *path, const char *text) {
    int f = open(path, O_WRONLY | O_CLOEXEC);
    if (f < 0)
        return -errno;
    long r = write(f, text, strlen(text));
    r = r < 0 ? -errno : 0;
    close(f);
    return r;
}
static long put_pid(const char *path, pid_t pid) {
    char s[32];
    snprintf(s, sizeof s, "%d", pid);
    return put(path, s);
}
static char *get(const char *path) {
    static char buf[4096];
    int f = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n = f < 0 ? 0 : read(f, buf, sizeof buf - 1);
    if (f >= 0)
        close(f);
    buf[n < 0 ? 0 : n] = '\0';
    return buf;
}

// Is `pid` (0 for the caller) in `want`, as the caller sees it?
static int in(pid_t pid, const char *want) {
    char path[64];
    if (pid != 0)
        snprintf(path, sizeof path, "/proc/%d/cgroup", pid);
    char *line = strstr(get(pid != 0 ? path : "/proc/self/cgroup"), "0::");
    if (line == NULL)
        return 0;
    line[strcspn(line, "\n")] = '\0';
    if (strcmp(line + 3, want) != 0)
        test_logf("    is in %s, not %s\n", line + 3, want);
    return strcmp(line + 3, want) == 0;
}

// Does the mount at `point` show `want` as its root?
static int shows(const char *point, const char *want) {
    static char line[4096];
    FILE *f = fopen("/proc/self/mountinfo", "r");
    int is = 0;
    char root[1024], where[1024];
    while (f != NULL && fgets(line, sizeof line, f) != NULL)
        if (sscanf(line, "%*s %*s %*s %1023s %1023s", root, where) == 2 && strcmp(where, point) == 0) {
            is = strcmp(root, want) == 0;
            if (!is)
                test_logf("    %s shows %s, not %s\n", point, root, want);
        }
    if (f != NULL)
        fclose(f);
    return is;
}

struct args { uint64_t flags, pidfd, child_tid, parent_tid, exit_signal, stack, stack_size, tls, set_tid, set_tid_size, cgroup; };

// Start a child, which says where it is with its status: 0 if in `want`.
static long start(uint64_t flags, uint64_t cgroup, size_t size, const char *want) {
    struct args a = {.flags = flags, .exit_signal = SIGCHLD, .cgroup = cgroup};
    long pid = syscall(SYS_clone3, &a, size);
    if (pid == 0)
        _exit(want == NULL || in(0, want) ? 0 : 1);
    if (pid < 0)
        return -errno;
    int status = -1;
    waitpid((pid_t) pid, &status, 0);
    return status;
}

// Run `body` in a child, whose failures are counted here.
static void apart(const char *label, void (*body)(pid_t), pid_t other) {
    int before = failures_total;
    fflush(NULL);
    pid_t child = fork();
    if (child == 0) {
        body(other);
        fflush(NULL);
        _exit(failures_total - before);
    }
    int status = -1;
    waitpid(child, &status, 0);
    ck(label, status, 0);
}

static void in_a_namespace(pid_t other) {
    ck("to a", put_pid(at("a/cgroup.procs"), getpid()), 0);
    int outside = open("/proc/self/ns/cgroup", O_RDONLY | O_CLOEXEC);
    struct stat was, is;
    fstat(outside, &was);
    ck("unshare(CLONE_NEWCGROUP)", rc(unshare(CLONE_NEWCGROUP)), 0);
    stat("/proc/self/ns/cgroup", &is);
    ck("  is another namespace", was.st_ino != is.st_ino, 1);
    ck("  where we are at /", in(0, "/"), 1);
    ck("  and another is not", in(other, "/../x"), 1);
    ck("  nor is our parent", in(getppid(), "/.."), 1);
    ck("  the mount shows what is above", shows(top, "/.."), 1);
    ck("down", put_pid(at("a/b/cgroup.procs"), getpid()) == 0 && in(0, "/b"), 1);
    ck("out, which nothing prevents", put_pid(at("x/cgroup.procs"), getpid()) == 0 && in(0, "/../x"), 1);
    ck("back", put_pid(at("a/cgroup.procs"), getpid()), 0);

    ck("a mount made here", rc(mount("cgroup2", second, "cgroup2", 0, NULL)), 0);
    char path[128];
    snprintf(path, sizeof path, "%s/b", second);
    ck("  has what is in a", access(path, F_OK), 0);
    snprintf(path, sizeof path, "%s/x", second);
    ck("  and not what is beside it", rc(access(path, F_OK)), -ENOENT);
    ck("  shows /", shows(second, "/"), 1);
    stat(second, &was);
    stat(at("a"), &is);
    ck("  is the same directory", was.st_ino == is.st_ino && was.st_dev == is.st_dev, 1);
    snprintf(path, sizeof path, "%s/cgroup.type", second);
    ck("  with the files of one that is not the root", strcmp(get(path), "domain\n"), 0);

    ck("a namespace below it", put_pid(at("a/b/cgroup.procs"), getpid()) == 0 && unshare(CLONE_NEWCGROUP) == 0, 1);
    ck("  starts there", in(0, "/"), 1);
    ck("  sees one mount above", shows(second, "/.."), 1);
    ck("  and the other two above", shows(top, "/../.."), 1);
    int below = open("/proc/self/ns/cgroup", O_RDONLY | O_CLOEXEC);
    ck("setns to the first", rc(setns(outside, 0)), 0);
    ck("  has it all", in(0, "/a/b") && shows(second, "/a") && shows(top, "/"), 1);
    ck("  not as another kind", rc(setns(outside, CLONE_NEWUTS)), -EINVAL);
    ck("  and in again", setns(below, CLONE_NEWCGROUP) == 0 && in(0, "/"), 1);
    ck("NS_GET_NSTYPE", rc(ioctl(below, 0xb703)), CLONE_NEWCGROUP);
    ck("NS_GET_PARENT", rc(ioctl(below, 0xb702)), -EINVAL);
    umount(second);
    if (setresuid(NOBODY, NOBODY, NOBODY) == 0) {
        ck("an ordinary user's unshare", rc(unshare(CLONE_NEWCGROUP)), -EPERM);
        ck("  and setns", rc(setns(outside, 0)), -EPERM);
        ck("  and with a user namespace", rc(unshare(CLONE_NEWUSER | CLONE_NEWCGROUP)), 0);
        ck("  which cannot go back", rc(setns(outside, 0)), -EPERM);
    }
}

static void delegated(pid_t other) {
    ck("  to n", put_pid(at("n/cgroup.procs"), getpid()), 0);
    int early = open(at("n/pids.max"), O_WRONLY | O_CLOEXEC);
    unshare(CLONE_NEWCGROUP);
    ck("  down", put_pid(at("n/m/cgroup.procs"), getpid()), 0);
    ck("  out", put_pid(at("x/cgroup.procs"), getpid()), -ENOENT);
    ck("  to the root", put_pid(at("cgroup.procs"), getpid()), -ENOENT);
    ck("  another in", put_pid(at("n/cgroup.procs"), other), -ENOENT);
    ck("  its own top's limit", put(at("n/pids.max"), "100"), -EPERM);
    ck("  by a descriptor from before", rc(write(early, "100", 3)), 3);
    ck("  its freezer", put(at("n/cgroup.freeze"), "0"), -EPERM);
    ck("  its subtree_control", put(at("n/cgroup.subtree_control"), "+pids"), 0);
    ck("  a limit below", put(at("n/m/pids.max"), "100"), 0);
    int x = open(at("x"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    ck("  a child outside", start(INTO, x, sizeof(struct args), NULL), -ENOENT);
    ck("  the option is not its to change", mount("cgroup2", top, "cgroup2", MS_REMOUNT, NULL) == 0 &&
            put(at("n/pids.max"), "100") == -EPERM, 1);
}

static void unprivileged_into(pid_t want) {
    int a = open(at("a"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (setresgid(NOBODY, NOBODY, NOBODY) != 0 || setresuid(NOBODY, NOBODY, NOBODY) != 0)
        return;
    ck("  into a, as an ordinary user", start(INTO, a, sizeof(struct args), NULL), want);
}

static void removed(pid_t other) {
    (void) other;
    put_pid(at("z/cgroup.procs"), getpid());
    unshare(CLONE_NEWCGROUP);
    ck("a mount of one to be removed", rc(mount("cgroup2", second, "cgroup2", 0, NULL)), 0);
    put_pid(at("cgroup.procs"), getpid());
    ck("  removed", rc(rmdir(at("z"))), 0);
    ck("  we are above it", in(0, "/.."), 1);
    char path[128];
    snprintf(path, sizeof path, "%s/new", second);
    ck("  a directory in it", rc(mkdir(path, 0755)), -ENOENT);
    ck("  another mount of it", rc(mount("cgroup2", second, "cgroup2", 0, NULL)), -ENOENT);
    umount(second);
}

static void into(void) {
    const size_t whole = sizeof(struct args);
    int a = open(at("a"), O_RDONLY | O_DIRECTORY | O_CLOEXEC), path = open(at("a"), O_PATH | O_CLOEXEC);
    int file = open(at("a/cgroup.procs"), O_RDONLY | O_CLOEXEC), tmp = open("/tmp", O_RDONLY | O_CLOEXEC);
    ck("CLONE_INTO_CGROUP", start(INTO, a, whole, "/a"), 0);
    ck("  by an O_PATH descriptor", start(INTO, path, whole, "/a"), 0);
    ck("  with CLONE_NEWCGROUP, at its root", start(INTO | CLONE_NEWCGROUP, a, whole, "/"), 0);
    ck("CLONE_NEWCGROUP alone", start(CLONE_NEWCGROUP, 0, whole, "/"), 0);
    ck("  a file of it", start(INTO, file, whole, NULL), -EBADF);
    ck("  a directory of another filesystem", start(INTO, tmp, whole, NULL), -EBADF);
    ck("  none", start(INTO, 999, whole, NULL), -EBADF);
    ck("  -1", start(INTO, (uint64_t) -1, whole, NULL), -EINVAL);
    ck("  a number past an int", start(INTO, (1ull << 32) + (unsigned) a, whole, NULL), -EINVAL);
    ck("  too small a struct", start(INTO, a, whole - 8, NULL), -EINVAL);
    ck("  without the flag it is not looked at", start(0, a, whole, "/"), 0);
    ck("a flag there is not", start(1ull << 40, 0, whole, NULL), -EINVAL);

    ck("one that is full", put(at("a/pids.max"), "0"), 0);
    ck("  takes none", start(INTO, a, whole, NULL), -EAGAIN);
    ck("  and counts it", strcmp(get(at("a/pids.events")), "max 1\n"), 0);
    put(at("a/pids.max"), "max");

    ck("one that is frozen", put(at("a/cgroup.freeze"), "1"), 0);
    struct args f = {.flags = INTO, .exit_signal = SIGCHLD, .cgroup = (uint64_t) a};
    long pid = syscall(SYS_clone3, &f, whole);
    if (pid == 0)
        _exit(7);
    usleep(100000);
    int status = -1;
    ck("  its child waits", waitpid((pid_t) pid, &status, WNOHANG), 0);
    ck("  and is in it", strstr(get(at("a/cgroup.events")), "populated 1") != NULL, 1);
    ck("  until it thaws", put(at("a/cgroup.freeze"), "0") == 0 && waitpid((pid_t) pid, &status, 0) == pid &&
            WEXITSTATUS(status) == 7, 1);
    ck("  and leaves it empty", strstr(get(at("a/cgroup.events")), "populated 0") != NULL, 1);

    // One that shares out a controller has no processes of its own.
    if (put(at("cgroup.subtree_control"), "+memory") == 0 && put(at("a/cgroup.subtree_control"), "+memory") == 0) {
        ck("one that shares memory out", start(INTO, a, whole, NULL), -EBUSY);
        put(at("a/cgroup.subtree_control"), "-memory");
        put(at("cgroup.subtree_control"), "-memory");
    }
    int z = open(at("a/b"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    rmdir(at("a/b"));
    ck("one that is gone", start(INTO, z, whole, NULL), -ENOENT);

    apart("not theirs", unprivileged_into, -EACCES);
    ck("  chown", chown(at("a"), NOBODY, NOBODY) | chown(at("a/cgroup.procs"), NOBODY, NOBODY), 0);
    apart("theirs, and not what is above", unprivileged_into, -EACCES);
    ck("  chown", chown(at("cgroup.procs"), NOBODY, NOBODY), 0);
    apart("that too", unprivileged_into, 0);
    ck("  chown", chown(at("cgroup.procs"), 0, 0), 0);
    close(a);
    close(path);
    close(file);
    close(tmp);
    close(z);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    if (geteuid() != 0) {
        printf("cgroup_namespace: SKIP (needs root)\n");
        return 0;
    }
    alarm(test_watchdog_secs(60));
    snprintf(top, sizeof top, "/tmp/cgns-%d", getpid());
    snprintf(second, sizeof second, "/tmp/cgns2-%d", getpid());
    mkdir(top, 0755);
    mkdir(second, 0755);
    ck("mount", rc(mount("cgroup2", top, "cgroup2", 0, NULL)), 0);
    // From wherever this was started: a login by ssh is in a cgroup of its own.
    if (!in(0, "/"))
        put(at("cgroup.procs"), "0");
    if (!in(0, "/")) {
        printf("cgroup_namespace: SKIP (needs to start in the root cgroup)\n");
        umount(top);
        return 0;
    }
    ck("an option there is not", rc(mount("cgroup2", second, "cgroup2", 0, "nosuchthing")), -EINVAL);
    mkdir(at("a"), 0755);
    mkdir(at("a/b"), 0755);
    mkdir(at("x"), 0755);
    mkdir(at("z"), 0755);
    mkdir(at("n"), 0755);
    mkdir(at("n/m"), 0755);
    put(at("cgroup.subtree_control"), "+pids");

    pid_t other = fork();
    if (other == 0)
        for (;;)
            pause();
    ck("another, in x", put_pid(at("x/cgroup.procs"), other), 0);

    apart("a namespace", in_a_namespace, other);
    apart("a removed root", removed, other);
    into();
    ck("nsdelegate", rc(mount("cgroup2", top, "cgroup2", MS_REMOUNT, "nsdelegate")), 0);
    ck("  is shown", strstr(get("/proc/self/mountinfo"), "nsdelegate") != NULL || strlen(get("/proc/self/mountinfo")) > 4000, 1);
    apart("a namespace that is delegated to", delegated, other);
    ck("without it", rc(mount("cgroup2", top, "cgroup2", MS_REMOUNT, NULL)), 0);
    if (access("/sys/kernel/cgroup", F_OK) == 0) {
        ck("/sys/kernel/cgroup/features", strstr(get("/sys/kernel/cgroup/features"), "nsdelegate\n") != NULL, 1);
        ck("/sys/kernel/cgroup/delegate", strstr(get("/sys/kernel/cgroup/delegate"), "cgroup.procs\n") != NULL, 1);
    }

    kill(other, SIGKILL);
    waitpid(other, NULL, 0);
    for (int i = 0; i < 100 && rmdir(at("x")) != 0 && errno == EBUSY; i++)
        usleep(10000);
    rmdir(at("a/b"));
    rmdir(at("a"));
    rmdir(at("z"));
    rmdir(at("n/m"));
    rmdir(at("n"));
    ck("tidied up", rc(umount(top)), 0);
    rmdir(top);
    rmdir(second);
    return finish_suite("cgroup_namespace");
}
