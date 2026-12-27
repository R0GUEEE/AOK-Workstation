// What /proc says of a process's open files, its locks, its name and who may
// ask, as Linux 6.18 (arm64) says it:
//
//   - fdinfo's ino: and lock: lines, and the lines each kind of descriptor
//     adds (eventfd, epoll, signalfd, timerfd, inotify, pidfd, a Unix socket);
//   - /proc/locks, which was not there, waiters included: lslocks reads it;
//   - F_GETFL's access mode for the descriptors no file is behind, and the
//     /proc/<pid>/fd link's bits, which say the same;
//   - comm can be written, by any thread for any other (pthread_setname_np for
//     another thread is a write to it) and by no other process;
//   - coredump_filter;
//   - the files of an undumpable process are root's, but for the directories
//     anybody may list; its own fd it can still open.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "test_common.h"

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif

static void ck(const char *label, long got, long want) {
    if (got != want)
        failf(label, (uint64_t) got, 0, 0, (uint64_t) want, 0, 0);
    test_logf("  %-60s got=%-8ld want=%ld\n", label, got, want);
}

static char text[65536];

static const char *slurp(const char *path) {
    int fd = open(path, O_RDONLY);
    size_t n = 0;
    ssize_t r;
    while (fd >= 0 && n < sizeof text - 1 && (r = read(fd, text + n, sizeof text - 1 - n)) > 0)
        n += (size_t) r;
    if (fd >= 0)
        close(fd);
    text[n] = '\0';
    return text;
}

static const char *fdinfo(int fd) {
    char path[64];
    snprintf(path, sizeof path, "/proc/self/fdinfo/%d", fd);
    return slurp(path);
}

static void has(const char *label, const char *in, const char *want) {
    int ok = strstr(in, want) != NULL;
    ck(label, ok, 1);
    if (!ok)
        printf("  wanted \"%s\" in:\n%s", want, in);
}

static int getfl(int fd) { return fcntl(fd, F_GETFL) & O_ACCMODE; }

static int linkmode(int fd) {
    char path[64];
    struct stat st;
    snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
    return lstat(path, &st) < 0 ? -errno : (int) (st.st_mode & 07777);
}

static long put(const char *path, const char *what) {
    int fd = open(path, O_WRONLY);
    if (fd < 0)
        return -errno;
    ssize_t r = write(fd, what, strlen(what));
    long out = r < 0 ? -errno : r;
    close(fd);
    return out;
}

