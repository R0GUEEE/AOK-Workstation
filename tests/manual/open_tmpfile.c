// O_TMPFILE: a file with no name, on the filesystem holding a directory, that
// linkat may give one later. It was refused (EOPNOTSUPP) on every AOK
// filesystem until December 2026, and before that failed with EISDIR.
//
// Callers commit to the whole contract the moment the open succeeds: systemd's
// open_tmpfile_linkable() falls back to a named temporary file when it fails,
// and calls link_tmpfile() when it does not. So this checks all of it, on the
// root filesystem and on a tmpfs: the open's errors, that nothing lists the
// file, its owner, mode and set-group-ID directory's group, reopening it
// through /proc/self/fd for an access the descriptor lacks, chmod, truncate,
// utimensat and access through that link, naming it once and twice, by the link
// and by AT_EMPTY_PATH, that one opened O_EXCL, or that has lost every name,
// stays nameless, and that a filesystem that cannot do it says so.
//
// And that a hard link on a tmpfs does not keep the file's memory once both
// names are gone, which it did: found while writing this.
//
// Checked on Linux 6.18 (tmpfs, and as root).
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef O_TMPFILE
#define O_TMPFILE (020000000 | O_DIRECTORY)
#endif
#define NAME "open_tmpfile"

static int failures;
static const char *where = "";

static void is(const char *what, long got, long want) {
    if (got == want)
        return;
    printf(NAME ": %s: %s: got %ld, wanted %ld\n", where, what, got, want);
    failures++;
}
// A call's result, or -errno.
#define R(call) (errno = 0, result((long) (call)))
static long result(long r) {
    return r < 0 ? -errno : r;
}
#define OPEN(...) (int) R(open(__VA_ARGS__))
// An open that is to fail.
static void refused(const char *what, int fd, int want) {
    is(what, fd, -want);
    if (fd >= 0)
        close(fd);
}

static int entries(const char *dir) {
    DIR *d = opendir(dir);
    if (d == NULL)
        return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL)
        n += strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0;
    closedir(d);
    return n;
}

static const char *proc_link(int fd) {
    static char path[2][64];
    static int which;
    which ^= 1;
    snprintf(path[which], sizeof(path[which]), "/proc/self/fd/%d", fd);
    return path[which];
}

static long nlinks(int fd) {
    struct stat st;
    return fstat(fd, &st) < 0 ? -errno : (long) st.st_nlink;
}

static int name_it(int fd, const char *name) {
    return (int) R(linkat(AT_FDCWD, proc_link(fd), AT_FDCWD, name, AT_SYMLINK_FOLLOW));
}
static int name_it_empty(int fd, const char *name) {
    return (int) R(linkat(fd, "", AT_FDCWD, name, AT_EMPTY_PATH));
}

