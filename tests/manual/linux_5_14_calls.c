// The small things Linux gained between 5.11 and 5.14 and AOK then lacked:
// madvise's MADV_POPULATE_READ and _WRITE, PTRACE_GET_RSEQ_CONFIGURATION,
// SO_PREFER_BUSY_POLL and SO_BUSY_POLL_BUDGET, SO_NETNS_COOKIE, and prctl's
// PR_SCHED_CORE; with madvise's checks of a length, which were short.
//
// Every value here was measured on Linux 6.18 (arm64) as root, and 6.12 (x86_64,
// i386) as an ordinary user.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "test_common.h"

#ifndef SYS_rseq
#if defined(__x86_64__)
#define SYS_rseq 334
#elif defined(__i386__)
#define SYS_rseq 386
#else
#define SYS_rseq 293
#endif
#endif

static void ck(const char *label, long got, long want) {
    if (got != want)
        failf(label, (uint64_t) got, 0, 0, (uint64_t) want, 0, 0);
    test_logf("  %-52s got=%-8ld want=%ld\n", label, got, want);
}
static long rc(long r) { return r < 0 ? -errno : r; }

static size_t page;

static int resident(char *p, int pages) {
    unsigned char v[64];
    int n = 0;
    if (mincore(p, pages * page, v) < 0)
        return -errno;
    for (int i = 0; i < pages; i++)
        n += v[i] & 1;
    return n;
}
static char *anon(int pages, int prot, int flags) {
    return mmap(NULL, pages * page, prot, flags | MAP_ANONYMOUS, -1, 0);
}

static void populate(int advice) {
    int write_ = advice == 23;
    test_logf("  -- %s\n", write_ ? "MADV_POPULATE_WRITE" : "MADV_POPULATE_READ");
    char *p = anon(16, 3, MAP_PRIVATE);
    ck("a private mapping", rc(madvise(p, 16 * page, advice)), 0);
    ck("  is all resident", resident(p, 16), 16);
    ck("no length", rc(madvise(p, 0, advice)), 0);
    ck("no page's start", rc(madvise(p + 1, page, advice)), -EINVAL);
    ck("part of a page", rc(madvise(p, 5, advice)), 0);
    p[0] = 'x';
    ck("again", rc(madvise(p, 16 * page, advice)), 0);
    ck("  changes nothing", p[0], 'x');
    munmap(p, 16 * page);

    p = anon(48, 3, MAP_PRIVATE);
    munmap(p + 16 * page, page);
    ck("a hole", rc(madvise(p, 48 * page, advice)), -ENOMEM);
    ck("  what is before it is there", resident(p, 16), 16);
    munmap(p, 48 * page);

    ck("only to be read", rc(madvise(anon(4, PROT_READ, MAP_PRIVATE), 4 * page, advice)), write_ ? -EINVAL : 0);
    ck("not to be used at all", rc(madvise(anon(4, 0, MAP_PRIVATE), 4 * page, advice)), -EINVAL);
    p = anon(4, 3, MAP_SHARED);
    ck("a shared mapping", rc(madvise(p, 4 * page, advice)), 0);
    ck("  is resident", resident(p, 4), 4);
    ck("a locked one", mlock(p, 4 * page) == 0 ? rc(madvise(p, 4 * page, advice)) : 0, 0);

    char name[] = "/tmp/populate-XXXXXX";
    int f = mkstemp(name);
    unlink(name);
    ck("a file of 5 bytes", write(f, "hello", 5), 5);
    p = mmap(NULL, 64 * page, 3, MAP_SHARED, f, 0);
    ck("  its first page", rc(madvise(p, page, advice)), 0);
    ck("  and those past its end", rc(madvise(p, 64 * page, advice)), -EFAULT);
    struct stat st;
    fstat(f, &st);
    ck("  which it does not grow for", (long) st.st_size, 5);
    ck("  and its bytes are its bytes", memcmp(p, "hello", 5), 0);
    munmap(p, 64 * page);
    p = mmap(NULL, page, 3, MAP_PRIVATE, f, 0);
    ck("a private mapping of it", rc(madvise(p, page, advice)), 0);
    ck("  reads the same", memcmp(p, "hello", 5), 0);
    ck("shared, only to be read", rc(madvise(mmap(NULL, page, 1, MAP_SHARED, f, 0), page, advice)), write_ ? -EINVAL : 0);
    close(f);

    p = anon(4, 3, MAP_PRIVATE);
    strcpy(p, "ours");
    pid_t child = fork();
    if (child == 0) {
        long r = rc(madvise(p, 4 * page, advice));
        int same = strcmp(p, "ours") == 0;
        p[0] = 'z';
        _exit(r == 0 && same ? 0 : 1);
    }
    int status = -1;
    waitpid(child, &status, 0);
    ck("a child's copy", status, 0);
    ck("  is its own", strcmp(p, "ours"), 0);
}

static void other_advice(void) {
    // A 64-bit kernel counts a 32-bit program's lengths in 64 bits, where they
    // do not go round: there it is the hole after this that is told.
    char *p = anon(4, 3, MAP_PRIVATE);
    munmap(p + 2 * page, 2 * page);
    long round = sizeof(long) == 8 ? -EINVAL : -ENOMEM;
    for (int advice = 22; advice <= 23; advice++) {
        ck("populating a length that rounds to nothing", rc(madvise(p, (size_t) -1, advice)), round);
        ck("  and one that goes round", rc(madvise(p, (size_t) 0 - page, advice)), round);
    }
    ck("MADV_WILLNEED of a length that rounds to nothing", rc(madvise(p, (size_t) -1, MADV_WILLNEED)), round);
    ck("  and of one that goes round", rc(madvise(p, (size_t) 0 - page, MADV_WILLNEED)), round);
}

