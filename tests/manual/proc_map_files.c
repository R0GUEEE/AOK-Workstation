// /proc/<pid>/map_files: symlinks named "<start>-<end>" pointing at each
// file-backed mapping, with " (deleted)" once the file is unlinked.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static int failures;
#define check(cond, fmt, ...) do { \
    if (!(cond)) { failures++; fprintf(stderr, "FAIL: " fmt "\n", ##__VA_ARGS__); } \
} while (0)

static char *slurp(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    static char buf[8192];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n < 0) return NULL;
    buf[n] = '\0';
    return buf;
}

int main(void) {
    char path[256];
    snprintf(path, sizeof(path), "/tmp/proc_map_files.%d", getpid());
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) { perror("open"); return 1; }
    if (ftruncate(fd, 8192) < 0) { perror("ftruncate"); return 1; }
    char *p = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { perror("mmap"); return 1; }

    char *maps = slurp("/proc/self/maps");
    check(maps != NULL, "read /proc/self/maps");
    char range[64] = "";
    if (maps != NULL) {
        char *line = maps;
        while (line != NULL && *line != '\0') {
            char *end = strchr(line, '\n');
            if (end != NULL) *end = '\0';
            if (strstr(line, path) != NULL) {
                sscanf(line, "%63s", range);
                break;
            }
            line = end != NULL ? end + 1 : NULL;
        }
    }
    check(range[0] != '\0', "found mapping of %s in /proc/self/maps: %s", path, range);

    char link[300], target[300];
    snprintf(link, sizeof(link), "/proc/self/map_files/%s", range);
    ssize_t n = readlink(link, target, sizeof(target) - 1);
    if (n >= 0) target[n] = '\0';
    check(n >= 0 && strcmp(target, path) == 0,
            "map_files/%s -> %s (want %s)", range, n >= 0 ? target : strerror(errno), path);

    // Once unlinked, the symlink gains Linux's " (deleted)" suffix.
    unlink(path);
    n = readlink(link, target, sizeof(target) - 1);
    if (n >= 0) target[n] = '\0';
    char want[340];
    snprintf(want, sizeof(want), "%s (deleted)", path);
    check(n >= 0 && strcmp(target, want) == 0,
            "map_files/%s after unlink -> %s (want %s)", range, n >= 0 ? target : strerror(errno), want);

    munmap(p, 8192);
    close(fd);
    printf(failures ? "proc_map_files: FAIL failures=%d\n" : "proc_map_files: all checks passed\n", failures);
    return failures != 0;
}
