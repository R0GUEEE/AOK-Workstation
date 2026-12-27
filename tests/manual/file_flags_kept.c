// chattr +i and +a: what Linux refuses to an immutable or an append-only file or directory, to
// root too, and what it still allows; who may set the flags; and what stat says of them. On a
// tmpfs, on an overlay and on the root filesystem. AOK-Workstation refused to set them. (Agrees with Linux
// 6.18's tmpfs. A filesystem that keeps no flags is skipped.)
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>
#include "test_common.h"

#define GETFLAGS _IOR('f', 1, long)
#define SETFLAGS _IOW('f', 2, long)
#define IMMUTABLE 0x10
#define APPEND 0x20
#define NODUMP 0x40
#define NOATIME 0x80
#define CAP_LINUX_IMMUTABLE 9

static const char *where;

// (An ext4 file has flags of its own, which stay.)
static int set_flags(const char *path, int flags) {
    int fd = open(path, O_RDONLY | O_NONBLOCK), had = 0;
    if (fd < 0)
        return -1;
    ioctl(fd, GETFLAGS, &had);
    flags |= had & ~0xf0;
    int r = ioctl(fd, SETFLAGS, &flags), err = errno;
    close(fd);
    errno = err;
    return r;
}
static int get_flags(const char *path) {
    int fd = open(path, O_RDONLY | O_NONBLOCK), flags = -1;
    if (fd < 0 || ioctl(fd, GETFLAGS, &flags) < 0)
        flags = -1;
    close(fd);
    return flags < 0 ? flags : flags & 0xf0;
}
static void res(const char *what, long r, int want) {
    int got = r < 0 ? errno : 0;
    test_logf("%s: %s: %s\n", where, what, strerror(got));
    test_check(got == want, "%s: %s: %s, wanted %s", where, what, strerror(got), strerror(want));
}
// An open, closed again.
static long op(const char *path, int flags) {
    int fd = open(path, flags, 0644);
    if (fd >= 0)
        close(fd);
    return fd;
}
struct statx_ { uint32_t mask, blksize; uint64_t attributes; char more[256]; };
static uint64_t attributes(const char *path) {
    struct statx_ x = {0};
    return syscall(SYS_statx, AT_FDCWD, path, 0, 0x7ff, &x) < 0 ? ~0ull : x.attributes & 0x70;
}
// (An i386 guest has no statx.)
static void stat_says(const char *path, uint64_t want) {
    uint64_t got = attributes(path);
    test_check(got == want || (got == ~0ull && errno == ENOSYS), "%s: statx %llx, wanted %llx", where,
            (unsigned long long) got, (unsigned long long) want);
}
static void plain(const char *path) {
    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    test_check(fd >= 0 && write(fd, "one\n", 4) == 4, "%s: make %s: %s", where, path, strerror(errno));
    close(fd);
}

static void immutable_file(void) {
    struct timespec t[2] = {{1000, 0}, {1000, 0}}, now[2] = {{0, UTIME_NOW}, {0, UTIME_NOW}};
    struct timespec omit[2] = {{0, UTIME_OMIT}, {0, UTIME_OMIT}};
    plain("f");
    int before = open("f", O_RDWR);
    res("+i", set_flags("f", IMMUTABLE), 0);
    test_check(get_flags("f") == IMMUTABLE, "%s: read back %x", where, get_flags("f"));
    stat_says("f", 0x10);
    res("i: read", op("f", O_RDONLY), 0);
    res("i: write", op("f", O_WRONLY), EPERM);
    res("i: append", op("f", O_WRONLY | O_APPEND), EPERM);
    res("i: O_CREAT", op("f", O_WRONLY | O_CREAT), EPERM);
    res("i: O_TRUNC", op("f", O_RDONLY | O_TRUNC), EPERM);
    res("i: truncate", truncate("f", 0), EPERM);
    res("i: access to read", access("f", R_OK), 0);
    res("i: access to write", access("f", W_OK), EPERM);
    res("i: chmod", chmod("f", 0600), EPERM);
    res("i: chown", chown("f", 1, 1), EPERM);
    res("i: set times", utimensat(AT_FDCWD, "f", t, 0), EPERM);
    res("i: touch", utimensat(AT_FDCWD, "f", now, 0), EPERM);
    res("i: times left alone", utimensat(AT_FDCWD, "f", omit, 0), 0);
    res("i: setxattr", setxattr("f", "trusted.x", "1", 1, 0), EPERM);
    res("i: removexattr", removexattr("f", "trusted.x"), EPERM);
    res("i: link", link("f", "g"), EPERM);
    res("i: rename", rename("f", "g"), EPERM);
    plain("other");
    res("i: rename onto", rename("other", "f"), EPERM);
    res("i: exchange", syscall(SYS_renameat2, AT_FDCWD, "other", AT_FDCWD, "f", 2), EPERM);
    res("i: unlink", unlink("f"), EPERM);
    unlink("other");
    // One opened before is as it was: what was asked by it is asked of it.
    res("i: fchmod", fchmod(before, 0600), EPERM);
    res("i: fchown", fchown(before, 1, 1), EPERM);
    res("i: futimens", futimens(before, t), EPERM);
    res("i: fsetxattr", fsetxattr(before, "trusted.x", "1", 1, 0), EPERM);
    res("i: fallocate", fallocate(before, 0, 0, 8192), EPERM);
    close(before);
    res("-i", set_flags("f", 0), 0);
    stat_says("f", 0);
    res("write again", op("f", O_WRONLY), 0);
    res("unlink again", unlink("f"), 0);
}

