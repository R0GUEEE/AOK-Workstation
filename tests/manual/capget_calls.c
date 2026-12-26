// capget(2): whose capabilities it tells, and what it says with no place to
// put them.
//
//   libcap opens with capget(&header, NULL) to learn the version, and that was
//   EFAULT. Another process's were EPERM, so `getpcaps 1` said nothing.
//
// Every value here was measured on Linux 6.18 (arm64), as root.
#define _GNU_SOURCE
#include <errno.h>
#include <linux/capability.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "test_common.h"

static void ck(const char *label, long got, long want) {
    if (got != want)
        failf(label, (uint64_t) got, 0, 0, (uint64_t) want, 0, 0);
    test_logf("  %-52s got=%-8ld want=%ld\n", label, got, want);
}

static struct __user_cap_header_struct h;
static struct __user_cap_data_struct d[2];

static long get(unsigned version, int pid, void *data) {
    h.version = version;
    h.pid = pid;
    memset(d, 0xaa, sizeof d);
    return syscall(SYS_capget, &h, data) < 0 ? -errno : 0;
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(30));
    enum { V1 = 0x19980330, V2 = 0x20071026, V3 = 0x20080522 };
    ck("no data, version 3", get(V3, 0, NULL), 0);
    ck("no data, version 1", get(V1, 0, NULL), 0);
    ck("no data, no such version", get(7, 0, NULL), 0);
    ck("  is told the version", h.version, V3);
    ck("no data, no such process", get(V3, 0x3ffffff, NULL), 0);
    ck("no such version", get(7, 0, d), -EINVAL);
    ck("  is told the version", h.version, V3);
    ck("no header", syscall(SYS_capget, NULL, d) < 0 ? -errno : 0, -EFAULT);
    ck("data that is not memory", get(V3, 0, (void *) 8), -EFAULT);
    ck("a negative process", get(V3, -1, d), -EINVAL);
    ck("no such process", get(V3, 0x3ffffff, d), -ESRCH);
    ck("version 2", get(V2, 0, d), 0);
    ck("version 1", get(V1, 0, d), 0);
    ck("  one set of 32", d[1].effective, 0xaaaaaaaaL);
    ck("our own", get(V3, 0, d), 0);
    unsigned mine = d[0].permitted;
    ck("our own by number", get(V3, getpid(), d), 0);
    ck("  the same", d[0].permitted, mine);

    int up[2], down[2];
    ck("two pipes", pipe(up) | pipe(down), 0);
    pid_t child = fork();
    if (child == 0) {
        struct __user_cap_header_struct ch = {V3, 0};
        struct __user_cap_data_struct cd[2] = {{1u << CAP_KILL & mine, 1u << CAP_KILL & mine, 0}};
        char ok = syscall(SYS_capset, &ch, cd) == 0;
        close(down[1]);
        if (write(up[1], &ok, 1) == 1)
            ok = (char) read(down[0], &ok, 1); // until we go
        _exit(0);
    }
    char ok = 0;
    ck("a child gives up all but one", read(up[0], &ok, 1) == 1 && ok, 1);
    ck("  a child's", get(V3, child, d), 0);
    ck("  is what it kept", d[0].permitted, 1u << CAP_KILL & mine);
    ck("  and nothing above 32", d[1].permitted, 0);
    get(V3, 0, d);
    ck("  while ours are ours", d[0].permitted, mine);
    if (geteuid() == 0 && mine != 0 && setuid(65534) == 0)
        ck("  an ordinary user may ask too", get(V3, 1, d), 0);
    close(down[1]);
    waitpid(child, NULL, 0);
    return finish_suite("capget_calls");
}
