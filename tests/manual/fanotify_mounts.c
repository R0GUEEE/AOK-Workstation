// fanotify's mount events (FAN_REPORT_MNT with FAN_MARK_MNTNS): a listener is
// told of each mount that is attached to a mount namespace, detached from it or
// moved in it, by the mount's unique ID. What is refused, and what every way to
// change a tree of mounts tells, is what Linux 6.18 gives (`fanotify_mounts -p`
// prints it).
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define REPORT_MNT 0x4000
#define NONBLOCK 2
#define ADD 1
#define REMOVE 2
#define FLUSH 0x80
#define MNTNS 0x110
#define IGNORED 0x20
#define ATTACH 0x01000000u
#define DETACH 0x02000000u
#define NS "/proc/self/ns/mnt"

#ifndef SYS_open_tree
#define SYS_open_tree 428
#endif
#ifndef SYS_move_mount
#define SYS_move_mount 429
#endif
#define TREE_CLONE 1
#define FROM_EMPTY 4
#define BENEATH 0x200

static int fails, group;
static bool print;

static int init(unsigned flags) {
    return (int) syscall(SYS_fanotify_init, flags, 0);
}
static int markat(int g, unsigned flags, uint64_t mask, int dir, const char *path) {
#if __SIZEOF_LONG__ == 4
    return (int) syscall(SYS_fanotify_mark, g, flags, (unsigned) mask, (unsigned) (mask >> 32), dir, path);
#else
    return (int) syscall(SYS_fanotify_mark, g, flags, mask, dir, path);
#endif
}
static int mark(int g, unsigned flags, uint64_t mask, const char *path) {
    return markat(g, flags, mask, AT_FDCWD, path);
}

static void is(int line, const char *what, long got, long want) {
    if (got < 0)
        got = -errno;
    if (got > 0)
        got = 0;
    if (print)
        printf("%4d %ld %s\n", line, got, what);
    else if (got != want) {
        printf("FAIL line %d: %s: %ld, not %ld\n", line, what, got, want);
        fails++;
    }
}
#define IS(call, want) is(__LINE__, #call, call, want)

// ---- the mounts, by the names they are given here ----

static struct { uint64_t id; char name[16]; } known[128];
static int nknown;

static uint64_t id_of(const char *path) {
    unsigned char sx[256] = {0};
    uint64_t id = 0;
    if (syscall(SYS_statx, AT_FDCWD, path, AT_SYMLINK_NOFOLLOW, 0x4000, sx) == 0)
        memcpy(&id, sx + 0x90, sizeof(id));
    else {
        // AOK's i386 has no statx.
        struct { unsigned bytes; int type; unsigned char id[128]; } h = {.bytes = sizeof(h.id)};
        syscall(SYS_name_to_handle_at, AT_FDCWD, path, &h, &id, 1);
    }
    return id;
}
static const char *name_of(uint64_t id) {
    for (int i = 0; i < nknown; i++)
        if (known[i].id == id)
            return known[i].name;
    return "?";
}
// The mount seen at `path` now is `name` from here on.
static void call_it(const char *path, const char *name) {
    uint64_t id = id_of(path);
    if (strcmp(name_of(id), "?") != 0 || nknown == 128)
        return;
    known[nknown].id = id;
    snprintf(known[nknown++].name, sizeof(known[0].name), "%s", name);
}

static int compare(const void *a, const void *b) {
    return strcmp(a, b);
}

