// open(2) with bits that are no flag, or no permission. Linux drops them in
// open and openat, and openat2 refuses them.
//
// AOK kept them, and one was its own mark for an open that has been checked
// already: with 1 << 30 any user opened any file, whatever its mode. Written
// against Linux 6.18.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "test_common.h"

#define KNOWN 0x7fffc3u     // the bits that are flags, on every architecture

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(20));
    char secret[64], plain[64];
    snprintf(secret, sizeof(secret), "/tmp/open_flag_bits.%d", getpid());
    snprintf(plain, sizeof(plain), "/tmp/open_flag_bits.%d.p", getpid());
    close(open(secret, O_WRONLY | O_CREAT | O_EXCL, 0600));
    close(open(plain, O_WRONLY | O_CREAT | O_EXCL, 0644));
    chmod(secret, 0);
    if (geteuid() == 0 && setegid(1000) == 0 && seteuid(1000) != 0)
        test_check(0, "seteuid: %s", strerror(errno));

    int base = (int) syscall(SYS_openat, AT_FDCWD, plain, O_RDONLY);     // libc adds O_LARGEFILE on i386
    int base_flags = fcntl(base, F_GETFL);
    close(base);
    for (int bit = 0; bit < 32; bit++) {
        unsigned flag = 1u << bit;
        if (flag & KNOWN)
            continue;
        errno = 0;
        int fd = (int) syscall(SYS_openat, AT_FDCWD, secret, flag);
        test_check(fd < 0 && errno == EACCES, "bit %d: a file of mode 0: fd %d, %s", bit, fd, strerror(errno));
        if (fd >= 0)
            close(fd);
        fd = (int) syscall(SYS_openat, AT_FDCWD, plain, flag);
        test_check(fd >= 0, "bit %d: a readable file: %s", bit, strerror(errno));
        test_check(fcntl(fd, F_GETFL) == base_flags, "bit %d: F_GETFL %#x, want %#x", bit, fcntl(fd, F_GETFL), base_flags);
        close(fd);
        uint64_t how[3] = {flag, 0, 0};
        errno = 0;
        fd = (int) syscall(437, AT_FDCWD, plain, how, sizeof(how));
        test_check(fd < 0 && errno == EINVAL, "bit %d: openat2: fd %d, %s", bit, fd, strerror(errno));
    }
    uint64_t how[3] = {1ull << 40, 0, 0};
    test_check(syscall(437, AT_FDCWD, plain, how, sizeof(how)) < 0 && errno == EINVAL, "bit 40: openat2: %s", strerror(errno));
    if (geteuid() != getuid() && seteuid(getuid()) != 0)
        test_check(0, "seteuid back: %s", strerror(errno));
    unlink(secret);
    unlink(plain);

    // The mode's type bits are nobody's to give either: the file is a file.
    static const unsigned types[] = {0010000, 0020000, 0040000, 0060000, 0120000, 0140000, 0xffff0000u};
    umask(022);
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        errno = 0;
        int fd = (int) syscall(SYS_openat, AT_FDCWD, plain, O_WRONLY | O_CREAT | O_EXCL, types[i] | 0666);
        test_check(fd >= 0, "mode %#o: create: %s", types[i], strerror(errno));
        struct stat st = {0};
        lstat(plain, &st);
        test_check(st.st_mode == (S_IFREG | 0644), "mode %#o: made a %#o", types[i], (unsigned) st.st_mode);
        close(fd);
        unlink(plain);
        uint64_t with[3] = {O_WRONLY | O_CREAT | O_EXCL, types[i] | 0666, 0};
        errno = 0;
        test_check(syscall(437, AT_FDCWD, plain, with, sizeof(with)) < 0 && errno == EINVAL, "mode %#o: openat2: %s",
                types[i], strerror(errno));
        unlink(plain);
    }
    uint64_t idle[3] = {O_RDONLY, 0600, 0};
    errno = 0;
    test_check(syscall(437, AT_FDCWD, "/", idle, sizeof(idle)) < 0 && errno == EINVAL, "openat2: a mode and nothing made: %s",
            strerror(errno));
    return finish_suite("open_flag_bits");
}
