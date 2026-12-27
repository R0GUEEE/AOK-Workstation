// Who may do what on a FUSE mount: the daemon says, unless the mount has
// default_permissions, and then the modes do.
//
// AOK went by the modes on every mount. A file that sshfs shows as another user's,
// mode 0600, could not be opened by the user who had mounted it, though the server
// would have allowed it, and access(2) and chdir(2) never reached the daemon.
//
// Speaks the raw protocol, so it needs no packages. Passes on Linux 6.12.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include "test_common.h"

#ifndef SYS_faccessat2
#define SYS_faccessat2 439
#endif
enum { LOOKUP = 1, FORGET = 2, GETATTR = 3, SETATTR = 4, MKDIR = 9, OPEN = 14, RELEASE = 18, FLUSH = 25, INIT = 26,
    OPENDIR = 27, RELEASEDIR = 29, ACCESS = 34, INTERRUPT = 36, DESTROY = 38, BATCH_FORGET = 42, OPCODES = 64 };

struct in_header { uint32_t len, opcode; uint64_t unique, nodeid; uint32_t uid, gid, pid, padding; };
struct out_header { uint32_t len; int32_t error; uint64_t unique; };
struct attr { uint64_t ino, size, blocks, atime, mtime, ctime; uint32_t atimensec, mtimensec, ctimensec,
    mode, nlink, uid, gid, rdev, blksize, flags; };
struct entry { uint64_t nodeid, generation, entry_valid, attr_valid; uint32_t entry_nsec, attr_nsec; struct attr attr; };

// "f" is a file of root's that nobody else may touch, "d" such a directory.
enum { F = 2, D = 3 };
static struct shared {
    int error;                          // what FUSE_ACCESS is answered with
    int count[OPCODES];
    uint32_t mask, uid;                 // of the last FUSE_ACCESS
    uint64_t node;
} *t;
static char root[] = "/tmp/fuseperm.XXXXXX", f[64], d[64];
static int dev;

static void answer(uint64_t unique, int error, const void *body, size_t len) {
    char out[512];
    struct out_header h = {(uint32_t) (sizeof(h) + len), error, unique};
    memcpy(out, &h, sizeof(h));
    if (len > 0)
        memcpy(out + sizeof(h), body, len);
    if (write(dev, out, h.len) < 0)
        return;
}

static struct attr attr_of(uint64_t n) {
    return (struct attr) {.ino = n, .nlink = 1, .blksize = 4096,
        .mode = n == F ? S_IFREG | 0600 : S_IFDIR | (n == D ? 0700 : 0755)};
}

static void serve(void) {
    static char buf[128 * 1024 + 8192];
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    for (;;) {
        ssize_t len = read(dev, buf, sizeof(buf));
        if (len < 0 && (errno == EINTR || errno == ENOENT))
            continue;
        if (len < 0)
            _exit(0);
        struct in_header *in = (struct in_header *) buf;
        char *arg = buf + sizeof(*in);
        uint32_t *u = (uint32_t *) arg;
        uint64_t n = in->nodeid;
        if (in->opcode < OPCODES)
            t->count[in->opcode]++;
        switch (in->opcode) {
            case INIT: {
                uint32_t out[16] = {7, 33, u[2], 0, 0, 4096};
                answer(in->unique, 0, out, sizeof(out));
                break;
            }
            case LOOKUP: {
                uint64_t found = strcmp(arg, "f") == 0 ? F : strcmp(arg, "d") == 0 ? D : 0;
                struct entry e = {.nodeid = found, .attr = attr_of(found)};
                answer(in->unique, found ? 0 : -ENOENT, &e, found ? sizeof(e) : 0);
                break;
            }
            case SETATTR: case GETATTR: {
                struct { uint64_t valid, nsec; struct attr attr; } out = {0, 0, attr_of(n)};
                answer(in->unique, 0, &out, sizeof(out));
                break;
            }
            case OPEN: case OPENDIR:
                answer(in->unique, 0, (uint64_t[]) {0, 0}, 16);
                break;
            case ACCESS:
                t->mask = u[0];
                t->uid = in->uid;
                t->node = n;
                answer(in->unique, -t->error, NULL, 0);
                break;
            case MKDIR:
                answer(in->unique, -EDQUOT, NULL, 0);
                break;
            case RELEASE: case RELEASEDIR: case FLUSH:
                answer(in->unique, 0, NULL, 0);
                break;
            case FORGET: case BATCH_FORGET: case INTERRUPT: case DESTROY:
                break;
            default:
                answer(in->unique, -ENOSYS, NULL, 0);
        }
    }
}