static void kinds(void) {
    char want[128];
    char b[8];
    int ev = eventfd(7, EFD_NONBLOCK);
    has("eventfd's count", fdinfo(ev), "eventfd-count:                7\n");
    has("  and that it is no semaphore", text, "eventfd-semaphore: 0\n");
    ck("  open for both", getfl(ev), O_RDWR);
    ck("  as its link says", linkmode(ev), 0700);
    ck("  fsync has nothing to write", fsync(ev) < 0 ? errno : 0, EINVAL);

    int ep = epoll_create1(0);
    struct epoll_event e = {.events = EPOLLIN | EPOLLET, .data.u64 = 0x1234};
    epoll_ctl(ep, EPOLL_CTL_ADD, ev, &e);
    snprintf(want, sizeof want, "tfd: %8d events: 80000019 data:             1234  pos:0 ino:", ev);
    has("epoll's member", fdinfo(ep), want);
    ck("  open for both", getfl(ep), O_RDWR);
    ck("  yet not to be read: EINVAL", read(ep, b, 8) < 0 ? errno : 0, EINVAL);
    ck("  nor written", write(ep, b, 8) < 0 ? errno : 0, EINVAL);

    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    sigaddset(&set, SIGCHLD);
    int sf = signalfd(-1, &set, 0);
    has("signalfd's signals", fdinfo(sf), "sigmask:\t0000000000010200\n");

    int tf = timerfd_create(CLOCK_MONOTONIC, 0);
    has("an idle timerfd", fdinfo(tf), "clockid: 1\nticks: 0\nsettime flags: 00\nit_value: (0, 0)\nit_interval: (0, 0)\n");
    struct itimerspec its = {{3, 5}, {100, 0}};
    timerfd_settime(tf, 0, &its, NULL);
    has("  armed", fdinfo(tf), "it_value: (99, ");
    has("  with its interval", text, "it_interval: (3, 5)\n");
    clock_gettime(CLOCK_MONOTONIC, &its.it_value);
    its.it_value.tv_sec += 50;
    timerfd_settime(tf, TFD_TIMER_ABSTIME, &its, NULL);
    has("  by the clock", fdinfo(tf), "settime flags: 01\nit_value: (49, ");

    char dir[] = "/tmp/fdinfo-XXXXXX";
    struct stat st;
    if (mkdtemp(dir) == NULL || stat(dir, &st) < 0)
        failf("mkdtemp", errno, 0, 0, 0, 0, 0);
    int in = inotify_init1(0);
    int wd = inotify_add_watch(in, dir, IN_CREATE | IN_DELETE);
    snprintf(want, sizeof want, "inotify wd:%x ino:%llx sdev:%x mask:300 ignored_mask:0 fhandle-bytes:", wd,
             (unsigned long long) st.st_ino, major(st.st_dev) << 20 | minor(st.st_dev));
    has("inotify's watch", fdinfo(in), want);
    ck("  open for reading", getfl(in), O_RDONLY);
    ck("  as its link says", linkmode(in), 0500);
    ck("  a write is EBADF", write(in, b, 8) < 0 ? errno : 0, EBADF);
    inotify_rm_watch(in, wd);
    ck("  gone with it", strstr(fdinfo(in), "inotify wd") == NULL, 1);
    rmdir(dir);

    pid_t kid = fork();
    if (kid == 0) {
        pause();
        _exit(0);
    }
    int pf = (int) syscall(SYS_pidfd_open, kid, 0);
    snprintf(want, sizeof want, "Pid:\t%d\nNSpid:\t%d", kid, kid);
    has("a pidfd's process", fdinfo(pf), want);
    kill(kid, SIGKILL);
    waitpid(kid, NULL, 0);
    has("  once it was reaped", fdinfo(pf), "Pid:\t-1\nNSpid:\t-1\n");

    int sk[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, sk);
    has("a Unix socket, nothing sent", fdinfo(sk[1]), "scm_fds: 0\n");
    union { struct cmsghdr h; char space[CMSG_SPACE(2 * sizeof(int))]; } cm;
    memset(&cm, 0, sizeof cm);
    struct iovec iov = {"x", 1};
    struct msghdr msg = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = &cm, .msg_controllen = sizeof cm};
    cm.h.cmsg_level = SOL_SOCKET;
    cm.h.cmsg_type = SCM_RIGHTS;
    cm.h.cmsg_len = CMSG_LEN(2 * sizeof(int));
    memcpy(CMSG_DATA(&cm.h), sk, sizeof sk);
    ck("  two descriptors sent", sendmsg(sk[0], &msg, 0), 1);
    has("  wait there", fdinfo(sk[1]), "scm_fds: 2\n");
    ck("  a socket's mode", fstat(sk[0], &st) == 0 ? (long) st.st_mode : -1, 0140777);

    int p[2];
    if (pipe(p) < 0)
        failf("pipe", errno, 0, 0, 0, 0, 0);
    ck("a pipe's read end", linkmode(p[0]), 0500);
    ck("  and the other", linkmode(p[1]), 0300);
    int path = open("/tmp", O_PATH);
    ck("a location only", linkmode(path), 0);
    int fds[] = {ev, ep, sf, tf, in, pf, sk[0], sk[1], p[0], p[1], path};
    for (unsigned i = 0; i < sizeof fds / sizeof *fds; i++)
        close(fds[i]);
}

