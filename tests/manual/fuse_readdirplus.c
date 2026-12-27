// READDIRPLUS on a FUSE mount: a listing whose entries come with their attributes, so that
// `ls -l` is one request and not one more for every file. That a daemon is offered it and
// asked for it only if it wants it, always or, in the adaptive mode libfuse asks for, for the
// start of a directory and where its names are being looked up; that what comes with a name is
// believed for as long as the daemon said; and that every reference in a reply is given back
// once. AOK asked for each file by itself.
//
// Speaks the raw protocol, so it needs no packages. Passes on Linux 6.12.
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "test_common.h"

enum { LOOKUP = 1, FORGET = 2, GETATTR = 3, INIT = 26, OPENDIR = 27, READDIR = 28, RELEASEDIR = 29, INTERRUPT = 36,
    DESTROY = 38, BATCH_FORGET = 42, READDIRPLUS = 44 };
#define DO_READDIRPLUS (1u << 13)
#define READDIRPLUS_AUTO (1u << 14)
#define FOREVER 1000000000ull
#define FILES 400
#define SMALL 2         // the node of a directory of ten
#define BIG 3           // and of one of FILES
#define FIRST 100       // their files

struct in_header { uint32_t len, opcode; uint64_t unique, nodeid; uint32_t uid, gid, pid, padding; };
struct out_header { uint32_t len; int32_t error; uint64_t unique; };
struct attr { uint64_t ino, size, blocks, atime, mtime, ctime; uint32_t atimensec, mtimensec, ctimensec,
    mode, nlink, uid, gid, rdev, blksize, flags; };
struct entry { uint64_t nodeid, generation, entry_valid, attr_valid; uint32_t entry_nsec, attr_nsec; struct attr attr; };
struct dirent_ { uint64_t ino, off; uint32_t namelen, type; };

static struct {
    uint32_t want;          // INIT flags to answer with
    uint64_t valid;
    int nameless;           // the plus entries say nothing of their files
    int slash;              // one name has a '/' in it
    int slow;               // READDIRPLUS takes a while
    volatile uint32_t offered;
    volatile int looked, asked, plain, plus, busy, over;
    volatile int64_t held[FIRST + 2 * FILES];
} *t;
static char root[] = "/tmp/fuseplus.XXXXXX";
static int dev;