static pid_t start(const char *more) {
    char options[128];
    dev = open("/dev/fuse", O_RDWR | O_CLOEXEC);
    snprintf(options, sizeof(options), "fd=%d,rootmode=40000,user_id=0,group_id=0,allow_other%s", dev, more);
    if (dev < 0 || mount("fuse_permissions", root, "fuse", 0, options) < 0)
        return -1;
    memset(t, 0, sizeof(*t));
    pid_t pid = fork();
    if (pid == 0)
        serve();
    return pid;
}

static void stop(pid_t pid) {
    test_check_eq("umount", umount(root), 0);
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    close(dev);
}

// What a call answers as `uid`: 0 or more, or minus its errno.
#define AS(who, call) ({ \
    int _p[2]; long _v = -EIO; \
    if (pipe(_p) < 0) _exit(5); \
    pid_t _pid = fork(); \
    if (_pid == 0) { \
        if ((who) != 0 && (setgroups(0, NULL) < 0 || setresgid(who, who, who) < 0 || setresuid(who, who, who) < 0)) _exit(1); \
        _v = (call); \
        if (_v < 0) _v = -errno; \
        _exit(write(_p[1], &_v, sizeof(_v)) < 0); \
    } \
    close(_p[1]); \
    if (read(_p[0], &_v, sizeof(_v)) != sizeof(_v)) _v = -EIO; \
    close(_p[0]); waitpid(_pid, NULL, 0); \
    _v; })
#define USER 1234

static int opened(const char *path, int flags) {
    int fd = open(path, flags);
    if (fd < 0)
        return -1;
    close(fd);
    return 0;
}

static int touched(const char *path, int now) {
    struct timespec ts[2] = {{1000, 0}, {1000, 0}};
    return utimensat(AT_FDCWD, path, now ? NULL : ts, 0);
}

static int went(int fd) {
    return fchdir(fd);
}

// Everything a mode would forbid USER. `eacces` and `eperm`: what it is told.
static void everything(const char *mount, long eacces, long eperm) {
    char sub[80];
    snprintf(sub, sizeof(sub), "%s/new", d);
#define EXPECT(what, call, want) do { \
        long _got = AS(USER, call); \
        test_check(_got == (want), "%s: %s: %ld, not %ld", mount, what, _got, (long) (want)); \
    } while (0)
    EXPECT("open to read", opened(f, O_RDONLY), eacces);
    EXPECT("open to write", opened(f, O_RDWR), eacces);
    EXPECT("open a directory", opened(d, O_RDONLY | O_DIRECTORY), eacces);
    EXPECT("truncate", truncate(f, 0), eacces);
    EXPECT("chmod", chmod(f, 0640), eperm);
    EXPECT("chown", chown(f, USER, -1), eperm);
    EXPECT("chgrp", chown(f, -1, USER), eperm);
    EXPECT("set times", touched(f, 0), eperm);
    EXPECT("touch", touched(f, 1), eacces);
    EXPECT("mkdir", mkdir(sub, 0755), eacces != 0 ? eacces : -EDQUOT);
    // What nobody may execute is not executed, whoever decides.
    test_check_eq("exec", AS(USER, execl(f, f, NULL)), -EACCES);
    test_check_eq("exec as root", AS(0, execl(f, f, NULL)), -EACCES);
}