static void append_file(void) {
    struct timespec t[2] = {{1000, 0}, {1000, 0}}, now[2] = {{0, UTIME_NOW}, {0, UTIME_NOW}};
    char text[32] = "";
    plain("f");
    int before = open("f", O_RDWR);
    res("+a", set_flags("f", APPEND), 0);
    stat_says("f", 0x20);
    res("a: write", op("f", O_WRONLY), EPERM);
    res("a: read and write", op("f", O_RDWR), EPERM);
    res("a: O_TRUNC", op("f", O_WRONLY | O_APPEND | O_TRUNC), EPERM);
    res("a: read, O_TRUNC", op("f", O_RDONLY | O_TRUNC), EPERM);
    res("a: truncate", truncate("f", 0), EPERM);
    res("a: access to write", access("f", W_OK), 0);
    int fd = open("f", O_RDWR | O_APPEND);
    test_check(fd >= 0 && write(fd, "two\n", 4) == 4 && pread(fd, text, 31, 0) == 8 && strcmp(text, "one\ntwo\n") == 0,
            "%s: appended: %s", where, text);
    res("a: F_SETFL without O_APPEND", fcntl(fd, F_SETFL, 0), EPERM);
    res("a: F_SETFL with it", fcntl(fd, F_SETFL, O_APPEND | O_NONBLOCK), 0);
    res("a: ftruncate", ftruncate(fd, 0), EPERM);
    res("a: fallocate", fallocate(fd, 0, 0, 8192), 0);
    res("a: a hole", fallocate(fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, 0, 4096), EPERM);
    void *map = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0);
    res("a: mmap, shared", map == MAP_FAILED ? -1 : 0, EACCES);
    map = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    res("a: mmap, private", map == MAP_FAILED ? -1 : 0, 0);
    close(fd);
    res("a: F_SETFL to it, one opened before", fcntl(before, F_SETFL, O_APPEND), EPERM);
    close(before);
    res("a: chmod", chmod("f", 0600), EPERM);
    res("a: chown", chown("f", 1, 1), EPERM);
    res("a: set times", utimensat(AT_FDCWD, "f", t, 0), EPERM);
    res("a: touch", utimensat(AT_FDCWD, "f", now, 0), 0);
    res("a: setxattr", setxattr("f", "trusted.x", "1", 1, 0), EPERM);
    res("a: link", link("f", "g"), EPERM);
    res("a: rename", rename("f", "g"), EPERM);
    res("a: unlink", unlink("f"), EPERM);
    res("-a", set_flags("f", 0), 0);
    res("unlink again", unlink("f"), 0);
}

