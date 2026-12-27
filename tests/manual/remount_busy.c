// A mount cannot be made read-only while a file on it is open for writing: EBUSY, by
// mount(2), mount_setattr(2) and fsconfig(2). AOK-Workstation did it, and the writer went on
// writing. Which mount counts: MS_REMOUNT|MS_BIND and mount_setattr ask about the one mount,
// MS_REMOUNT alone about every mount of the filesystem. (Agrees with Linux 6.18.)
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include "test_common.h"

#define NR_FSCONFIG 431
#define NR_FSPICK 433
#define NR_MOUNT_SETATTR 442

static void check(int good, const char *what) {
    if (good)
        test_logf("ok: %s\n", what);
    else
        test_check(0, "%s", what);
}

static char top[64], a[96], b[96], sub[112];

static const char *in(const char *dir, const char *name) {
    static char path[4][160];
    static int n;
    char *p = path[n++ % 4];
    snprintf(p, sizeof(path[0]), "%s/%s", dir, name);
    return p;
}
static int result(long r) { return r < 0 ? errno : 0; }
static int whole_ro(const char *at) { return result(mount(NULL, at, NULL, MS_REMOUNT | MS_RDONLY, NULL)); }
static int whole_rw(const char *at) { return result(mount(NULL, at, NULL, MS_REMOUNT, NULL)); }
static int one_ro(const char *at) { return result(mount(NULL, at, NULL, MS_REMOUNT | MS_BIND | MS_RDONLY, NULL)); }
static int one_rw(const char *at) { return result(mount(NULL, at, NULL, MS_REMOUNT | MS_BIND, NULL)); }
static int attr_ro(const char *at, int recursive, int on) {
    uint64_t attr[4] = {on ? 1 : 0, on ? 0 : 1, 0, 0}; // MOUNT_ATTR_RDONLY
    return result(syscall(NR_MOUNT_SETATTR, AT_FDCWD, at, recursive ? 0x8000 : 0, attr, sizeof(attr)));
}
static int config_ro(const char *at) {
    int fd = (int) syscall(NR_FSPICK, AT_FDCWD, at, 0);
    if (fd < 0)
        return errno;
    int err = result(syscall(NR_FSCONFIG, fd, 0, "ro", NULL, 0)); // FSCONFIG_SET_FLAG
    if (err == 0)
        err = result(syscall(NR_FSCONFIG, fd, 7, NULL, NULL, 0)); // FSCONFIG_CMD_RECONFIGURE
    close(fd);
    return err;
}
static int writable(const char *dir) {
    int fd = open(in(dir, "probe"), O_CREAT | O_WRONLY, 0644);
    if (fd < 0)
        return 0;
    close(fd);
    return 1;
}
static void want(const char *what, int got, int expected) {
    test_logf("%s: %s\n", what, strerror(got));
    check(got == expected, what);
    if (got != expected)
        printf("  got %s, wanted %s\n", strerror(got), strerror(expected));
}
static void clean(void) {
    umount2(sub, MNT_DETACH);
    umount2(b, MNT_DETACH);
    umount2(a, MNT_DETACH);
    rmdir(a), rmdir(b), rmdir(top);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(60);
    snprintf(top, sizeof(top), "/tmp/remount-busy.%d", (int) getpid());
    snprintf(a, sizeof(a), "%s/a", top);
    snprintf(b, sizeof(b), "%s/b", top);
    snprintf(sub, sizeof(sub), "%s/sub", a);
    mkdir(top, 0755), mkdir(a, 0755), mkdir(b, 0755);
    if (mount("tmpfs", a, "tmpfs", 0, NULL) < 0) {
        printf("remount_busy: SKIP (cannot mount: %s)\n", strerror(errno));
        clean();
        return 77;
    }
    mkdir(sub, 0755);
    check(mount(a, b, NULL, MS_BIND, NULL) == 0, "bind");
    check(mount("tmpfs", sub, "tmpfs", 0, NULL) == 0, "a mount below");

    int fd = open(in(a, "file"), O_CREAT | O_WRONLY, 0644);
    check(write(fd, "x", 1) == 1, "a file open for writing");
    want("the filesystem, a writer on it", whole_ro(a), EBUSY);
    want("the filesystem by its other mount", whole_ro(b), EBUSY);
    want("the mount, a writer on it", one_ro(a), EBUSY);
    want("mount_setattr, a writer on it", attr_ro(a, 0, 1), EBUSY);
    want("fsconfig, a writer on it", config_ro(a), EBUSY);
    check(writable(a) && writable(b), "refused, nothing changed");
    want("the other mount, which has no writer", one_ro(b), 0);
    check(!writable(b) && writable(a), "and only that one is read-only");
    want("writable again", one_rw(b), 0);
    int copy = dup(fd);
    close(fd);
    want("a duplicate is left", one_ro(a), EBUSY);
    close(copy);
    want("closed", one_ro(a), 0);
    check(!writable(a), "read-only");
    want("writable again", one_rw(a), 0);

    fd = open(in(b, "file"), O_RDWR);
    want("a writer on the other mount", one_ro(a), 0);
    want("writable again", one_rw(a), 0);
    want("the filesystem, that writer on it", whole_ro(a), EBUSY);
    want("the mount it is on", one_ro(b), EBUSY);
    char *map = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    want("only its mapping is left", one_ro(b), EBUSY);
    munmap(map, 4096);
    want("unmapped", one_ro(b), 0);
    want("writable again", one_rw(b), 0);

    fd = open(in(sub, "file"), O_CREAT | O_WRONLY, 0644);
    want("the tree, a writer below", attr_ro(a, 1, 1), EBUSY);
    check(writable(a), "and the top of it unchanged");
    want("the top alone", attr_ro(a, 0, 1), 0);
    want("writable again", attr_ro(a, 0, 0), 0);
    close(fd);
    want("the tree, nobody writing", attr_ro(a, 1, 1), 0);
    check(!writable(a) && !writable(sub), "all of it read-only");
    want("writable again", attr_ro(a, 1, 0), 0);

    fd = open(in(a, "file"), O_RDONLY);
    want("a reader", one_ro(a), 0);
    want("writable again", one_rw(a), 0);
    char link[64];
    snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    int again = open(link, O_WRONLY);
    check(again >= 0, "opened again through /proc");
    close(fd);
    want("a writer by /proc", one_ro(a), EBUSY);
    close(again);
    want("closed", one_ro(a), 0);
    want("writable again", one_rw(a), 0);

    fd = open(a, O_TMPFILE | O_RDWR, 0600);
    if (fd >= 0) {
        want("a file with no name", one_ro(a), EBUSY);
        close(fd);
    }
    mkfifo(in(a, "fifo"), 0644);
    fd = open(in(a, "fifo"), O_RDWR);
    want("a FIFO is not the filesystem's to write", one_ro(a), 0);
    want("writable again", one_rw(a), 0);
    close(fd);
    if (mknod(in(a, "null"), S_IFCHR | 0666, makedev(1, 3)) == 0 && (fd = open(in(a, "null"), O_WRONLY)) >= 0) {
        want("nor is a device", one_ro(a), 0);
        want("writable again", one_rw(a), 0);
        close(fd);
    }
    want("the filesystem, nobody writing", whole_ro(a), 0);
    check(!writable(a), "read-only");
    want("writable again", whole_rw(a), 0);
    clean();
    return finish_suite("remount_busy");
}