// All that is told of what was done just now, one event after the other in no
// order: "+a" for a mount attached, "-a" detached, "=a" both.
static void told(int line, const char *what, long result, const char *want) {
    char events[64][40], all[2048] = "";
    int n = 0;
    // The mounts there were in it by the time it went are not counted.
    bool gone = strcmp(want, "gone") == 0;
    char buf[4096];
    ssize_t len;
    if (result < 0)
        snprintf(all, sizeof(all), "%s", strerror(errno));
    while ((len = read(group, buf, sizeof(buf))) > 0) {
        for (ssize_t at = 0; at < len && n < 64; n++) {
            struct { uint32_t len; uint8_t vers, reserved; uint16_t meta; uint64_t mask; int32_t fd, pid; } e;
            struct { uint8_t type, pad; uint16_t len; uint32_t zero; uint64_t id; } r;
            memcpy(&e, buf + at, sizeof(e));
            memcpy(&r, buf + at + e.meta, sizeof(r));
            bool good = e.len == sizeof(e) + sizeof(r) && e.meta == sizeof(e) && e.vers == 3 && e.fd == -1 &&
                r.type == 7 && r.pad == 0 && r.len == sizeof(r) && r.zero == 0;
            snprintf(events[n], sizeof(events[n]), "%s%s%s%s", good ? "" : "BAD", e.mask == ATTACH ? "+" :
                    e.mask == DETACH ? "-" : e.mask == (ATTACH | DETACH) ? "=" : "?", name_of(r.id),
                    e.pid == getpid() ? "" : e.pid == 0 ? "(0)" : "(other)");
            at += e.len;
            if (gone && n > 0 && strcmp(events[n], events[0]) == 0)
                n--;
        }
    }
    if (len < 0 && errno != EAGAIN)
        snprintf(all, sizeof(all), "read: %s", strerror(errno));
    qsort(events, (size_t) n, sizeof(events[0]), compare);
    for (int i = 0; i < n; i++) {
        if (all[0] != '\0')
            strcat(all, " ");
        strcat(all, events[i]);
    }
    if (gone && strcmp(all, "-?(other)") == 0)
        strcpy(all, "gone");
    if (print)
        printf("%4d %-28s \"%s\"\n", line, what, all);
    else if (strcmp(all, want) != 0) {
        printf("FAIL line %d: %s: told \"%s\", not \"%s\"\n", line, what, all, want);
        fails++;
    }
}
#define TOLD(what, call, want) told(__LINE__, what, call, want)

