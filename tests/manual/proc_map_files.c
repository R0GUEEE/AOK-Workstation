// /proc/PID/map_files: a link for each mapping of a file, named by its
// addresses. Any process that may look at the other may read one; following it
// is the administrator's, and reaches the file when its name is gone.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "test_common.h"

static char *entry(char *buf, const void *start, size_t len) {
    sprintf(buf, "/proc/self/map_files/%lx-%lx", (unsigned long) start, (unsigned long) start + len);
    return buf;
}

static int open_err(const char *path, int flags) {
    int fd = open(path, flags);
    if (fd < 0)
        return errno;
    close(fd);
    return 0;
}

// Every mapping of a file that maps lists has its link, and no link is of
// anything else.
static void check_all(void) {
    char line[PATH_MAX + 200], link[128], got[PATH_MAX];
    FILE *f = fopen("/proc/self/maps", "r");
    int files = 0, missing = 0, wrong = 0;
    while (f != NULL && fgets(line, sizeof(line), f) != NULL) {
        unsigned long start, end;
        char *path = strchr(line, '/');
        if (path == NULL || sscanf(line, "%lx-%lx", &start, &end) != 2)
            continue;
        path[strcspn(path, "\n")] = '\0';
        files++;
        sprintf(link, "/proc/self/map_files/%lx-%lx", start, end);
        ssize_t n = readlink(link, got, sizeof(got) - 1);
        if (n < 0) {
            missing++;
            printf("  no link for %s (%s)\n", line, strerror(errno));
            continue;
        }
        got[n] = '\0';
        if (strcmp(got, path) != 0) {
            wrong++;
            printf("  %s: %s, maps says %s\n", link, got, path);
        }
    }
    if (f != NULL)
        fclose(f);
    int links = 0;
    DIR *d = opendir("/proc/self/map_files");
    struct dirent *de;
    while (d != NULL && (de = readdir(d)) != NULL)
        links += de->d_name[0] != '.' && (de->d_type == DT_LNK || de->d_type == DT_UNKNOWN);
    if (d != NULL)
        closedir(d);
    test_check(files >= 3 && missing == 0 && wrong == 0, "a link for each of %d mapped files (%d missing, %d wrong)",
            files, missing, wrong);
    test_check(links == files, "%d links listed for %d mapped files", links, files);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    long page = sysconf(_SC_PAGESIZE);
    char name[] = "/tmp/map_files.XXXXXX", buf[128], got[PATH_MAX];
    int fd = mkstemp(name);
    char *data = calloc(3, page);
    memset(data, 'a', page);
    memset(data + page, 'b', page);
    test_check(fd >= 0 && write(fd, data, 3 * page) == 3 * page, "a file of three pages");
    int rd = open(name, O_RDONLY);
    // A page of anonymous memory on each side, so nothing joins them.
    char *room = mmap(NULL, 8 * page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    char *rw = mmap(room + page, 2 * page, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0);
    char *ro = mmap(room + 5 * page, page, PROT_READ, MAP_PRIVATE | MAP_FIXED, rd, page);
    test_check(rw == room + page && ro == room + 5 * page && ro[0] == 'b', "mapped twice");

    struct stat dir, st, file;
    test_check(stat("/proc/self/map_files", &dir) == 0 && S_ISDIR(dir.st_mode) && (dir.st_mode & 0777) == 0500,
            "the directory's mode %o", (unsigned) dir.st_mode);
    check_all();
    fstat(fd, &file);
    test_check(lstat(entry(buf, rw, 2 * page), &st) == 0 && st.st_mode == (S_IFLNK | 0600), "a writable file's link %o",
            (unsigned) st.st_mode);
    test_check(lstat(entry(buf, ro, page), &st) == 0 && st.st_mode == (S_IFLNK | 0400), "a readable file's link %o",
            (unsigned) st.st_mode);

    // Only the whole mapping's name, spelled as it is listed.
    test_check(readlink(entry(buf, rw, page), got, sizeof(got)) < 0 && errno == ENOENT, "half a mapping: %s", strerror(errno));
    test_check(readlink(entry(buf, room, page), got, sizeof(got)) < 0 && errno == ENOENT, "anonymous memory: %s",
            strerror(errno));
    sprintf(buf, "/proc/self/map_files/0%lx-%lx", (unsigned long) rw, (unsigned long) rw + 2 * page);
    test_check(readlink(buf, got, sizeof(got)) < 0 && errno == ENOENT, "a zero in front: %s", strerror(errno));
    sprintf(buf, "/proc/self/task/%d/map_files", getpid());
    test_check(access(buf, F_OK) < 0 && errno == ENOENT, "a thread has none: %s", strerror(errno));

    if (geteuid() == 0) {
        entry(buf, rw, 2 * page);
        test_check(stat(buf, &st) == 0 && st.st_ino == file.st_ino && st.st_size == file.st_size, "stat reaches the file");
        int again = open(entry(buf, ro, page), O_RDWR);
        char c = 0;
        test_check(again >= 0 && read(again, &c, 1) == 1 && c == 'a', "opened for writing too, at its start: %c", c);
        close(again);
        test_check(open_err(buf, O_RDONLY | O_NOFOLLOW) == ELOOP, "O_NOFOLLOW");
        // One page written privately is still the file's mapping.
        unlink(name);
        ssize_t n = readlink(buf, got, sizeof(got) - 1);
        got[n > 0 ? n : 0] = '\0';
        test_check(n > 10 && strcmp(got + n - 10, " (deleted)") == 0, "with its name gone: %s", got);
        again = open(buf, O_RDONLY);
        test_check(again >= 0 && fstat(again, &st) == 0 && st.st_ino == file.st_ino, "and still opened: %s",
                again < 0 ? strerror(errno) : "it is");
        close(again);

        // Split by mprotect, each part has its own.
        mprotect(rw + page, page, PROT_READ);
        test_check(readlink(entry(buf, rw, 2 * page), got, sizeof(got)) < 0 && errno == ENOENT, "gone once split");
        test_check(readlink(entry(buf, rw, page), got, sizeof(got)) > 0 &&
                readlink(entry(buf, rw + page, page), got, sizeof(got)) > 0, "a link for each part");

        pid_t parent = getpid();
        pid_t pid = fork();
        if (pid == 0) {
            int bad = 0;
            if (setgid(1234) != 0 || setuid(1234) != 0)
                _exit(99);
            prctl(PR_SET_DUMPABLE, 1);
            bad |= readlink(entry(buf, ro, page), got, sizeof(got)) > 0 ? 0 : 1;
            bad |= open_err(buf, O_RDONLY) == EPERM ? 0 : 2;
            bad |= stat(buf, &st) < 0 && errno == EPERM ? 0 : 4;
            sprintf(buf, "/proc/%d/map_files/%lx-%lx", (int) parent, (unsigned long) ro, (unsigned long) ro + page);
            bad |= readlink(buf, got, sizeof(got)) < 0 && errno == EACCES ? 0 : 8;
            sprintf(buf, "/proc/%d/map_files", (int) parent);
            bad |= open_err(buf, O_RDONLY | O_DIRECTORY) == EACCES ? 0 : 16;
            _exit(bad);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        test_check(status == 0, "another user reads its own, follows none and sees no one else's: %#x", status);
    }
    munmap(ro, page);
    test_check(readlink(entry(buf, ro, page), got, sizeof(got)) < 0 && errno == ENOENT, "gone once unmapped");
    unlink(name);
    return finish_suite("proc_map_files");
}