static void on(const char *dir) {
    where = dir;
    if (chdir(dir) != 0) {
        is("chdir", -errno, 0);
        return;
    }
    umask(022);

    // What the open refuses.
    refused("read only", OPEN(".", O_TMPFILE | O_RDONLY, 0600), EINVAL);
    refused("with O_CREAT", OPEN(".", O_TMPFILE | O_RDWR | O_CREAT, 0600), EINVAL);
    refused("a missing directory", OPEN("absent", O_TMPFILE | O_RDWR, 0600), ENOENT);
    close(open("plain", O_CREAT | O_WRONLY, 0600));
    refused("a file", OPEN("plain", O_TMPFILE | O_RDWR, 0600), ENOTDIR);
    symlink(".", "link");
    refused("a symlink, O_NOFOLLOW", OPEN("link", O_TMPFILE | O_RDWR | O_NOFOLLOW, 0600), ENOTDIR);
    int through = OPEN("link", O_TMPFILE | O_RDWR, 0600);
    is("a symlink", through >= 0, 1);
    close(through);
    unlink("link");

    int fd = OPEN(dir, O_TMPFILE | O_RDWR | O_CLOEXEC, 0666);
    is("open", fd >= 0, 1);
    if (fd < 0)
        return;
    is("nothing lists it", entries("."), 1);
    struct stat st;
    is("fstat", R(fstat(fd, &st)), 0);
    is("its type and mode", st.st_mode, S_IFREG | 0644);
    is("its links", (long) st.st_nlink, 0);
    is("F_GETFL has O_TMPFILE", (fcntl(fd, F_GETFL) & O_TMPFILE) == O_TMPFILE, 1);
    is("F_GETFD", fcntl(fd, F_GETFD), FD_CLOEXEC);
    char text[512] = "", want[512];
    ssize_t n = readlink(proc_link(fd), text, sizeof(text) - 1);
    snprintf(want, sizeof(want), "%s/#%llu (deleted)", dir, (unsigned long long) st.st_ino);
    if (n < 0 || strcmp(text, want) != 0) {
        printf(NAME ": %s: /proc/self/fd names it \"%s\", wanted \"%s\"\n", where, text, want);
        failures++;
    }
    is("write", R(write(fd, "hello", 5)), 5);
    char *map = mmap(NULL, 5, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    is("map it", map != MAP_FAILED && memcmp(map, "hello", 5) == 0, 1);
    if (map != MAP_FAILED) {
        map[0] = 'j';
        munmap(map, 5);
    }

    // By the link to it, which is another description of it.
    char buf[16] = "";
    int again = OPEN(proc_link(fd), O_RDONLY);
    is("open its link", again >= 0, 1);
    is("...which starts at 0", R(read(again, buf, sizeof(buf))), 5);
    is("...with what was mapped", strcmp(buf, "jello"), 0);
    is("...and does not write", R(write(again, "x", 1)), -EBADF);
    is("...nor move the first", (long) lseek(fd, 0, SEEK_CUR), 5);
    close(again);
    is("stat", R(stat(proc_link(fd), &st)), 0);
    is("chmod", R(chmod(proc_link(fd), 0604)), 0);
    is("chown", R(chown(proc_link(fd), (uid_t) -1, getegid())), 0);
    is("truncate", R(truncate(proc_link(fd), 4)), 0);
    struct timespec times[2] = {{.tv_sec = 1000}, {.tv_sec = 2000}};
    is("utimensat", R(utimensat(AT_FDCWD, proc_link(fd), times, 0)), 0);
    is("access", R(access(proc_link(fd), R_OK)), 0);
    fstat(fd, &st);
    is("mode after", st.st_mode & 07777, 0604);
    is("size after", (long) st.st_size, 4);
    is("mtime after", (long) st.st_mtime, 2000);

    // A name.
    is("the link itself is on another filesystem", R(linkat(AT_FDCWD, proc_link(fd), AT_FDCWD, "one", 0)), -EXDEV);
    is("a name that is taken", name_it(fd, "plain"), -EEXIST);
    is("name it", name_it(fd, "one"), 0);
    is("its links with one", nlinks(fd), 1);
    is("name it again", name_it(fd, "two"), 0);
    is("its links with two", nlinks(fd), 2);
    is("the directory lists both", entries("."), 3);
    struct stat named;
    fstat(fd, &st);
    is("stat by name", R(stat("two", &named)), 0);
    is("the same file", named.st_ino == st.st_ino && named.st_dev == st.st_dev, 1);
    is("the same mode", named.st_mode & 07777, 0604);
    int by_name = OPEN("one", O_RDWR);
    memset(buf, 0, sizeof(buf));
    is("read by name", R(read(by_name, buf, sizeof(buf))), 4);
    is("...what was written", strcmp(buf, "jell"), 0);
    is("write by name", R(pwrite(by_name, "J", 1, 0)), 1);
    is("read by descriptor", R(pread(fd, buf, 1, 0)), 1);
    is("...what was written by name", buf[0], 'J');
    close(by_name);
    unlink("one");
    is("its links with one gone", nlinks(fd), 1);
    unlink("two");
    is("its links with both gone", nlinks(fd), 0);
    is("name it once it has lost them", name_it(fd, "three"), -ENOENT);
    is("...by AT_EMPTY_PATH", name_it_empty(fd, "three"), -ENOENT);
    close(fd);

    fd = OPEN(".", O_TMPFILE | O_WRONLY, 0600);
    is("open write only", fd >= 0, 1);
    is("write", R(write(fd, "secret", 6)), 6);
    is("read", R(read(fd, buf, 1)), -EBADF);
    again = OPEN(proc_link(fd), O_RDONLY);
    memset(buf, 0, sizeof(buf));
    is("its link opens for reading", R(read(again, buf, sizeof(buf))), 6);
    close(again);
    is("name it by AT_EMPTY_PATH", name_it_empty(fd, "empty"), 0);
    close(fd);
    is("it stays when closed", R(stat("empty", &st)), 0);
    is("...with its contents", (long) st.st_size, 6);
    unlink("empty");

    fd = OPEN(".", O_TMPFILE | O_RDWR | O_EXCL, 0600);
    is("open O_EXCL", fd >= 0, 1);
    is("name an O_EXCL one", name_it(fd, "never"), -ENOENT);
    is("...by AT_EMPTY_PATH", name_it_empty(fd, "never"), -ENOENT);
    close(fd);

    if (geteuid() == 0) {
        mkdir("shared", 0777);
        is("chown", R(chown("shared", 7, 8)), 0);
        chmod("shared", 02777);
        mkdir("roots", 0755);
        fd = OPEN("shared", O_TMPFILE | O_RDWR, 02770);
        fstat(fd, &st);
        is("the directory's group", st.st_gid, 8);
        is("the set-group-ID bit root may keep", st.st_mode & 07777, 02750);
        close(fd);
        fflush(stdout);
        pid_t pid = fork();
        if (pid == 0) {
            failures = 0;
            if (setgroups(0, NULL) != 0 || setresgid(1000, 1000, 1000) != 0 || setresuid(1000, 1000, 1000) != 0)
                _exit(100);
            refused("a directory that is not the caller's", OPEN("roots", O_TMPFILE | O_RDWR, 0600), EACCES);
            fd = OPEN("shared", O_TMPFILE | O_RDWR, 0600);
            is("a user's open", fd >= 0, 1);
            fstat(fd, &st);
            is("a user's owner", st.st_uid, 1000);
            is("a user's group", st.st_gid, 8);
            is("name it where the caller may not", name_it_empty(fd, "roots/u"), -EACCES);
            is("name it where the caller may", name_it_empty(fd, "shared/u"), 0);
            fflush(stdout);
            _exit(failures != 0);
        }
        int status;
        waitpid(pid, &status, 0);
        is("an ordinary user's part", status, 0);
        unlink("shared/u");
        rmdir("shared");
        rmdir("roots");
    }

    // tmpfile() leaves nothing behind either way.
    FILE *f = tmpfile();
    is("tmpfile()", f != NULL, 1);
    if (f != NULL)
        fclose(f);
    unlink("plain");
    is("nothing left", entries("."), 0);
}

// Room used on a tmpfs before and after a file with two names came and went.
static void link_memory(const char *dir) {
    where = "a tmpfs's hard link";
    struct statvfs before, during, after;
    is("statvfs", R(statvfs(dir, &before)), 0);
    char a[300], b[300], block[65536];
    snprintf(a, sizeof(a), "%s/a", dir);
    snprintf(b, sizeof(b), "%s/b", dir);
    memset(block, 1, sizeof(block));
    int fd = open(a, O_CREAT | O_RDWR, 0600);
    for (int i = 0; i < 64; i++)
        is("write", R(write(fd, block, sizeof(block))), sizeof(block));
    is("link", R(link(a, b)), 0);
    close(fd);
    statvfs(dir, &during);
    is("4 MiB are used", (before.f_bfree - during.f_bfree) * during.f_frsize >= 4u << 20, 1);
    unlink(a);
    unlink(b);
    statvfs(dir, &after);
    is("room freed once both names are gone", (long) after.f_bfree, (long) before.f_bfree);
    is("inodes freed", (long) after.f_ffree, (long) before.f_ffree);
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    alarm(120);
    char dir[] = "/tmp/open_tmpfile.XXXXXX";
    if (mkdtemp(dir) == NULL) {
        printf(NAME ": FAIL setup: %s\n", strerror(errno));
        return 1;
    }
    chmod(dir, 0755);
    on(dir);
    char mnt[] = "/tmp/open_tmpfile_mnt.XXXXXX";
    if (mkdtemp(mnt) != NULL && mount("open_tmpfile", mnt, "tmpfs", 0, "size=16m") == 0) {
        char sub[64];
        link_memory(mnt);
        snprintf(sub, sizeof(sub), "%s/dir", mnt);
        mkdir(sub, 0755);
        on(sub);
        where = "read-only";
        is("remount", R(mount("none", mnt, NULL, MS_REMOUNT | MS_BIND | MS_RDONLY, NULL)), 0);
        refused("open", OPEN(sub, O_TMPFILE | O_RDWR, 0600), EROFS);
        if (chdir("/") != 0)
            failures++;
        umount(mnt);
    }
    rmdir(mnt);
    if (chdir("/") != 0)
        failures++;
    rmdir(dir);
    where = "procfs";
    refused("open", OPEN("/proc", O_TMPFILE | O_RDWR, 0600), EOPNOTSUPP);
    if (failures != 0) {
        printf(NAME ": FAIL failures=%d\n", failures);
        return 1;
    }
    printf(NAME ": PASS\n");
    return 0;
}
