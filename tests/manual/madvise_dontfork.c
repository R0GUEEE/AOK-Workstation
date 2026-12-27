// madvise(MADV_DONTFORK): the memory is not in a forked child at all, and MADV_DOFORK puts that
// back. AOK-Workstation took the advice and gave the child the memory. For every kind of mapping,
// touched and not; what /proc says of it ("dc" in VmFlags); after mprotect, mremap and a second
// fork; a System V segment, which the child is then not attached to; sealed memory; and a
// neighbour, which is untouched. (Agrees with Linux 6.18.)
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include "test_common.h"

#define PG 4096ul
#define BIG (128ul << 20)

// In a child: is the page there? (mincore: ENOMEM where nothing is mapped.)
static int in_child(char *p) {
    pid_t pid = fork();
    if (pid == 0) {
        unsigned char v;
        _exit(mincore(p, PG, &v) == 0 ? 1 : errno == ENOMEM ? 0 : 2);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static void expect(const char *what, char *p, int there) {
    int got = in_child(p);
    test_logf("%s: in the child %d\n", what, got);
    test_check(got == there, "%s: in the child %d, wanted %d", what, got, there);
}
static void advise(const char *what, void *p, size_t len, int advice) {
    test_check(madvise(p, len, advice) == 0, "%s: madvise %d: %s", what, advice, strerror(errno));
}
static int has_flag(char *p, const char *flag) {
    char line[512];
    int inside = 0, found = -1;
    FILE *f = fopen("/proc/self/smaps", "r");
    while (f != NULL && fgets(line, sizeof(line), f) != NULL) {
        unsigned long from, to;
        if (sscanf(line, "%lx-%lx ", &from, &to) == 2 && strchr(line, '-') < strchr(line, ' '))
            inside = (unsigned long) p >= from && (unsigned long) p < to;
        else if (inside && strncmp(line, "VmFlags:", 8) == 0)
            found = strstr(line, flag) != NULL;
    }
    if (f != NULL)
        fclose(f);
    return found;
}
static void kind(const char *what, char *p, size_t len) {
    char name[96];
    if (!test_check(p != MAP_FAILED, "%s: mmap: %s", what, strerror(errno)))
        return;
    advise(what, p + PG, len - 2 * PG, MADV_DONTFORK);
    test_check(has_flag(p + PG, " dc") == 1 && has_flag(p, " dc") == 0, "%s: VmFlags", what);
    expect(what, p + PG, 0);
    snprintf(name, sizeof(name), "%s, the last page of it", what);
    expect(name, p + len - 2 * PG, 0);
    snprintf(name, sizeof(name), "%s, the page before", what);
    expect(name, p, 1);
    snprintf(name, sizeof(name), "%s, the page after", what);
    expect(name, p + len - PG, 1);
    test_check(mprotect(p, len, PROT_READ) == 0 && mprotect(p, len, PROT_READ | PROT_WRITE) == 0, "%s: mprotect", what);
    snprintf(name, sizeof(name), "%s, after mprotect", what);
    expect(name, p + PG, 0);
    advise(what, p, len, MADV_DOFORK);
    test_check(has_flag(p + PG, " dc") == 0, "%s: VmFlags after DOFORK", what);
    snprintf(name, sizeof(name), "%s, after DOFORK", what);
    expect(name, p + PG, 1);
    munmap(p, len);
}
static char *touched(char *p, size_t len) {
    for (size_t i = 0; p != MAP_FAILED && i < len; i += PG)
        p[i] = 'x';
    return p;
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(60);
    const int rw = PROT_READ | PROT_WRITE, priv = MAP_PRIVATE | MAP_ANONYMOUS, shared = MAP_SHARED | MAP_ANONYMOUS;
    char path[] = "/tmp/dontfork.XXXXXX";
    int fd = mkstemp(path);
    unlink(path);
    test_check(ftruncate(fd, 8 * PG) == 0, "ftruncate");
    kind("private", touched(mmap(NULL, 8 * PG, rw, priv, -1, 0), 8 * PG), 8 * PG);
    kind("private, not touched", mmap(NULL, 8 * PG, rw, priv, -1, 0), 8 * PG);
    kind("shared", touched(mmap(NULL, 8 * PG, rw, shared, -1, 0), 8 * PG), 8 * PG);
    kind("a file, shared", touched(mmap(NULL, 8 * PG, rw, MAP_SHARED, fd, 0), 8 * PG), 8 * PG);
    kind("a file, private", mmap(NULL, 8 * PG, rw, MAP_PRIVATE, fd, 0), 8 * PG);
    kind("large", mmap(NULL, BIG, rw, priv | MAP_NORESERVE, -1, 0), BIG);
    kind("large, shared", mmap(NULL, BIG, rw, shared | MAP_NORESERVE, -1, 0), BIG);

    // Moved and grown, it is the same mapping.
    char *p = touched(mmap(NULL, 4 * PG, rw, priv, -1, 0), 4 * PG);
    advise("mremap", p, 4 * PG, MADV_DONTFORK);
    char *q = mremap(p, 4 * PG, 16 * PG, MREMAP_MAYMOVE);
    test_check(q != MAP_FAILED, "mremap");
    expect("moved", q, 0);
    expect("what it grew by", q + 12 * PG, 0);
    // DONTNEED empties it and leaves the flag.
    advise("DONTNEED", q, 16 * PG, MADV_DONTNEED);
    expect("emptied", q, 0);
    munmap(q, 16 * PG);
    p = mmap(NULL, 4 * PG, rw, MAP_SHARED, fd, 0);
    advise("mremap of a file", p, 4 * PG, MADV_DONTFORK);
    q = mremap(p, 4 * PG, 8 * PG, MREMAP_MAYMOVE);
    expect("a file's growth", q + 6 * PG, 0);
    munmap(q, 8 * PG);

    // The hole is the child's to use, and its own child has no more of it.
    p = touched(mmap(NULL, 4 * PG, rw, priv, -1, 0), 4 * PG);
    advise("the hole", p, 4 * PG, MADV_DONTFORK);
    pid_t pid = fork();
    if (pid == 0) {
        if (mmap(p, PG, rw, priv | MAP_FIXED_NOREPLACE, -1, 0) != p || p[0] != 0)
            _exit(1);
        p[0] = 'y';
        if (in_child(p) != 1 || in_child(p + PG) != 0)
            _exit(2);
        *(volatile char *) (p + 2 * PG) = 1; // SIGSEGV
        _exit(3);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    test_check(WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV, "the hole in the child: status %#x", st);
    test_check(p[0] == 'x', "the parent's is its own");
    munmap(p, 4 * PG);

    int id = shmget(IPC_PRIVATE, 4 * PG, 0600);
    p = id < 0 ? (char *) -1 : shmat(id, NULL, 0);
    if (p != (char *) -1) {
        for (int keep = 0; keep < 2; keep++) {
            advise("a segment", p, 4 * PG, keep ? MADV_DOFORK : MADV_DONTFORK);
            struct shmid_ds ds;
            int go[2];
            test_check(pipe(go) == 0, "pipe");
            if ((pid = fork()) == 0) {
                char c;
                close(go[1]);
                _exit(read(go[0], &c, 1) != 0);
            }
            shmctl(id, IPC_STAT, &ds);
            test_check((int) ds.shm_nattch == 1 + keep, "attached to by %d, wanted %d", (int) ds.shm_nattch, 1 + keep);
            close(go[1]), close(go[0]);
            waitpid(pid, NULL, 0);
            shmctl(id, IPC_STAT, &ds);
            test_check((int) ds.shm_nattch == 1, "and then by %d", (int) ds.shm_nattch);
        }
        shmdt(p);
        shmctl(id, IPC_RMID, NULL);
    }

    // Sealed memory (mseal, 6.10): where the child has nothing, nothing is sealed.
    p = touched(mmap(NULL, 4 * PG, rw, priv, -1, 0), 4 * PG);
    advise("sealed", p + PG, 2 * PG, MADV_DONTFORK);
    if (sizeof(long) == 8 && syscall(462, p, 4 * PG, 0) == 0) {
        if ((pid = fork()) == 0) {
            if (mmap(p + PG, 2 * PG, rw, priv | MAP_FIXED, -1, 0) != p + PG)
                _exit(1);
            if (munmap(p, PG) == 0 || errno != EPERM || munmap(p + 3 * PG, PG) == 0)
                _exit(2);
            _exit(munmap(p + PG, 2 * PG) == 0 ? 0 : 3);
        }
        waitpid(pid, &st, 0);
        test_check(st == 0, "sealed memory's child: status %#x", st);
    }

    errno = 0;
    p = mmap(NULL, 3 * PG, rw, priv, -1, 0);
    munmap(p + PG, PG);
    test_check(madvise(p, 3 * PG, MADV_DONTFORK) < 0 && errno == ENOMEM, "a hole in the range: %s", strerror(errno));
    expect("past the hole", p + 2 * PG, 0);
    close(fd);
    return finish_suite("madvise_dontfork");
}