static struct attr attr_of(uint64_t n) {
    struct attr a = {.ino = n, .nlink = 1, .blksize = 4096, .uid = getuid(), .gid = getgid(), .mode = S_IFREG | 0644, .size = n};
    if (n < FIRST) {
        a.mode = S_IFDIR | 0755;
        a.nlink = 2;
    }
    return a;
}
static struct entry entry_of(uint64_t n) {
    return (struct entry) {.nodeid = n, .entry_valid = t->valid, .attr_valid = t->valid, .attr = attr_of(n)};
}
static void answer(uint64_t unique, int error, const void *body, size_t len) {
    static char out[65536 + 64];
    struct out_header h = {(uint32_t) (sizeof(h) + len), error, unique};
    memcpy(out, &h, sizeof(h));
    if (len > 0)
        memcpy(out + sizeof(h), body, len);
    if (write(dev, out, h.len) < 0 && errno != ENOENT)
        _exit(3);
}
static void forget(uint64_t n, uint64_t count) {
    if ((t->held[n] -= (int64_t) count) < 0)
        t->over++;
}
// Entry `i` of a directory: ".", "..", then its files.
static uint64_t nth(uint64_t dir, uint64_t i, char *name) {
    uint64_t files = dir == SMALL ? 10 : dir == BIG ? FILES : 2;
    if (i < 2) {
        strcpy(name, i == 0 ? "." : "..");
        return i == 0 ? dir : 1;
    }
    if (i - 2 >= files)
        return 0;
    if (dir == 1) {
        strcpy(name, i == 2 ? "small" : "big");
        return i == 2 ? SMALL : BIG;
    }
    sprintf(name, t->slash && i == 7 ? "a/%03d" : "f%03d", (int) (i - 2));
    return FIRST + (dir == BIG ? FILES : 0) + i - 2;
}
static void list(struct in_header *in, uint64_t *arg, int plus) {
    static char out[65536];
    size_t room = ((uint32_t *) arg)[4], used = 0;
    uint64_t n;
    char name[32];
    if (room > sizeof(out))
        room = sizeof(out);
    if (plus && t->slow) {
        t->busy = 1;
        usleep(300000);
    }
    for (uint64_t i = arg[1]; (n = nth(in->nodeid, i, name)) != 0; i++) {
        size_t head = plus ? sizeof(struct entry) : 0, len = strlen(name), rec = (head + sizeof(struct dirent_) + len + 7) & ~7ul;
        if (used + rec > room)
            break;
        memset(out + used, 0, rec);
        if (plus) {
            struct entry e = entry_of(n);
            if (t->nameless)
                memset(&e, 0, sizeof(e));
            else if (i >= 2 && !(t->slash && i >= 7))
                t->held[n]++;   // not for "." and "..", nor from a bad one on
            memcpy(out + used, &e, sizeof(e));
        }
        struct dirent_ d = {n, i + 1, (uint32_t) len, n < FIRST ? DT_DIR : DT_REG};
        memcpy(out + used + head, &d, sizeof(d));
        memcpy(out + used + head + sizeof(d), name, len);
        used += rec;
    }
    answer(in->unique, 0, out, used);
}
static void serve(void) {
    static char buf[128 * 1024 + 8192];
    for (;;) {
        ssize_t len = read(dev, buf, sizeof(buf));
        if (len < 0 && (errno == EINTR || errno == ENOENT))
            continue;
        if (len < 0)
            _exit(0);
        struct in_header *in = (struct in_header *) buf;
        char *arg = buf + sizeof(*in), name[32];
        uint32_t *u = (uint32_t *) arg;
        uint64_t *q = (uint64_t *) arg, n = in->nodeid, i, child;
        switch (in->opcode) {
            case INIT: {
                uint32_t out[16] = {7, 31, u[2], t->want, 0, 65536};
                t->offered = u[3];
                answer(in->unique, 0, out, sizeof(out));
                break;
            }
            case LOOKUP:
                t->looked++;
                for (i = 2; (child = nth(n, i, name)) != 0 && strcmp(name, arg) != 0; i++)
                    ;
                if (child != 0) {
                    struct entry e = entry_of(child);
                    t->held[child]++;
                    answer(in->unique, 0, &e, sizeof(e));
                } else {
                    answer(in->unique, -ENOENT, NULL, 0);
                }
                break;
            case GETATTR: {
                struct { uint64_t valid; uint32_t nsec, dummy; struct attr attr; } out = {t->valid, 0, 0, attr_of(n)};
                t->asked += n >= FIRST;
                answer(in->unique, 0, &out, sizeof(out));
                break;
            }
            case OPENDIR: {
                uint64_t out[2] = {0, 0};
                answer(in->unique, 0, out, sizeof(out));
                break;
            }
            case READDIR:
                t->plain++;
                list(in, q, 0);
                break;
            case READDIRPLUS:
                t->plus++;
                list(in, q, 1);
                break;
            case RELEASEDIR:
                answer(in->unique, 0, NULL, 0);
                break;
            case FORGET:
                forget(n, q[0]);
                break;
            case BATCH_FORGET:
                for (i = 0; i < u[0]; i++)
                    forget(q[1 + 2 * i], q[2 + 2 * i]);
                break;
            case INTERRUPT: case DESTROY:
                break;
            default:
                answer(in->unique, -ENOSYS, NULL, 0);
        }
    }
}

