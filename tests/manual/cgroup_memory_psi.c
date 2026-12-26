// memory.high (throttle, never OOM), memory.min (OOM victim protection),
// memory.pressure and /proc/pressure/memory. Linux 6.18 semantics.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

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
static int put(const char *path, const char *s) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return errno;
    ssize_t n = write(fd, s, strlen(s));
    int err = n < 0 ? errno : 0;
    close(fd);
    return err;
}
static long field(const char *path, const char *key) {
    char *text = slurp(path);
    size_t len = strlen(key);
    for (char *line = text; line != NULL && *line != '\0'; line = strchr(line, '\n')) {
        line += *line == '\n';
        if (strncmp(line, key, len) == 0 && line[len] == ' ')
            return atol(line + len + 1);
    }
    return -1;
}

int main(void) {
    if (geteuid() != 0) { printf("cgroup_memory_psi: SKIP (needs root)\n"); return 0; }
    char mnt[128], cg[256], p[512];
    snprintf(mnt, sizeof(mnt), "/tmp/cgmpsi.%d", getpid());
    if (mkdir(mnt, 0755) < 0 || mount("cgroup2", mnt, "cgroup2", 0, NULL) < 0) {
        printf("cgroup_memory_psi: SKIP (cannot mount cgroup2: %s)\n", strerror(errno));
        return 0;
    }
    snprintf(cg, sizeof(cg), "%s/t", mnt);
    check(mkdir(cg, 0755) == 0, "create t");
    snprintf(p, sizeof(p), "%s/cgroup.subtree_control", mnt);
    check(put(p, "+memory") == 0, "enable +memory");
    snprintf(p, sizeof(p), "%s/memory.max", cg);
    check(put(p, "64M") == 0, "memory.max=64M");
    snprintf(p, sizeof(p), "%s/memory.high", cg);
    check(put(p, "8M") == 0, "memory.high=8M");
    check(strcmp(slurp(p), "8388608\n") == 0, "memory.high reads back");
    check(put(p, "max") == 0, "memory.high=max");
    check(strcmp(slurp(p), "max\n") == 0, "memory.high=max reads back");
    snprintf(p, sizeof(p), "%s/memory.min", cg);
    check(put(p, "1M") == 0, "memory.min=1M");
    check(strcmp(slurp(p), "1048576\n") == 0, "memory.min reads back");

    // Reporting-only cpu and io limits are deliberately absent.
    snprintf(p, sizeof(p), "%s/cpu.max", cg);
    check(access(p, F_OK) < 0, "no cpu.max");
    snprintf(p, sizeof(p), "%s/io.max", cg);
    check(access(p, F_OK) < 0, "no io.max");

    // PSI: memory.pressure and /proc/pressure/memory have Linux's shape.
    snprintf(p, sizeof(p), "%s/memory.pressure", cg);
    char *press = slurp(p);
    check(press != NULL && strstr(press, "some avg10=") && strstr(press, "full avg10="),
            "memory.pressure has some and full lines: %s", press ? press : "NULL");
    check(field(p, "some") >= 0, "memory.pressure total parses");
    press = slurp("/proc/pressure/memory");
    check(press != NULL && strstr(press, "some avg10=") && strstr(press, "full avg10="),
            "/proc/pressure/memory has some and full lines");

    umount(mnt);
    rmdir(cg);
    rmdir(mnt);
    printf(failures ? "cgroup_memory_psi: FAIL failures=%d\n" : "cgroup_memory_psi: all checks passed\n", failures);
    return failures != 0;
}
