// tmpfs's nr_inodes=: how many files, directories and further names a mount may
// have. AOK took the option and let there be any number. Measured on Linux 6.18.
// Needs root.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>
#include "test_common.h"

#define DIR "/tmp/tmpfs_inodes"
static void check(int ok, const char *what, long got) {
    if (!ok) {
        failures_total++;
        printf("FAIL: %s: %ld (%s)\n", what, got, strerror(errno));
    }
}
static int make(const char *name) {
    int fd = open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0)
        return -1;
    close(fd);
    return 0;
}
static long left(void) {
    struct statfs s;
    return statfs(DIR, &s) == 0 ? (long) s.f_ffree : -1;
}
static long total(void) {
    struct statfs s;
    return statfs(DIR, &s) == 0 ? (long) s.f_files : -1;
}
#define FULL(what, call) do { errno = 0; long r_ = (call); check(r_ == -1 && errno == ENOSPC, what, r_); } while (0)
#define OK(what, call) do { errno = 0; long r_ = (call); check(r_ == 0, what, r_); } while (0)

int main(int argc, char **argv) {
    test_init(argc, argv);
    umount(DIR);
    mkdir(DIR, 0755);
    if (mount("t", DIR, "tmpfs", 0, "size=1M,nr_inodes=5") != 0) {
        printf("tmpfs_inodes: SKIP: mount: %s\n", strerror(errno));
        return 77;
    }
    check(total() == 5 && left() == 4, "five, and the root is one", left());
    OK("a file", make(DIR "/a"));
    OK("a directory", mkdir(DIR "/d", 0700));
    OK("a symlink", symlink("a", DIR "/s"));
    OK("another name", link(DIR "/a", DIR "/a2"));
    check(left() == 0, "none left", left());
    FULL("one more file", make(DIR "/b"));
    FULL("one more directory", mkdir(DIR "/e", 0700));
    FULL("one more symlink", symlink("a", DIR "/t"));
    FULL("one more node", mknod(DIR "/p", S_IFIFO | 0600, 0));
    FULL("one more name", link(DIR "/a", DIR "/a3"));
#ifdef O_TMPFILE
    FULL("one more without a name", open(DIR, O_TMPFILE | O_RDWR, 0600));
#endif
    OK("a name goes", unlink(DIR "/a2"));
    check(left() == 1, "and is free", left());
    OK("a file in its place", make(DIR "/b"));
    // Renamed over another, a file takes its place.
    OK("rename over it", rename(DIR "/b", DIR "/a"));
    check(left() == 1, "one is free again", left());
    // One still open is still there.
    int fd = open(DIR "/a", O_RDONLY);
    OK("unlink an open file", unlink(DIR "/a"));
    check(left() == 1, "still counted", left());
    close(fd);
    check(left() == 2, "until it is closed", left());

    errno = 0;
    int r = mount("t", DIR, "tmpfs", MS_REMOUNT, "nr_inodes=2");
    check(r == -1 && errno == EINVAL, "remounted with fewer than there are", r);
    OK("remounted with more", mount("t", DIR, "tmpfs", MS_REMOUNT, "nr_inodes=1k"));
    check(total() == 1024, "a thousand", total());
    OK("umount", umount(DIR));
    // Not limited, which it cannot be afterwards.
    OK("nr_inodes=0", mount("t", DIR, "tmpfs", 0, "nr_inodes=0"));
    check(total() == 0, "no limit", total());
    errno = 0;
    r = mount("t", DIR, "tmpfs", MS_REMOUNT, "nr_inodes=10");
    check(r == -1 && errno == EINVAL, "limited later", r);
    umount(DIR);
    errno = 0;
    r = mount("t", DIR, "tmpfs", 0, "nr_inodes=many");
    check(r == -1 && errno == EINVAL, "no number", r);
    // The default is not size='s.
    OK("size alone", mount("t", DIR, "tmpfs", 0, "size=64k"));
    check(total() > 16, "more files than pages", total());
    umount(DIR);
    rmdir(DIR);
    return finish_suite("tmpfs_inodes");
}