static void locks(void) {
    char name[] = "/tmp/fdinfo-lock-XXXXXX", id[64], want[200];
    int a = mkstemp(name);
    struct stat st;
    if (a < 0 || fstat(a, &st) < 0) {
        failf("mkstemp", errno, 0, 0, 0, 0, 0);
        return;
    }
    snprintf(id, sizeof id, "%02x:%02x:%llu", major(st.st_dev), minor(st.st_dev), (unsigned long long) st.st_ino);
    snprintf(want, sizeof want, "ino:\t%llu\n", (unsigned long long) st.st_ino);
    has("a file's inode", fdinfo(a), want);
    ck("  and no lock", strstr(text, "lock:") == NULL, 1);
    int b = open(name, O_RDWR);
    flock(a, LOCK_SH);
    struct flock lk = {.l_type = F_WRLCK, .l_start = 5, .l_len = 10};
    ck("a record lock", fcntl(a, F_SETLK, &lk), 0);
    struct flock od = {.l_type = F_RDLCK, .l_start = 100};
    ck("a description's lock", fcntl(b, F_OFD_SETLK, &od), 0);

    snprintf(want, sizeof want, "lock:\t1: FLOCK  ADVISORY  READ %d %s 0 EOF\n"
             "lock:\t2: POSIX  ADVISORY  WRITE %d %s 5 14\n", getpid(), id, getpid(), id);
    has("  both, for the descriptor they were taken by", fdinfo(a), want);
    snprintf(want, sizeof want, "lock:\t1: OFDLCK ADVISORY  READ -1 %s 100 EOF\n", id);
    has("  and the other's alone", fdinfo(b), want);

    // One that waits for each, from descriptors of its own.
    pid_t kid[2];
    for (int i = 0; i < 2; i++) {
        kid[i] = fork();
        if (kid[i] == 0) {
            int c = open(name, O_RDWR);
            struct flock w = {.l_type = F_WRLCK, .l_start = 7, .l_len = 2};
            if (i == 0)
                flock(c, LOCK_EX);
            else
                fcntl(c, F_SETLKW, &w);
            _exit(0);
        }
    }
    char f[128], r[128];
    snprintf(f, sizeof f, ": -> FLOCK  ADVISORY  WRITE %d %s 0 EOF\n", kid[0], id);
    snprintf(r, sizeof r, ": -> POSIX  ADVISORY  WRITE %d %s 7 8\n", kid[1], id);
    for (int i = 0; i < 500; i++) {
        slurp("/proc/locks");
        if (strstr(text, f) != NULL && strstr(text, r) != NULL)
            break;
        usleep(10000);
    }
    has("/proc/locks: who waits for a flock", text, f);
    has("  and for a record", text, r);
    snprintf(want, sizeof want, ": POSIX  ADVISORY  WRITE %d %s 5 14\n", getpid(), id);
    has("  and what is held", text, want);
    snprintf(want, sizeof want, ": OFDLCK ADVISORY  READ -1 %s 100 EOF\n", id);
    has("  by nobody in particular", text, want);

    // A child has the descriptor, and so its flock, but not our record lock.
    snprintf(want, sizeof want, "/proc/%d/fdinfo/%d", kid[0], a);
    slurp(want);
    has("a child's view of the flock", text, "FLOCK");
    ck("  not of the record lock", strstr(text, "POSIX") == NULL, 1);
    for (int i = 0; i < 2; i++) {
        kill(kid[i], SIGKILL);
        waitpid(kid[i], NULL, 0);
    }
    close(a);
    close(b);
    unlink(name);
    ck("all gone when closed", strstr(slurp("/proc/locks"), id) == NULL, 1);
}

static int gate[2];
static pid_t tid;
static char thread_name[32];
static void *named(void *arg) {
    char c;
    tid = (pid_t) syscall(SYS_gettid);
    if (write(gate[1], "r", 1) == 1 && read(*(int *) arg, &c, 1) == 1)
        prctl(PR_GET_NAME, thread_name);
    return NULL;
}