static void directories(void) {
    mkdir("d", 0755);
    plain("d/f");
    mkdir("d/sub", 0755);
    res("a directory, +i", set_flags("d", IMMUTABLE), 0);
    res("di: list", op("d", O_RDONLY | O_DIRECTORY), 0);
    res("di: create", op("d/new", O_CREAT | O_WRONLY), EPERM);
    res("di: O_TMPFILE", op("d", O_TMPFILE | O_RDWR), EPERM);
    res("di: write a file in it", op("d/f", O_WRONLY), 0);
    res("di: mkdir", mkdir("d/new", 0755), EPERM);
    res("di: symlink", symlink("x", "d/new"), EPERM);
    res("di: mknod", mkfifo("d/new", 0644), EPERM);
    res("di: unlink", unlink("d/f"), EPERM);
    res("di: rmdir in it", rmdir("d/sub"), EPERM);
    res("di: rename in it", rename("d/f", "d/g"), EPERM);
    res("di: create in what is in it", op("d/sub/new", O_CREAT | O_WRONLY), 0);
    unlink("d/sub/new");
    res("di: rename", rename("d", "e"), EPERM);
    res("di: rmdir", rmdir("d"), EPERM);
    res("a directory, +a", set_flags("d", APPEND), 0);
    res("da: create", op("d/new", O_CREAT | O_WRONLY), 0);
    res("da: mkdir", mkdir("d/newdir", 0755), 0);
    res("da: link", link("d/f", "d/f2"), 0);
    res("da: unlink", unlink("d/new"), EPERM);
    res("da: rmdir in it", rmdir("d/newdir"), EPERM);
    res("da: rename in it", rename("d/new", "d/new2"), EPERM);
    res("da: rename out", rename("d/new", "new"), EPERM);
    plain("other");
    res("da: rename into", rename("other", "d/other"), 0);
    res("a directory, neither", set_flags("d", 0), 0);
    unlink("d/f"), unlink("d/f2"), unlink("d/new"), unlink("d/other"), rmdir("d/sub"), rmdir("d/newdir");
    res("rmdir again", rmdir("d"), 0);
}

static void who(void) {
    plain("f");
    res("chown", chown("f", 1000, 1000), 0);
    res("+d +A", set_flags("f", NODUMP | NOATIME), 0);
    test_check(get_flags("f") == (NODUMP | NOATIME), "%s: read back %x", where, get_flags("f"));
    stat_says("f", 0x40);
    res("a flag nobody has", set_flags("f", 0x40000000), EOPNOTSUPP);
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        failures_total = 0;
        prctl(PR_CAPBSET_DROP, CAP_LINUX_IMMUTABLE, 0, 0, 0);
        if (setgid(1000) != 0 || setuid(1000) != 0)
            _exit(3);
        res("the owner, +i", set_flags("f", NODUMP | NOATIME | IMMUTABLE), EPERM);
        res("the owner, +a", set_flags("f", APPEND), EPERM);
        res("the owner, -d", set_flags("f", NOATIME), 0);
        fflush(stdout);
        _exit(failures_total != 0);
    }
    int st;
    waitpid(pid, &st, 0);
    test_check(st == 0, "%s: the owner's part: %#x", where, st);
    res("+i, not root's file", set_flags("f", IMMUTABLE), 0);
    fflush(stdout);
    if ((pid = fork()) == 0) {
        failures_total = 0;
        if (setgid(1000) != 0 || setuid(1000) != 0)
            _exit(3);
        res("its owner: -i", set_flags("f", 0), EPERM);
        res("its owner: the same", set_flags("f", IMMUTABLE), 0);
        res("its owner: write", op("f", O_WRONLY), EPERM);
        res("its owner: touch", utimensat(AT_FDCWD, "f", NULL, 0), EPERM);
        fflush(stdout);
        _exit(failures_total != 0);
    }
    waitpid(pid, &st, 0);
    test_check(st == 0, "%s: the owner's part, +i: %#x", where, st);
    set_flags("f", 0);
    // The flags are the file's, not the name's, and go with it.
    res("link", link("f", "g"), 0);
    res("+i by one name", set_flags("f", IMMUTABLE), 0);
    test_check(get_flags("g") == IMMUTABLE, "%s: by the other name %x", where, get_flags("g"));
    res("unlink the other", unlink("g"), EPERM);
    res("-i by the other", set_flags("g", 0), 0);
    unlink("f"), unlink("g");
    plain("f");
    test_check(get_flags("f") == 0, "%s: a new file has %x", where, get_flags("f"));
    // No extended attribute says so.
    set_flags("f", IMMUTABLE);
    char names[256];
    ssize_t n = listxattr("f", names, sizeof(names)), size = listxattr("f", NULL, 0);
    // (An overlay's size allows for its own.)
    test_check(n <= size && (n <= 0 || memmem(names, (size_t) n, "flag", 4) == NULL), "%s: listxattr %d %d", where, (int) n, (int) size);
    set_flags("f", 0);
    unlink("f");
}