struct conf { uint64_t pointer; uint32_t size, signature, flags, pad; };

static void rseq_configuration(void) {
    static char area[32] __attribute__((aligned(32)));
    for (int with = 0; with < 2; with++) {
        pid_t child = fork();
        if (child == 0) {
            // (glibc has registered one of its own already; -EINVAL then.)
            long r = with ? rc(syscall(SYS_rseq, area, 32, 0, 0x53053053)) : 0;
            ptrace(PTRACE_TRACEME, 0, 0, 0);
            raise(SIGSTOP);
            _exit(r == 0 ? 0 : 1);
        }
        int status;
        waitpid(child, &status, 0);
        struct conf c;
        memset(&c, 0xee, sizeof c);
        ck(with ? "a thread with an rseq area" : "a thread's rseq area", rc(ptrace(0x420f, child, sizeof c, &c)), 24);
        if (c.pointer == (uintptr_t) area) {
            ck("  its size", c.size, 32);
            ck("  its signature", c.signature, 0x53053053);
        } else {
            // None, or the C library's.
            ck("  none is all zeroes", c.pointer == 0 ? c.size | c.signature : 0, 0);
        }
        ck("  no flags", c.flags | c.pad, 0);
        memset(&c, 0xee, sizeof c);
        ck("  room for 8 bytes", rc(ptrace(0x420f, child, 8, &c)), 24);
        ck("  gets 8", c.size == 0xeeeeeeee && c.pointer != 0xeeeeeeeeeeeeeeee, 1);
        ck("  nowhere to put it", rc(ptrace(0x420f, child, 24, (void *) 8)), -EFAULT);
        kill(child, SIGKILL);
        waitpid(child, &status, 0);
    }
    struct conf c;
    ck("one that is not traced", rc(ptrace(0x420f, getpid(), sizeof c, &c)), -ESRCH);
}

static long get(int fd, int option, void *v, socklen_t size) {
    return rc(getsockopt(fd, SOL_SOCKET, option, v, &size));
}
static long set(int fd, int option, int v) {
    return rc(setsockopt(fd, SOL_SOCKET, option, &v, sizeof v));
}

static void sockets(void) {
    enum { PREFER = 69, BUDGET = 70, COOKIE = 71 };
    int s = socket(AF_INET, SOCK_DGRAM, 0), u = socket(AF_UNIX, SOCK_STREAM, 0), v = -1;
    uint64_t ours = 0, other = 0, big[2];
    ck("SO_NETNS_COOKIE", get(s, COOKIE, &ours, 8), 0);
    ck("  is not 0", ours != 0, 1);
    ck("  is a local socket's too", get(u, COOKIE, &other, 8) == 0 && other == ours, 1);
    ck("  in 4 bytes", get(s, COOKIE, big, 4), -EINVAL);
    ck("  in 16", get(s, COOKIE, big, 16), -EINVAL);
    ck("  is not to be set", set(s, COOKIE, 1), -ENOPROTOOPT);
    ck("SO_PREFER_BUSY_POLL is off", get(s, PREFER, &v, 4) == 0 && v == 0, 1);
    if (geteuid() != 0) {
        test_logf("  (the rest of the socket options need root)\n");
        return;
    }
    ck("  and can be on", set(s, PREFER, 7), 0);
    ck("  which is 1", get(s, PREFER, &v, 4) == 0 && v == 1, 1);
    ck("SO_BUSY_POLL_BUDGET", set(s, BUDGET, 64), 0);
    ck("  has no answer", get(s, BUDGET, &v, 4), -ENOPROTOOPT);
    ck("  of -1", set(s, BUDGET, -1), -EINVAL);
    ck("  of 65536", set(s, BUDGET, 65536), -EINVAL);

    pid_t child = fork();
    if (child == 0) {
        int bad = unshare(CLONE_NEWNET) != 0;
        int t = socket(AF_INET, SOCK_DGRAM, 0);
        bad += get(t, COOKIE, &other, 8) != 0 || other == ours || other == 0;
        bad += get(s, COOKIE, &other, 8) != 0 || other != ours;
        if (setresuid(65534, 65534, 65534) == 0) {
            t = socket(AF_UNIX, SOCK_DGRAM, 0);
            bad += set(t, PREFER, 1) != -EPERM || set(t, PREFER, 0) != 0 || set(t, BUDGET, 8) != -EPERM;
        }
        _exit(bad);
    }
    int status = -1;
    waitpid(child, &status, 0);
    ck("another network namespace, and an ordinary user", status, 0);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    page = (size_t) sysconf(_SC_PAGESIZE);
    populate(22);
    populate(23);
    other_advice();
    rseq_configuration();
    sockets();
    // Which one depends on the processor: ENODEV on one with a thread a core,
    // EINVAL from a kernel built without it.
    long r = rc(prctl(62, 0, 0, 0, 0));
    ck("PR_SCHED_CORE is known, or refused", r == -ENODEV || r == -EINVAL, 1);
    return finish_suite("linux_5_14_calls");
}
