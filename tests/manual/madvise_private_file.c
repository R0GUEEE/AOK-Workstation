// MADV_DONTNEED on a private mapping of a file: what was written to it is
// dropped, and it shows the file again, as the file is now.
//
// AOK kept the written pages, so a program that used it to undo its changes (a
// linker with its output, a database with a private view) went on reading them.
//
// Verified on Linux 6.18: PASS.
#define _GNU_SOURCE
#include "test_common.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#define PG 4096

static char *map_private(int fd, int prot, int pages, off_t at) {
    char *p = mmap(NULL, pages * PG, prot, MAP_PRIVATE, fd, at);
    if (p == MAP_FAILED)
        {
        test_check(0, "mmap: %s", strerror(errno));
        exit(1);
    }
    return p;
}

static void file_case(const char *dir) {
    char path[128];
    snprintf(path, sizeof(path), "%s/madvise_private_file.%d", dir, (int) getpid());
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        test_logf("%s: %s, left out", dir, strerror(errno));
        return;
    }
    unlink(path);
    char page[PG];
    for (int i = 0; i < 8; i++) {
        memset(page, 'A' + i, PG);
        test_check_eq("write the file", write(fd, page, PG) == PG, 1);
    }

    // The whole of what was written, one page of it, and a page never written.
    char *p = map_private(fd, PROT_READ | PROT_WRITE, 6, PG);
    for (int i = 0; i < 5; i++)
        memset(p + i * PG, 'a' + i, PG);
    test_check_eq("DONTNEED one page", madvise(p + 2 * PG, PG, MADV_DONTNEED), 0);
    test_check_eq("that page is the file's", p[2 * PG], 'D');
    test_check_eq("to its last byte", p[3 * PG - 1], 'D');
    test_check_eq("the page before is kept", p[PG], 'b');
    test_check_eq("the page after is kept", p[3 * PG], 'd');
    test_check_eq("DONTNEED all", madvise(p, 6 * PG, MADV_DONTNEED), 0);
    for (int i = 0; i < 6; i++)
        test_check_eq("every page is the file's", p[i * PG + 7], 'B' + i);

    // It can be written again, and the file never saw any of it.
    memset(p, 'z', PG);
    test_check_eq("written again", p[5], 'z');
    test_check_eq("read the file", pread(fd, page, PG, PG) == PG, 1);
    test_check_eq("the file is as it was", page[5], 'B');

    // The file as it is now, not as it was mapped.
    memset(page, 'N', PG);
    test_check_eq("change the file", pwrite(fd, page, PG, PG) == PG, 1);
    test_check_eq("the written page hides it", p[5], 'z');
    test_check_eq("DONTNEED", madvise(p, PG, MADV_DONTNEED), 0);
    test_check_eq("the new contents", p[5], 'N');

    // A page written and then made read-only is dropped too, and stays so.
    memset(p + PG, 'y', PG);
    test_check_eq("mprotect", mprotect(p + PG, PG, PROT_READ), 0);
    test_check_eq("DONTNEED read-only", madvise(p + PG, PG, MADV_DONTNEED), 0);
    test_check_eq("read-only page is the file's", p[PG], 'C');
    int st = 0;
    pid_t kid = fork();
    if (kid == 0) {
        p[PG] = 1;
        _exit(0);
    }
    waitpid(kid, &st, 0);
    test_check_eq("and still read-only", WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV, 1);

    // A child drops its own copy, not its parent's.
    memset(p + 3 * PG, 'x', PG);
    kid = fork();
    if (kid == 0) {
        int bad = p[3 * PG] != 'x' || madvise(p + 3 * PG, PG, MADV_DONTNEED) != 0 ||
                p[3 * PG] != 'E';
        _exit(bad);
    }
    waitpid(kid, &st, 0);
    test_check_eq("a child's own", st, 0);
    test_check_eq("the parent's is kept", p[3 * PG], 'x');

    // A hole after it: the pages before are done, and it is ENOMEM.
    munmap(p + 5 * PG, PG);
    memset(p + 4 * PG, 'w', PG);
    test_check_errno("DONTNEED into a hole", madvise(p + 4 * PG, 2 * PG, MADV_DONTNEED), ENOMEM);
    test_check_eq("done up to the hole", p[4 * PG], 'F');

    // A locked page refuses.
    memset(p + 2 * PG, 'v', PG);
    if (mlock(p + 2 * PG, PG) == 0) {
        test_check_errno("DONTNEED locked", madvise(p + 2 * PG, PG, MADV_DONTNEED), EINVAL);
        test_check_eq("locked page is kept", p[2 * PG], 'v');
    }

    // A shared mapping keeps what was written: it is the file's.
    char *s = mmap(NULL, PG, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 7 * PG);
    if (s != MAP_FAILED) {
        memset(s, 'S', PG);
        test_check_eq("DONTNEED shared", madvise(s, PG, MADV_DONTNEED), 0);
        test_check_eq("a shared page is kept", s[9], 'S');
        munmap(s, PG);
    }
    munmap(p, 5 * PG);
    close(fd);
}

// Another thread reads the pages while they are written and dropped: it may see
// either, and nothing else.
static char *volatile seen;
static volatile int stop, odd;
static void *reader(void *arg) {
    (void) arg;
    while (!stop)
        for (int i = 0; i < 4; i++) {
            char c = seen[i * PG];
            if (c != 'F' && c != 'W')
                odd = 1;
        }
    return NULL;
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    file_case("/tmp");
    file_case("/dev/shm");
    file_case("/var/tmp");

    int fd = memfd_create("madvise_private_file", 0);
    char page[PG];
    memset(page, 'F', PG);
    for (int i = 0; i < 4; i++)
        test_check_eq("write the memfd", write(fd, page, PG) == PG, 1);
    seen = map_private(fd, PROT_READ | PROT_WRITE, 4, 0);
    pthread_t t;
    pthread_create(&t, NULL, reader, NULL);
    for (int n = 0; n < 500; n++) {
        for (int i = 0; i < 4; i++)
            seen[i * PG] = 'W';
        madvise(seen, 4 * PG, MADV_DONTNEED);
        if (seen[PG] != 'F')
            odd = 2;
    }
    stop = 1;
    pthread_join(t, NULL);
    test_check_eq("written and dropped beside a reader", odd, 0);
    return finish_suite("madvise_private_file");
}