static void asked(const char *what, long got, long want, int count, uint32_t mask, uint32_t uid, uint64_t node) {
    test_check(got == want && t->count[ACCESS] == count &&
            (count == 0 || (t->mask == mask && t->uid == uid && t->node == node)),
            "%s: %ld, %d requests, the last of %u for %u on %d; not %ld, %d, %u for %u on %d", what, got,
            t->count[ACCESS], t->mask, t->uid, (int) t->node, want, count, mask, uid, (int) node);
    t->count[ACCESS] = 0;
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    if (getuid() != 0) {
        printf("fuse_permissions: SKIP (needs root)\n");
        return 0;
    }
    t = mmap(NULL, sizeof(*t), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (mkdtemp(root) == NULL || chmod(root, 0755) != 0)
        return 1;
    snprintf(f, sizeof(f), "%s/f", root);
    snprintf(d, sizeof(d), "%s/d", root);

    pid_t pid = start("");
    if (pid < 0) {
        printf("fuse_permissions: SKIP (cannot mount: %s)\n", strerror(errno));
        rmdir(root);
        return 0;
    }
    everything("the daemon decides", 0, 0);
    asked("none of it is a question", 0, 0, 0, 0, 0, 0);
    int fd = open(d, O_RDONLY | O_DIRECTORY);
    t->count[ACCESS] = 0;
    asked("access", AS(USER, access(f, R_OK | W_OK)), 0, 1, 6, USER, F);
    asked("access X_OK", AS(USER, access(f, X_OK)), 0, 1, 1, USER, F);
    asked("access F_OK", AS(USER, access(f, F_OK)), 0, 1, 0, USER, F);
    asked("faccessat2", AS(USER, syscall(SYS_faccessat2, AT_FDCWD, f, R_OK, AT_EACCESS)), 0, 1, 4, USER, F);
    asked("faccessat2, not following", AS(USER, syscall(SYS_faccessat2, AT_FDCWD, f, R_OK, AT_SYMLINK_NOFOLLOW)), 0, 1, 4,
            USER, F);
    asked("access as root", AS(0, access(f, W_OK)), 0, 1, 2, 0, F);
    asked("chdir", AS(USER, chdir(d)), 0, 1, 1, USER, D);
    asked("fchdir", AS(USER, went(fd)), 0, 1, 1, USER, D);
    t->error = EACCES;
    asked("access refused", AS(USER, access(f, R_OK)), -EACCES, 1, 4, USER, F);
    asked("access refused to root", AS(0, access(f, F_OK)), -EACCES, 1, 0, 0, F);
    asked("chdir refused", AS(USER, chdir(d)), -EACCES, 1, 1, USER, D);
    asked("fchdir refused", AS(0, went(fd)), -EACCES, 1, 1, 0, D);
    test_check_eq("an open is not", AS(USER, opened(f, O_RDONLY)), 0);
    asked("nor asked", 0, 0, 0, 0, 0, 0);
    // A daemon that has no such request is asked once.
    t->error = ENOSYS;
    asked("access unknown", AS(USER, access(f, R_OK)), 0, 1, 4, USER, F);
    asked("access unknown, again", AS(USER, access(f, W_OK)), 0, 0, 0, 0, 0);
    asked("chdir unknown", AS(USER, chdir(d)), 0, 0, 0, 0, 0);
    close(fd);
    stop(pid);

    pid = start(",default_permissions");
    everything("default_permissions", -EACCES, -EPERM);
    fd = open(d, O_RDONLY | O_DIRECTORY);
    test_check_eq("access by mode", AS(USER, access(f, R_OK)), -EACCES);
    test_check_eq("access F_OK by mode", AS(USER, access(f, F_OK)), 0);
    test_check_eq("chdir by mode", AS(USER, chdir(d)), -EACCES);
    test_check_eq("fchdir by mode", AS(USER, went(fd)), -EACCES);
    test_check_eq("fchdir by mode as root", AS(0, went(fd)), 0);
    asked("the daemon is never asked", 0, 0, 0, 0, 0, 0);
    close(fd);
    stop(pid);

    // fchdir on any filesystem.
    fd = open(root, O_RDONLY | O_DIRECTORY);
    test_check_eq("fchdir", AS(USER, went(fd)), 0);
    chmod(root, 0744);
    test_check_eq("fchdir without search permission", AS(USER, went(fd)), -EACCES);
    close(fd);
    rmdir(root);
    return finish_suite("fuse_permissions");
}