static int tmpfs(const char *at) {
    return mount("t", at, "tmpfs", 0, NULL);
}
// Mount one and name it, and say whether it went.
static int named(const char *at, const char *name) {
    int err = tmpfs(at);
    call_it(at, name);
    return err;
}
static int bound(const char *from, const char *at, unsigned long flags, const char *name) {
    int err = mount(from, at, NULL, MS_BIND | flags, NULL);
    call_it(at, name);
    return err;
}
static int moved(const char *from, const char *to, unsigned flags) {
    return (int) syscall(SYS_move_mount, AT_FDCWD, from, AT_FDCWD, to, flags);
}
static int flags_of(const char *at, unsigned long flags) {
    return mount(NULL, at, NULL, flags, NULL);
}
static int run(void (*child)(void)) {
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        child();
        fflush(stdout);
        _exit(fails != 0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (status != 0 && !print)
        fails++;
    return 0;
}

static void test_calls(void) {
    static const unsigned good[] = {0, 1, 2, 0x10, 0x20, 0x40, 0x80, 0x100};
    static const unsigned bad[] = {4, 8, 0x200, 0x400, 0xc00, 0x2000, 0x8000, 0x180};
    for (unsigned i = 0; i < sizeof(good) / sizeof(*good); i++) {
        int g = init(REPORT_MNT | good[i]);
        IS(g, 0);
        close(g);
    }
    for (unsigned i = 0; i < sizeof(bad) / sizeof(*bad); i++)
        IS(init(REPORT_MNT | bad[i]), -EINVAL);

    int g = init(REPORT_MNT | NONBLOCK), plain = init(NONBLOCK), fids = init(NONBLOCK | 0x200);
    int ns = open(NS, O_RDONLY), net = open("/proc/self/ns/net", O_RDONLY), file = open("/tmp", O_RDONLY);
    // These events are for these groups and these marks alone.
    IS(mark(plain, ADD | MNTNS, ATTACH, NS), -EINVAL);
    IS(mark(plain, ADD | MNTNS, 1, NS), -EINVAL);
    IS(mark(plain, ADD, ATTACH, "/tmp"), -EINVAL);
    IS(mark(fids, ADD | MNTNS, ATTACH, NS), -EINVAL);
    IS(mark(fids, ADD | 0x100, ATTACH, "/tmp"), -EINVAL);
    IS(mark(g, ADD, ATTACH, "/tmp"), -EINVAL);
    IS(mark(g, ADD, 0x20, "/tmp"), -EINVAL);
    IS(mark(g, ADD | 0x10, ATTACH, "/tmp"), -EINVAL);
    IS(mark(g, ADD | 0x100, ATTACH, "/tmp"), -EINVAL);
    IS(mark(g, ADD | MNTNS, ATTACH, "/tmp"), -EINVAL);
    IS(mark(g, ADD | MNTNS, ATTACH, "/none"), -ENOENT);
    IS(mark(g, ADD | MNTNS, ATTACH, "/proc/self/ns/net"), -EINVAL);
    IS(mark(g, ADD | MNTNS, ATTACH | 1, NS), -EINVAL);
    IS(mark(g, ADD | MNTNS, ATTACH | 0x40000000, NS), -EINVAL);
    IS(mark(g, ADD | MNTNS, ATTACH | 0x08000000, NS), -EINVAL);
    IS(mark(g, ADD | MNTNS, 0, NS), -EINVAL);
    IS(mark(g, ADD | MNTNS | 0x200, ATTACH, NS), -EINVAL);
    IS(mark(g, ADD | MNTNS | 8, ATTACH, NS), -ENOTDIR);
    IS(mark(g, ADD | MNTNS | 8, ATTACH, "/tmp"), -EINVAL);
    IS(mark(g, ADD | MNTNS | 4, ATTACH, NS), -EINVAL);
    IS(mark(g, ADD | MNTNS | 0x400, ATTACH, NS), -EINVAL);
    IS(markat(g, ADD | MNTNS, ATTACH, net, NULL), -EINVAL);
    IS(markat(g, ADD | MNTNS, ATTACH, file, NULL), -EINVAL);
    IS(markat(g, ADD | MNTNS, ATTACH, 999, NULL), -EBADF);
    IS(markat(g, REMOVE | MNTNS, ATTACH, ns, NULL), -ENOENT);
    IS(markat(g, ADD | MNTNS, ATTACH, ns, NULL), 0);
    IS(markat(g, REMOVE | MNTNS, DETACH, ns, NULL), 0);
    IS(markat(g, REMOVE | MNTNS, ATTACH, ns, NULL), 0);
    IS(markat(g, REMOVE | MNTNS, ATTACH, ns, NULL), -ENOENT);
    IS(mark(g, ADD | MNTNS | 0x440, DETACH, NS), 0);
    IS(mark(g, REMOVE | MNTNS | 0x440, DETACH, NS), 0);
    IS(mark(g, FLUSH | MNTNS, 0, NULL), 0);
    IS(mark(g, FLUSH, 0, NULL), -EINVAL);
    IS(mark(g, FLUSH | 0x10, 0, NULL), -EINVAL);
    IS(mark(plain, FLUSH | MNTNS, 0, NULL), -EINVAL);
    close(g); close(plain); close(fids); close(ns); close(net); close(file);
}

static void with_no_rights(void) {
    if (setgid(1000) < 0 || setuid(1000) < 0)
        return;
    int g = init(REPORT_MNT);
    IS(g, 0);
    IS(mark(g, ADD | MNTNS, ATTACH, NS), -EPERM);
    IS(mark(group, ADD | MNTNS, ATTACH, NS), -EPERM);
    IS(init(REPORT_MNT | 0x80), -EPERM);
    IS(init(REPORT_MNT | 0x10), -EPERM);
}

// Whoever may change a namespace may listen to it.
static void in_own_user_ns(void) {
    if (setgid(1000) < 0 || setuid(1000) < 0)
        return;
    int outer = open(NS, O_RDONLY);
    if (unshare(CLONE_NEWUSER | CLONE_NEWNS) < 0) {
        printf("%s: no user namespaces here (%s)\n", __func__, strerror(errno));
        return;
    }
    group = init(REPORT_MNT | NONBLOCK);
    IS(group, 0);
    IS(markat(group, ADD | MNTNS, ATTACH, outer, NULL), -EPERM);
    IS(mark(group, ADD | MNTNS, ATTACH | DETACH, NS), 0);
    TOLD("a mount in it", named("d", "u"), "+u");
}

static int to_child[2], to_parent[2];
static void wait_for(int fd) {
    char c;
    if (read(fd, &c, 1) != 1)
        _exit(9);
}
static void in_a_copy(void) {
    if (unshare(CLONE_NEWNS) < 0 || write(to_parent[1], "x", 1) != 1)
        _exit(9);
    wait_for(to_child[0]);
    if (tmpfs("e") < 0 || umount("e") < 0 || write(to_parent[1], "x", 1) != 1)
        _exit(9);
    wait_for(to_child[0]);
}

static void mounts_in_the_child(void) {
    if (tmpfs("d") < 0)
        _exit(9);
}

static void test_events(const char *base) {
    group = init(REPORT_MNT | NONBLOCK);
    IS(mark(group, ADD | MNTNS, ATTACH | DETACH, NS), 0);
    char line[256];
    snprintf(line, sizeof(line), "/proc/self/fdinfo/%d", group);
    FILE *f = fopen(line, "r");
    struct stat st = {0};
    stat(NS, &st);
    char want[128];
    snprintf(want, sizeof(want), "fanotify mnt_ns:%u mflags:0 mask:3000000 ignored_mask:0\n", (unsigned) st.st_ino);
    bool found = false;
    while (f != NULL && fgets(line, sizeof(line), f) != NULL) {
        found |= strcmp(line, want) == 0;
        if (print && strncmp(line, "fanotify", 8) == 0)
            printf("%s", line);
    }
    if (f != NULL)
        fclose(f);
    if (!found && !print) {
        printf("FAIL fdinfo has no \"%s\"", want);
        fails++;
    }

    struct pollfd p = {.fd = group, .events = POLLIN};
    IS(poll(&p, 1, 0) == 0 ? 0 : -1, 0);
    call_it(".", "top");
    TOLD("mount", named("a", "a"), "+a");
    TOLD("remount", mount(NULL, "a", NULL, MS_REMOUNT | MS_BIND | MS_NOSUID, NULL), "");
    TOLD("bind", bound("a", "b", 0, "b"), "+b");
    TOLD("move", mount("b", "c", NULL, MS_MOVE, NULL), "=b");
    IS(tmpfs("e"), 0);
    IS(poll(&p, 1, 0) == 1 && p.revents == POLLIN ? 0 : -1, 0);
    call_it("e", "e");
    // Not one of the two, though they are of one mount.
    TOLD("mount and unmount, unread", umount("e"), "+e -e");
    TOLD("umount", umount("c"), "-b");
    IS(mkdir("a/x", 0755), 0);
    IS(mkdir("a/y", 0755), 0);
    TOLD("mount in a mount", named("a/x", "ax"), "+ax");
    int err = bound("a", "b", MS_REC, "b2");
    call_it("b/x", "b2x");
    TOLD("rbind", err, "+b2 +b2x");
    TOLD("move with one below", mount("b", "c", NULL, MS_MOVE, NULL), "=b2");
    TOLD("umount of a busy one", umount("c"), strerror(EBUSY));
    TOLD("umount -l", umount2("c", MNT_DETACH), "-b2 -b2x");

    // One on top of another.
    TOLD("over it", named("a", "over"), "+over");
    TOLD("over that", named("a", "third"), "+third");
    TOLD("move the top", mount("a", "b", NULL, MS_MOVE, NULL), "=third");
    TOLD("and back", mount("b", "a", NULL, MS_MOVE, NULL), "=third");
    TOLD("off", umount("a"), "-third");
    TOLD("off again", umount("a"), "-over");
    IS(id_of("a/x") == 0 || strcmp(name_of(id_of("a/x")), "ax") != 0 ? -1 : 0, 0);

    // Peers.
    TOLD("shared", flags_of("a", MS_SHARED | MS_REC), "");
    TOLD("bind it", bound("a", "b", 0, "peer"), "+peer");
    err = named("a/y", "ay");
    call_it("b/y", "peery");
    TOLD("mount in a peer", err, "+ay +peery");
    TOLD("umount in a peer", umount("b/y"), "-ay -peery");
    TOLD("slave", flags_of("b", MS_SLAVE), "");
    err = named("a/y", "ay2");
    call_it("b/y", "slavey");
    TOLD("mount in the master", err, "+ay2 +slavey");
    TOLD("umount in the slave", umount("b/y"), "-slavey");
    TOLD("umount in the master", umount("a/y"), "-ay2");
    TOLD("umount the slave", umount("b"), "-peer");
    TOLD("private", flags_of("a", MS_PRIVATE | MS_REC), "");

    // In no namespace, until it is attached.
    int tree = (int) syscall(SYS_open_tree, AT_FDCWD, "a", TREE_CLONE | O_CLOEXEC);
    TOLD("a copy of a mount", tree, "");
    err = (int) syscall(SYS_move_mount, tree, "", AT_FDCWD, "d", FROM_EMPTY);
    call_it("d", "copy");
    TOLD("attached", err, "+copy");
    TOLD("closed", close(tree), "");
    TOLD("move_mount", moved("d", "e", 0), "=copy");
    TOLD("umount it", umount("e"), "-copy");
    tree = (int) syscall(SYS_open_tree, AT_FDCWD, "a", TREE_CLONE | O_CLOEXEC | 0x8000);
    TOLD("a copy of a tree", tree, "");
    TOLD("closed unattached", close(tree), "");
    // Under another, where the kernel has that (6.5; AOK does not).
    TOLD("to go under", named("d", "under"), "+under");
    TOLD("over it", named("e", "upper"), "+upper");
    if (moved("d", "e", BENEATH) == 0 || errno != EINVAL) {
        TOLD("beneath", 0, "=under");
        TOLD("off with the upper", umount("e"), "-upper");
        TOLD("off with the under", umount("e"), "-under");
    } else {
        IS(umount("d"), 0);
        IS(umount("e"), 0);
        TOLD("beneath is not here", 0, "-under -upper");
    }

    // Someone else in the namespace, and someone in a copy of it.
    err = run(mounts_in_the_child);
    call_it("d", "his");
    TOLD("another's", err, "+his(other)");
    TOLD("umount another's", umount("d"), "-his");
    if (pipe(to_child) < 0 || pipe(to_parent) < 0)
        return;
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        close(group);
        in_a_copy();
        _exit(0);
    }
    wait_for(to_parent[0]);
    TOLD("a copy of the namespace", 0, "");
    snprintf(line, sizeof(line), "/proc/%d/ns/mnt", (int) pid);
    IS(mark(group, ADD | MNTNS, DETACH, line), 0);
    IS(write(to_child[1], "x", 1) == 1 ? 0 : -1, 0);
    wait_for(to_parent[0]);
    char buf[4096];
    IS(read(group, buf, sizeof(buf)) == 40 ? 0 : -1, 0);
    TOLD("in the copy", named("d", "d"), "+d");
    // The namespace goes, and each of its mounts with it.
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    TOLD("the copy gone", 0, "gone");
    TOLD("umount after", umount("d"), "-d");

    // Only one of the two asked for, or one of them ignored.
    IS(mark(group, REMOVE | MNTNS, ATTACH, NS), 0);
    TOLD("only detached: mount", named("d", "d2"), "");
    TOLD("only detached: move", mount("d", "e", NULL, MS_MOVE, NULL), "-d2");
    TOLD("only detached: umount", umount("e"), "-d2");
    IS(mark(group, ADD | MNTNS, ATTACH, NS), 0);
    IS(mark(group, ADD | MNTNS | IGNORED, DETACH, NS), 0);
    TOLD("detached ignored: mount", named("d", "d3"), "+d3");
    TOLD("detached ignored: move", mount("d", "e", NULL, MS_MOVE, NULL), "+d3");
    TOLD("detached ignored: umount", umount("e"), "");
    IS(mark(group, REMOVE | MNTNS | IGNORED, DETACH, NS), 0);

    // Refused changes are none.
    TOLD("not mounted", mount("t", "a", "nosuchfs", 0, NULL), "No such device");
    TOLD("not there", tmpfs("none"), "No such file or directory");
    TOLD("not a mount", umount("b"), "Invalid argument");

    // A new root. A root that was never mounted (an initramfs's) cannot be
    // changed, so there it is changed in what is this one's first.
    call_it("/", "first");
    IS(mkdir("new", 0755), 0);
    TOLD("the new root", named("new", "root"), "+root");
    IS(mkdir("new/old", 0755), 0);
    err = (int) syscall(SYS_pivot_root, "new", "new/old");
    if (err == 0) {
        TOLD("pivot_root", 0, "=first =root");
        snprintf(line, sizeof(line), "/old%s/d", base);
    } else {
        IS(chroot("."), 0);
        TOLD("pivot_root", (int) syscall(SYS_pivot_root, "new", "new/old"), "=root =top");
        snprintf(line, sizeof(line), "/old/d");
    }
    IS(chdir("/"), 0);
    TOLD("a mount in the old one", named(line, "d4"), "+d4");
    TOLD("flush", mark(group, FLUSH | MNTNS, 0, NULL), "");
    TOLD("the old root off", umount2("old", MNT_DETACH), "");
    close(group);
}