// What is made in a directory takes its no-dump and no-atime, and not the others.
static void inherited(void) {
    res("mkdir", mkdir("d", 0755), 0);
    res("+d +A, a directory", set_flags("d", NODUMP | NOATIME), 0);
    plain("d/f"), mkdir("d/sub", 0755), plain("d/sub/f"), mkfifo("d/p", 0600);
    test_check(get_flags("d/f") == (NODUMP | NOATIME), "%s: a new file took %x", where, get_flags("d/f"));
    test_check(get_flags("d/sub") == (NODUMP | NOATIME), "%s: a new directory took %x", where, get_flags("d/sub"));
    test_check(get_flags("d/sub/f") == (NODUMP | NOATIME), "%s: and what is in it %x", where, get_flags("d/sub/f"));
    set_flags("d", APPEND | NODUMP);
    plain("d/f2");
    test_check(get_flags("d/f2") == NODUMP, "%s: from +a +d a new file took %x", where, get_flags("d/f2"));
    // What is already there, and moved in, keeps its own.
    set_flags("d", NODUMP);
    plain("g");
    res("rename in", rename("g", "d/g"), 0);
    test_check(get_flags("d/g") == 0 && get_flags("d/f") == (NODUMP | NOATIME), "%s: moved in %x", where, get_flags("d/g"));
    unlink("d/f"), unlink("d/f2"), unlink("d/g"), unlink("d/p"), unlink("d/sub/f"), rmdir("d/sub");
    res("rmdir", rmdir("d"), 0);
}

// The time of the last read, after one of a file last read long ago.
static int read_kept(int flags, int by_setfl) {
    struct timespec old[2] = {{1000, 0}, {2000, 0}};
    char c;
    struct stat st = {};
    utimensat(AT_FDCWD, "a", old, 0);
    int fd = open("a", O_RDONLY | (by_setfl ? 0 : flags));
    if (by_setfl)
        fcntl(fd, F_SETFL, flags);
    test_check((fcntl(fd, F_GETFL) & O_NOATIME) == (flags & O_NOATIME), "%s: F_GETFL %x", where, fcntl(fd, F_GETFL));
    if (read(fd, &c, 1) != 1)
        printf("nothing to read\n");
    fstat(fd, &st);
    close(fd);
    return st.st_atime == 1000;
}

static void atimes(const char *dir) {
    where = "atime";
    if (chdir(dir) < 0)
        return;
    int fd = open("a", O_WRONLY | O_CREAT, 0644);
    test_check(write(fd, "abc", 3) == 3, "write");
    close(fd);
    test_check(!read_kept(0, 0), "a read did not move the time");
    test_check(read_kept(O_NOATIME, 0), "O_NOATIME did not hold it");
    test_check(read_kept(O_NOATIME, 1), "F_SETFL O_NOATIME did not hold it");
    set_flags("a", NOATIME);
    test_check(read_kept(0, 0), "+A did not hold it");
    set_flags("a", 0);
    test_check(!read_kept(0, 0), "-A held it");
    res("remount noatime", mount(NULL, dir, NULL, MS_REMOUNT | MS_NOATIME, NULL), 0);
    test_check(read_kept(0, 0), "noatime did not hold it");
    res("remount strictatime", mount(NULL, dir, NULL, MS_REMOUNT | MS_STRICTATIME, NULL), 0);
    // relatime would leave this one, which is newer than the last change and of today.
    struct timespec now[2] = {{time(NULL) - 100, 0}, {1000, 0}};
    struct stat st = {};
    char c;
    utimensat(AT_FDCWD, "a", now, 0);
    stat("a", &st);
    now[0].tv_sec = st.st_ctime + 5, now[1].tv_sec = 1000;
    utimensat(AT_FDCWD, "a", now, 0);
    fd = open("a", O_RDONLY);
    test_check(read(fd, &c, 1) == 1, "read");
    fstat(fd, &st);
    close(fd);
    test_check(st.st_atime != now[0].tv_sec, "strictatime left it");
    // O_NOATIME is the owner's to ask.
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        failures_total = 0;
        if (setgid(1000) != 0 || setuid(1000) != 0)
            _exit(3);
        res("O_NOATIME, not the owner", op("a", O_RDONLY | O_NOATIME), EPERM);
        fd = open("a", O_RDONLY);
        res("F_SETFL O_NOATIME, not the owner", fcntl(fd, F_SETFL, O_NOATIME), EPERM);
        fflush(stdout);
        _exit(failures_total != 0);
    }
    int status;
    waitpid(pid, &status, 0);
    test_check(status == 0, "O_NOATIME by another: %#x", status);
    unlink("a");
    if (chdir("/") != 0)
        return;
}