static void comm(void) {
    char name[32] = "", path[64], c;
    ck("comm can be written", put("/proc/self/comm", "averyveryverylongname"), 21);
    prctl(PR_GET_NAME, name);
    ck("  its first 15 bytes", strcmp(name, "averyveryverylo"), 0);
    int go[2];
    pthread_t t;
    if (pipe(gate) < 0 || pipe(go) < 0 || pthread_create(&t, NULL, named, &go[0]) != 0 || read(gate[0], &c, 1) != 1) {
        failf("thread", errno, 0, 0, 0, 0, 0);
        return;
    }
    snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
    ck("another thread's", put(path, "worker"), 6);
    if (write(go[1], "g", 1) != 1)
        failf("write", errno, 0, 0, 0, 0, 0);
    pthread_join(t, NULL);
    ck("  is what it finds", strcmp(thread_name, "worker"), 0);
    prctl(PR_GET_NAME, name);
    ck("  and ours is as it was", strcmp(name, "averyveryverylo"), 0);
    pid_t kid = fork();
    if (kid == 0) {
        pause();
        _exit(0);
    }
    snprintf(path, sizeof path, "/proc/%d/comm", kid);
    ck("another process's is not to be written", put(path, "x"), -EINVAL);
    kill(kid, SIGKILL);
    waitpid(kid, NULL, 0);
}

static void filter(void) {
    has("coredump_filter, as it starts", slurp("/proc/self/coredump_filter"), "00000033\n");
    ck("  written", put("/proc/self/coredump_filter", "0x7f"), 4);
    has("  read back", slurp("/proc/self/coredump_filter"), "0000007f\n");
    int st = -1;
    pid_t kid = fork();
    if (kid == 0)
        _exit(strcmp(slurp("/proc/self/coredump_filter"), "0000007f\n") != 0);
    waitpid(kid, &st, 0);
    ck("  a child has it too", st, 0);
    ck("  no number", put("/proc/self/coredump_filter", "all"), -EINVAL);
    put("/proc/self/coredump_filter", "0x33");
}

static long owner(pid_t pid, const char *what) {
    char path[64];
    struct stat st;
    snprintf(path, sizeof path, "/proc/%d%s", pid, what);
    return lstat(path, &st) < 0 ? -errno : (long) st.st_uid;
}

static void owners(void) {
    if (geteuid() != 0) {
        test_logf("  (not root: whose files they are is not asked)\n");
        return;
    }
    static const char *const of_root[] = {"/fd", "/ns", "/status", "/maps", "/environ", "/cwd", "/fd/0", "/comm"};
    static const char *const of_user[] = {"", "/task"};
    for (int dumpable = 0; dumpable < 2; dumpable++) {
        int p[2];
        char c = 0;
        if (pipe(p) < 0)
            return;
        pid_t kid = fork();
        if (kid == 0) {
            // A change of ids makes it undumpable.
            if (setresgid(1234, 1234, 1234) < 0 || setresuid(1234, 1234, 1234) < 0 ||
                    prctl(PR_GET_DUMPABLE) != 0)
                _exit(1);
            if (dumpable)
                prctl(PR_SET_DUMPABLE, 1);
            c = 'y';
            int d = open("/proc/self/fd", O_RDONLY | O_DIRECTORY);
            if (d < 0)
                c = 'd';
            else if (!dumpable && (put("/proc/self/comm", "x") != -EACCES || put("/proc/thread-self/comm", "x") != 1))
                c = 'c';
            if (write(p[1], &c, 1) != 1)
                _exit(1);
            pause();
            _exit(0);
        }
        if (read(p[0], &c, 1) != 1)
            c = 0;
        ck(dumpable ? "a dumpable process opens its own fd" : "an undumpable one its fd and its thread's comm, not its comm",
           c, 'y');
        for (unsigned i = 0; i < sizeof of_root / sizeof *of_root; i++) {
            char label[64];
            snprintf(label, sizeof label, "  whose /proc/PID%s", of_root[i]);
            ck(label, owner(kid, of_root[i]), dumpable ? 1234 : 0);
        }
        for (unsigned i = 0; i < 2; i++)
            ck("  whose the directory is", owner(kid, of_user[i]), 1234);
        kill(kid, SIGKILL);
        waitpid(kid, NULL, 0);
        close(p[0]);
        close(p[1]);
    }
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    kinds();
    locks();
    comm();
    filter();
    owners();
    return finish_suite("proc_fdinfo");
}