static pid_t start(uint32_t want, uint64_t valid) {
    char options[128];
    dev = open("/dev/fuse", O_RDWR | O_CLOEXEC);
    snprintf(options, sizeof(options), "fd=%d,rootmode=40000,user_id=%d,group_id=%d", dev, (int) getuid(), (int) getgid());
    if (dev < 0 || mount("fuse_plus", root, "fuse", 0, options) < 0)
        return -1;
    memset(t, 0, sizeof(*t));
    t->want = want;
    t->valid = valid;
    pid_t pid = fork();
    if (pid == 0)
        serve();
    return pid;
}
static void stop(pid_t pid) {
    test_check_eq("no FORGET of more than was handed out", t->over, 0);
    test_check_eq("umount", umount(root), 0);
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    close(dev);
}
static void zero(void) {
    t->looked = t->asked = t->plain = t->plus = 0;
}
// Lists a directory, then with `each` asks for every file in it. The files right, or -1.
static int walk(const char *dir, int each) {
    char path[128], names[FILES + 8][32];
    int count = 0, right = 0;
    snprintf(path, sizeof(path), "%s/%s", root, dir);
    DIR *d = opendir(path);
    if (d == NULL)
        return -1;
    struct dirent *e;
    errno = 0;
    while ((e = readdir(d)) != NULL && count < FILES + 8)
        if (e->d_name[0] != '.')
            snprintf(names[count++], sizeof(names[0]), "%.31s", e->d_name);
    int err = errno;
    closedir(d);
    if (err != 0) {
        errno = err;
        return -1;
    }
    for (int i = 0; i < count; i++) {
        struct stat st;
        char file[160];
        snprintf(file, sizeof(file), "%s/%.31s", path, names[i]);
        uint64_t n = FIRST + (strcmp(dir, "big") == 0 ? FILES : 0) + (uint64_t) atoi(names[i] + 1);
        right += !each || (lstat(file, &st) == 0 && st.st_size == (off_t) n && st.st_ino == n);
    }
    return right;
}
static int say(const char *what, int right, int want) {
    test_logf("%s: %d right; %d plus, %d plain, %d lookups, %d getattrs\n", what, right, t->plus, t->plain, t->looked, t->asked);
    test_check_eq(what, right, want);
    return right == want;
}
// Takes every name of the files away, and waits for what they held to come back.
static int64_t left(uint64_t dir) {
    char name[32];
    for (uint64_t i = 2; nth(dir, i, name) != 0; i++) {
        struct { struct out_header h; uint64_t parent; uint32_t len, flags; char name[32]; } note =
            {{(uint32_t) (32 + strlen(name) + 1), 3, 0}, dir, (uint32_t) strlen(name), 0, ""};
        strcpy(note.name, name);
        if (write(dev, &note, note.h.len) < 0 && errno != ENOENT)
            test_check(0, "tell of %s: %s", name, strerror(errno));
    }
    int64_t sum = 0;
    for (int tries = 0; tries < 200; tries++) {
        sum = 0;
        for (int n = 0; n < FILES; n++)
            sum += t->held[FIRST + (dir == BIG ? FILES : 0) + n];
        if (sum == 0)
            break;
        usleep(10000);
    }
    return sum;
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    if (geteuid() != 0 || access("/dev/fuse", F_OK) != 0) {
        printf("fuse_readdirplus: SKIP (needs root and /dev/fuse)\n");
        return 77;
    }
    t = mmap(NULL, sizeof(*t), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (t == MAP_FAILED || mkdtemp(root) == NULL)
        return 1;
    pid_t pid = start(0, FOREVER);
    if (pid < 0) {
        printf("fuse_readdirplus: SKIP (mount: %s)\n", strerror(errno));
        rmdir(root);
        return 77;
    }
    // A daemon that does not want it.
    say("a daemon without it", walk("small", 1), 10);
    test_check((t->offered & (DO_READDIRPLUS | READDIRPLUS_AUTO)) == (DO_READDIRPLUS | READDIRPLUS_AUTO), "offered: %#x", t->offered);
    test_check(t->plus == 0 && t->plain > 0 && t->looked >= 10, "without it: %d plus", t->plus);
    stop(pid);

    // One that always does.
    pid = start(DO_READDIRPLUS, FOREVER);
    walk("big", 0), walk("small", 0);
    zero();
    say("always", walk("big", 1), FILES);
    test_check(t->plain == 0 && t->plus > 1, "always: %d plus, %d plain", t->plus, t->plain);
    test_check(t->looked == 0 && t->asked == 0, "always: %d lookups, %d getattrs", t->looked, t->asked);
    test_check_eq("references left", left(BIG) + left(SMALL), 0);
    // A name that has a '/' in it ends the listing.
    t->slash = 1;
    int bad = walk("small", 0);
    test_check(bad < 0 && errno == EIO, "a name with a slash: %d %s", bad, strerror(errno));
    t->slash = 0;
    // One that says nothing of a file is only its name.
    left(SMALL), left(BIG);
    t->nameless = 1;
    zero();
    say("entries with no file", walk("small", 1), 10);
    test_check(t->looked == 10, "entries with no file: %d lookups", t->looked);
    t->nameless = 0;
    // Whoever asked is killed before the answer.
    left(SMALL);
    t->busy = 0;
    t->slow = 1;
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        walk("small", 0);
        _exit(0);
    }
    for (int i = 0; i < 300 && !t->busy; i++)
        usleep(10000);
    test_check(t->busy, "a slow listing was asked for");
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    t->slow = 0;
    zero();
    say("after it", walk("small", 1), 10);
    test_check_eq("references left after a killed one", left(SMALL), 0);
    stop(pid);

    // The adaptive mode.
    pid = start(DO_READDIRPLUS | READDIRPLUS_AUTO, FOREVER);
    walk("", 0);
    zero();
    say("adaptive, a small one", walk("small", 1), 10);
    test_check(t->plus > 0 && t->looked == 0 && t->asked == 0, "adaptive: %d plus, %d lookups, %d getattrs", t->plus, t->looked, t->asked);
    zero();
    say("adaptive, names alone", walk("big", 0), FILES);
    test_check(t->plus == 1 && t->plain > 0, "names alone: %d plus, %d plain", t->plus, t->plain);
    stop(pid);

    // Not believed: asked for again.
    pid = start(DO_READDIRPLUS, 0);
    walk("small", 0);
    zero();
    say("not to be believed", walk("small", 1), 10);
    test_check(t->looked + t->asked >= 10, "not to be believed: %d lookups, %d getattrs", t->looked, t->asked);
    stop(pid);

    rmdir(root);
    return finish_suite("fuse_readdirplus");
}
