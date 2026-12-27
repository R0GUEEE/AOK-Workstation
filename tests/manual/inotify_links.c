// A watch is on the file, whichever of its names it was asked for by.
//
// AOK kept a watch by the name, so what was done through another hard link was
// never told, and watching both links gave two watches where Linux gives one.
// Passes on Linux 6.18.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#include "test_common.h"

static int in;

static void check(int cond, const char *fmt, ...) {
    va_list args;
    if (cond)
        return;
    printf("FAIL: ");
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    printf("\n");
    failures_total++;
}

static void make(const char *name) {
    int fd = open(name, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0 || write(fd, "x", 1) != 1) {
        perror(name);
        exit(1);
    }
    close(fd);
}

// The masks of the events waiting for `wd`, all put together.
static unsigned heard(int wd) {
    char buf[8192] __attribute__((aligned(8)));
    unsigned all = 0;
    ssize_t n;
    while ((n = read(in, buf, sizeof(buf))) > 0) {
        for (char *p = buf; p < buf + n;) {
            struct inotify_event *e = (struct inotify_event *) p;
            if (e->wd == wd)
                all |= e->mask;
            p += sizeof(*e) + e->len;
        }
    }
    return all;
}

static void expect(int wd, unsigned want, const char *what) {
    unsigned got = heard(wd);
    check(got == want, "%s: heard %#x, not %#x", what, got, want);
}

static void run(const char *base) {
    char dir[128];
    snprintf(dir, sizeof(dir), "%s/inotify_links.XXXXXX", base);
    if (mkdtemp(dir) == NULL || chdir(dir) != 0) {
        printf("no %s to try\n", base);
        return;
    }
    in = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    make("a");
    link("a", "b");
    make("other");

    int wd = inotify_add_watch(in, "a", IN_ALL_EVENTS);
    check(inotify_add_watch(in, "b", IN_ALL_EVENTS) == wd, "%s: the other link is the same watch", base);
    check(inotify_add_watch(in, "b", IN_ALL_EVENTS | IN_MASK_CREATE) < 0 && errno == EEXIST,
          "%s: IN_MASK_CREATE through the other link", base);
    check(inotify_add_watch(in, "other", IN_ALL_EVENTS) != wd, "%s: another file is another watch", base);
    heard(wd);

    int fd = open("b", O_WRONLY);
    expect(wd, IN_OPEN, "open by the other link");
    check(write(fd, "yy", 2) == 2, "write");
    expect(wd, IN_MODIFY, "write by the other link");
    close(fd);
    expect(wd, IN_CLOSE_WRITE, "close by the other link");
    chmod("b", 0600);
    expect(wd, IN_ATTRIB, "chmod by the other link");
    truncate("b", 0);
    expect(wd, IN_MODIFY, "truncate by the other link");
    link("b", "c");
    expect(wd, IN_ATTRIB, "a third link, made from the other");
    rename("c", "d");
    expect(wd, IN_MOVE_SELF, "rename of another link");
    unlink("d");
    expect(wd, IN_ATTRIB, "unlink of another link");
    chmod("other", 0600);
    expect(wd, 0, "another file altogether");

    // The name it was watched by goes, and comes back as something else.
    unlink("a");
    expect(wd, IN_ATTRIB, "unlink of its own name");
    make("a");
    expect(wd, 0, "a new file under the old name");
    chmod("b", 0644);
    expect(wd, IN_ATTRIB, "chmod after its own name went");
    unlink("b");
    expect(wd, IN_ATTRIB | IN_DELETE_SELF | IN_IGNORED, "unlink of the last link");

    // The last link goes by being renamed over.
    make("e");
    link("e", "f");
    wd = inotify_add_watch(in, "e", IN_ALL_EVENTS);
    rename("a", "f");
    expect(wd, IN_ATTRIB, "another link replaced");
    make("g");
    rename("g", "e");
    expect(wd, IN_ATTRIB | IN_DELETE_SELF | IN_IGNORED, "the last link replaced");

    // Open and without a name, and then closed.
    make("h");
    link("h", "i");
    wd = inotify_add_watch(in, "i", IN_ALL_EVENTS);
    fd = open("h", O_RDWR);
    unlink("i");
    unlink("h");    // the one it was opened by goes last: Linux says it is gone at once if not
    heard(wd);
    fchmod(fd, 0600);
    expect(wd, IN_ATTRIB, "fchmod of a file with no name");
    close(fd);
    expect(wd, IN_CLOSE_WRITE | IN_DELETE_SELF | IN_IGNORED, "close of a file with no name");

    close(in);
    unlink("e");
    unlink("f");
    unlink("other");
    if (chdir("/") == 0)
        rmdir(dir);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    run("/tmp");
    run("/dev/shm");
    run("/var/tmp");
    return finish_suite("inotify_links");
}
