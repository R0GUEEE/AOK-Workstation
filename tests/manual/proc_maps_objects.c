// What /proc/<pid>/maps and smaps say each mapping is of. Linux gives the
// device and inode number of the file, which is how a reader (lsof, a
// debugger, needrestart, a crash reporter) tells one file from another when
// the name is gone or was reused. AOK printed "00:00 0" for every mapping.
// Shared memory with no file is one of the kernel's own: "/dev/zero (deleted)"
// for MAP_SHARED|MAP_ANONYMOUS and "/SYSV<key> (deleted)" for a System V
// segment, whose id is its inode number. Plain memory has no name, and its
// line ends in the space after the inode number. Checked on Linux 6.18.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define NAME "proc_maps_objects"

static int failures;
#define CHECK(ok, ...) do { \
    if (!(ok)) { \
        printf(NAME ": " __VA_ARGS__); \
        printf("\n"); \
        failures++; \
    } \
} while (0)

struct region {
    unsigned major, minor;
    unsigned long long ino, offset;
    char perms[5];
    char name[512];
    int column;     // where the name starts
    char last;      // the last character of a line with no name
};

// The line of `file` that starts at `addr`.
static int find(const char *file, const void *addr, struct region *r) {
    FILE *f = fopen(file, "r");
    if (f == NULL)
        return 0;
    char line[1024];
    int found = 0;
    while (!found && fgets(line, sizeof(line), f) != NULL) {
        unsigned long long start, end;
        int n = 0;
        if (sscanf(line, "%llx-%llx %4s %llx %x:%x %llu%n", &start, &end, r->perms, &r->offset,
                    &r->major, &r->minor, &r->ino, &n) != 7 || n == 0 || start != (unsigned long) addr)
            continue;
        line[strcspn(line, "\n")] = '\0';
        size_t len = strlen(line);
        r->last = line[len - 1];
        size_t at = (size_t) n + strspn(line + n, " ");
        r->column = (int) at;
        snprintf(r->name, sizeof(r->name), "%s", line + at);
        found = 1;
    }
    fclose(f);
    return found;
}