static void whole(void) {
    char base[] = "/tmp/fanm.XXXXXX";
    if (unshare(CLONE_NEWNS) < 0 || mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) < 0 ||
            mkdtemp(base) == NULL || mount("fan", base, "tmpfs", 0, NULL) < 0 || chdir(base) < 0) {
        printf("FAIL a place in /tmp: %s\n", strerror(errno));
        fails++;
        return;
    }
    static const char *const dirs[] = {"a", "b", "c", "d", "e"};
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(*dirs); i++)
        mkdir(dirs[i], 0755);
    chmod(".", 0755);
    test_calls();
    group = init(REPORT_MNT);
    run(with_no_rights);
    close(group);
    run(in_own_user_ns);
    test_events(base);
}

int main(int argc, char **argv) {
    print = argc > 1 && strcmp(argv[1], "-p") == 0;
    if (syscall(SYS_fanotify_init, 0x80000000u, 0) < 0 && errno == ENOSYS) {
        printf("fanotify_mounts: SKIP (no fanotify)\n");
        return 0;
    }
    run(whole);
    int left = system("rmdir /tmp/fanm.* 2>/dev/null");
    (void) left;
    printf("fanotify_mounts: %s\n", fails == 0 ? "PASS" : "FAIL");
    return fails != 0;
}
