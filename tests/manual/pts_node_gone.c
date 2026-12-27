// A terminal's node in /dev/pts, asked about as the terminal goes.
//
// The name is gone once the other end is closed, but a handle opened on the
// node before that still answers, as for any file with no name left. Asking
// was an assertion in AOK, which ended every process: always through an O_PATH
// handle, and now and then for an open or a stat at the wrong moment.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "test_common.h"

static int make(char *path, size_t size) {
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    if (m < 0 || grantpt(m) < 0 || unlockpt(m) < 0 || ptsname_r(m, path, size) != 0)
        return -1;
    return m;
}

static volatile int stop;
static char last[64];
static void *asker(void *arg) {
    (void) arg;
    struct stat st;
    while (!stop) {
        stat(last, &st);
        int fd = open(last, O_PATH);
        if (fd >= 0) {
            fstat(fd, &st);
            close(fd);
        }
        fd = open(last, O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd >= 0)
            close(fd);
        chmod(last, 0600);
    }
    return NULL;
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    char path[64], again[64];
    int m = make(path, sizeof(path));
    test_check(m >= 0, "a terminal: %s", strerror(errno));
    chmod(path, 0640);
    int h = open(path, O_PATH);
    struct stat was, st;
    test_check(h >= 0 && fstat(h, &was) == 0 && S_ISCHR(was.st_mode), "a handle on it: %s", strerror(errno));
    close(m);
    errno = 0;
    test_check(stat(path, &st) < 0 && errno == ENOENT, "the name after the close: %s", strerror(errno));
    test_check(open(path, O_RDWR | O_NOCTTY) < 0 && errno == ENOENT, "opened after the close: %s", strerror(errno));
    memset(&st, 0, sizeof(st));
    test_check(fstat(h, &st) == 0, "the handle after the close: %s", strerror(errno));
    test_check(st.st_mode == was.st_mode && st.st_rdev == was.st_rdev && st.st_ino == was.st_ino && st.st_uid == was.st_uid,
            "the handle's node: mode %#o, was %#o", (unsigned) st.st_mode, (unsigned) was.st_mode);
    test_check(st.st_nlink == 0, "the handle's links: %d", (int) st.st_nlink);
    // The number is another's now, and the handle is not.
    m = make(again, sizeof(again));
    if (strcmp(path, again) == 0) {
        chmod(again, 0604);
        test_check(fstat(h, &st) == 0 && st.st_mode == was.st_mode, "the handle after its number went to another: mode %#o",
                (unsigned) st.st_mode);
    }
    close(h);

    // And a handle is no open: it makes nobody's controlling terminal.
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int fd = open(again, O_PATH);
        _exit(fd < 0 ? 2 : open("/dev/tty", O_RDWR) >= 0 ? 1 : errno == ENXIO ? 0 : 3);
    }
    int status = -1;
    waitpid(pid, &status, 0);
    test_check(status == 0, "a session leader's O_PATH handle on a terminal: status %#x", status);
    close(m);

    m = make(last, sizeof(last));
    close(m);
    pthread_t t[2];
    for (int i = 0; i < 2; i++)
        pthread_create(&t[i], NULL, asker, NULL);
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    int made = 0;
    do {
        m = make(again, sizeof(again));
        if (m >= 0) {
            made++;
            close(m);
        }
        clock_gettime(CLOCK_MONOTONIC, &b);
    } while (b.tv_sec - a.tv_sec < 2);
    stop = 1;
    for (int i = 0; i < 2; i++)
        pthread_join(t[i], NULL);
    test_check(made > 10, "terminals made while others asked: %d", made);
    return finish_suite("pts_node_gone");
}