static void expect(const char *what, const void *addr, unsigned long long offset, const struct stat *st,
                   const char *name) {
    static const char *const files[] = {"/proc/self/maps", "/proc/self/smaps"};
    for (int i = 0; i < 2; i++) {
        struct region r;
        if (addr == MAP_FAILED || !find(files[i], addr, &r)) {
            CHECK(0, "%s: no line in %s", what, files[i]);
            continue;
        }
        if (st != NULL)
            CHECK(r.major == major(st->st_dev) && r.minor == minor(st->st_dev) && r.ino == st->st_ino,
                    "%s: %s says %02x:%02x %llu, wanted %02x:%02x %llu", what, files[i], r.major, r.minor, r.ino,
                    major(st->st_dev), minor(st->st_dev), (unsigned long long) st->st_ino);
        CHECK(r.offset == offset, "%s: %s says offset %llx, wanted %llx", what, files[i], r.offset, offset);
        CHECK(strcmp(r.name, name) == 0, "%s: %s names it \"%s\", wanted \"%s\"", what, files[i], r.name, name);
        if (name[0] != '\0')
            // A 32-bit program sees either, by its kernel.
            CHECK(r.column == 73 || (sizeof(long) == 4 && r.column == 49), "%s: %s has the name at column %d",
                    what, files[i], r.column);
        else
            CHECK(r.last == ' ', "%s: %s ends the line in '%c', not a space", what, files[i], r.last);
    }
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    size_t page = (size_t) sysconf(_SC_PAGESIZE);
    char path[] = "/tmp/proc_maps_objects.XXXXXX", gone[] = "/tmp/proc_maps objects.XXXXXX";
    int fd = mkstemp(path), fd2 = mkstemp(gone);
    if (fd < 0 || fd2 < 0 || ftruncate(fd, (off_t) (4 * page)) != 0 || ftruncate(fd2, (off_t) page) != 0) {
        printf(NAME ": FAIL setup: %s\n", strerror(errno));
        return 1;
    }
    struct stat st, st2;
    fstat(fd, &st);
    fstat(fd2, &st2);
    CHECK(st.st_ino != 0, "a file with inode number 0");

    void *shared = mmap(NULL, 2 * page, PROT_READ, MAP_SHARED, fd, (off_t) page);
    expect("a shared file mapping", shared, page, &st, path);
    char *private = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    expect("a private file mapping", private, 0, &st, path);
    // A page of it that was written is this process's own, and still the file's
    // mapping.
    private[page] = 1;
    expect("a private file mapping, one page written", private, 0, &st, path);

    void *deleted = mmap(NULL, page, PROT_READ, MAP_SHARED, fd2, 0);
    unlink(gone);
    char name[64];
    snprintf(name, sizeof(name), "%s (deleted)", gone);
    expect("a deleted file", deleted, 0, &st2, name);

    int mem = (int) syscall(SYS_memfd_create, "objects", 0);
    if (mem >= 0 && ftruncate(mem, (off_t) page) == 0) {
        struct stat mst;
        fstat(mem, &mst);
        expect("a memfd", mmap(NULL, page, PROT_READ, MAP_SHARED, mem, 0), 0, &mst, "/memfd:objects (deleted)");
    }

    struct region r;
    struct stat none;
    memset(&none, 0, sizeof(none));
    void *plain = mmap(NULL, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    expect("plain memory", plain, 0, &none, "");
    char *anon = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    expect("shared memory, untouched", anon, 0, NULL, "/dev/zero (deleted)");
    anon[0] = 1;
    expect("shared memory", anon, 0, NULL, "/dev/zero (deleted)");
    unsigned internal = 0;
    if (find("/proc/self/maps", anon, &r)) {
        CHECK(r.major == 0 && r.minor != 0, "shared memory is on device %02x:%02x", r.major, r.minor);
        internal = r.minor;
    }
    // One large enough that AOK only reserves it.
    size_t big = 64 << 20;
    expect("a large shared mapping", mmap(NULL, big, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0), 0,
            NULL, "/dev/zero (deleted)");

    int id = shmget(IPC_PRIVATE, page, 0600);
    key_t key = 0x5a000000 | (getpid() & 0xffff);
    int keyed = shmget(key, page, 0600 | IPC_CREAT | IPC_EXCL);
    if (id < 0 || keyed < 0) {
        CHECK(0, "shmget: %s", strerror(errno));
    } else {
        void *a = shmat(id, NULL, 0), *b = shmat(keyed, NULL, SHM_RDONLY);
        expect("a private segment", a, 0, NULL, "/SYSV00000000 (deleted)");
        snprintf(name, sizeof(name), "/SYSV%08x (deleted)", (unsigned) key);
        expect("a segment with a key", b, 0, NULL, name);
        if (find("/proc/self/maps", a, &r))
            CHECK(r.ino == (unsigned long long) id && r.minor == internal, "segment %d is on %02x:%02x, inode %llu",
                    id, r.major, r.minor, r.ino);
        if (find("/proc/self/maps", b, &r))
            CHECK(r.ino == (unsigned long long) keyed && strcmp(r.perms, "r--s") == 0, "segment %d is %s, inode %llu",
                    keyed, r.perms, r.ino);
    }
    if (id >= 0)
        shmctl(id, IPC_RMID, NULL);
    if (keyed >= 0)
        shmctl(keyed, IPC_RMID, NULL);

    // The program itself.
    struct stat exe;
    if (stat("/proc/self/exe", &exe) == 0) {
        FILE *f = fopen("/proc/self/maps", "r");
        char line[1024];
        int found = 0;
        while (f != NULL && fgets(line, sizeof(line), f) != NULL) {
            unsigned maj, min;
            unsigned long long ino;
            if (sscanf(line, "%*s %*s %*s %x:%x %llu", &maj, &min, &ino) == 3 && maj == major(exe.st_dev) &&
                    min == minor(exe.st_dev) && ino == exe.st_ino)
                found = 1;
        }
        if (f != NULL)
            fclose(f);
        CHECK(found, "no mapping of the program's own file");
    }
    unlink(path);
    if (failures != 0) {
        printf(NAME ": FAIL failures=%d\n", failures);
        return 1;
    }
    printf(NAME ": PASS\n");
    return 0;
}
