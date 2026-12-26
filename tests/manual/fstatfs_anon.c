// What fstatfs(2) says a descriptor with no path is on.
//
//   Linux keeps pipes on pipefs, sockets on sockfs and namespaces on nsfs. AOK
//   said "anon_inodefs" for all of them, and systemd takes a descriptor for a
//   namespace only if it is on nsfs: `systemd-machine-id-setup --commit` ended
//   with "Failed to switch back to initial mount namespace: Structure needs
//   cleaning", and its unit failed at every first boot.
//
// Every value here was measured on Linux 6.18 (arm64).
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <sys/vfs.h>
#include <unistd.h>

#include "test_common.h"

static void ck(const char *label, unsigned long got, unsigned long want) {
    if (got != want)
        failf(label, got, 0, 0, want, 0, 0);
    test_logf("  %-44s got=%#-12lx want=%#lx\n", label, got, want);
}

static unsigned long type_of(int fd) {
    struct statfs st;
    memset(&st, 0, sizeof st);
    return fstatfs(fd, &st) < 0 ? 0 : (unsigned long) (unsigned) st.f_type;
}
static unsigned long type_at(const char *path) {
    struct statfs st;
    memset(&st, 0, sizeof st);
    return statfs(path, &st) < 0 ? 0 : (unsigned long) (unsigned) st.f_type;
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(30));
    enum { ANON = 0x09041934, PIPE = 0x50495045, SOCK = 0x534f434b, NS = 0x6e736673, TMP = 0x01021994 };
    int p[2], sv[2];
    ck("pipe", (unsigned long) pipe(p), 0);
    ck("a pipe's read end", type_of(p[0]), PIPE);
    ck("  and its write end", type_of(p[1]), PIPE);
    ck("socketpair", (unsigned long) socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
    ck("a socket", type_of(sv[0]), SOCK);
    int inet = socket(AF_INET, SOCK_DGRAM, 0);
    ck("an internet socket", type_of(inet), SOCK);
    static const char *const kinds[] = {"mnt", "net", "uts", "ipc", "pid", "user"};
    for (unsigned i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
        char path[64];
        snprintf(path, sizeof path, "/proc/self/ns/%s", kinds[i]);
        int fd = open(path, O_RDONLY);
        ck(path, type_of(fd), NS);
        ck("  by its path", type_at(path), NS);
        int handle = open(path, O_PATH);
        ck("  an O_PATH handle on it", type_of(handle), NS);
        struct stat st, sh;
        ck("  the same file", (unsigned long) (fstat(fd, &st) | fstat(handle, &sh) | (st.st_ino != sh.st_ino)), 0);
        close(handle);
        close(fd);
    }
    char link[64];
    snprintf(link, sizeof link, "/proc/self/fd/%d", p[0]);
    ck("a pipe by its /proc link", type_at(link), PIPE);
    snprintf(link, sizeof link, "/proc/self/fd/%d", sv[0]);
    ck("a socket by its /proc link", type_at(link), SOCK);
    ck("an eventfd", type_of(eventfd(0, 0)), ANON);
    ck("an epoll", type_of(epoll_create1(0)), ANON);
    ck("a timerfd", type_of(timerfd_create(CLOCK_MONOTONIC, 0)), ANON);
    ck("an inotify", type_of(inotify_init1(0)), ANON);
    ck("a memfd", type_of((int) syscall(SYS_memfd_create, "m", 0)), TMP);
    return finish_suite("fstatfs_anon");
}