static int run(const char *name, const char *dir) {
    where = name;
    if (chdir(dir) < 0)
        return 0;
    plain("probe");
    int kept = set_flags("probe", NODUMP) == 0;
    set_flags("probe", 0);
    unlink("probe");
    if (kept) {
        immutable_file();
        append_file();
        directories();
        who();
        inherited();
    } else {
        test_logf("%s: no flags here\n", where);
    }
    return chdir("/") == 0 && kept;
}

int main(int argc, char **argv) {
    // For checkpoint_tmpfs.sh, whose root may have no chattr.
    if (argc == 4 && strcmp(argv[1], "--set") == 0)
        return set_flags(argv[3], (int) strtol(argv[2], NULL, 16)) != 0;
    test_init(argc, argv);
    alarm(60);
    umask(022);
    if (geteuid() != 0) {
        printf("file_flags_kept: SKIP (needs root)\n");
        return 77;
    }
    char top[] = "/tmp/fkeptXXXXXX", other[] = "/var/tmp/fkeptXXXXXX";
    int ran = 0;
    if (mkdtemp(top) != NULL) {
        chmod(top, 0755);
        if (mount("fkept", top, "tmpfs", 0, NULL) == 0) {
            ran += run("tmpfs", top);
            atimes(top);
            // An overlay keeps them in its layers, and shows the ones there.
            char low[64], over[64], in[80], data[256];
            snprintf(low, sizeof(low), "%s/low", top), snprintf(over, sizeof(over), "%s/over", top);
            snprintf(data, sizeof(data), "lowerdir=%s/low,upperdir=%s/up,workdir=%s/work", top, top, top);
            if (chdir(top) == 0) {
                mkdir("low", 0755), mkdir("up", 0755), mkdir("work", 0755), mkdir("over", 0755);
                plain("low/fixed"), plain("low/log");
                set_flags("low/fixed", IMMUTABLE), set_flags("low/log", APPEND);
                if (chdir("/") == 0 && mount("fkept", over, "overlay", 0, data) == 0) {
                    where = "an overlay";
                    snprintf(in, sizeof(in), "%s/fixed", over);
                    test_check(get_flags(in) == IMMUTABLE, "%s: the lower layer's: %x", where, get_flags(in));
                    res("lower, i: write", op(in, O_WRONLY), EPERM);
                    res("lower, i: unlink", unlink(in), EPERM);
                    snprintf(in, sizeof(in), "%s/log", over);
                    res("lower, a: write", op(in, O_WRONLY), EPERM);
                    res("lower, a: append", op(in, O_WRONLY | O_APPEND), 0);
                    test_check(get_flags(in) == APPEND, "%s: copied up: %x", where, get_flags(in));
                    res("lower, a: unlink", unlink(in), EPERM);
                    run("an overlay", over);
                    umount2(over, MNT_DETACH);
                } else {
                    test_logf("no overlay: %s\n", strerror(errno));
                }
            }
            if (chdir("/") == 0)
                umount2(top, MNT_DETACH);
        }
        rmdir(top);
    }
    mkdir("/var/tmp", 01777);
    if (mkdtemp(other) != NULL) {
        chmod(other, 0755);
        ran += run("the root filesystem", other);
        rmdir(other);
    }
    test_check(ran > 0, "a filesystem that keeps flags");
    return finish_suite("file_flags_kept");
}
