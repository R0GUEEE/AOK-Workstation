// What setsockopt(2) and fcntl(2) put on a socket is still there after a
// checkpoint and a restore: each option is read back once it is set and must read the same in the
// machine the image is restored to. Run by checkpoint_sockopts.sh, which saves
// once `ready` exists and runs the image.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

enum { TCP4, LISTEN6, UDP4, UDP6, NETLINK, UNIX, NSOCKS };
static const char *names[] = {"tcp", "listener6", "udp", "udp6", "netlink", "unix"};
static int socks[NSOCKS];

#define INT(sock, level, option, value) {sock, #option, level, option, {value}, sizeof(int)}
static struct {
    int sock;
    const char *name;
    int level, option;
    int value[4];
    socklen_t len;
    char before[32];
    socklen_t before_len;
} opts[] = {
    INT(TCP4, SOL_SOCKET, SO_KEEPALIVE, 1),
    INT(TCP4, SOL_SOCKET, SO_OOBINLINE, 1),
    INT(TCP4, SOL_SOCKET, SO_RCVBUF, 100000),
    INT(TCP4, SOL_SOCKET, SO_PRIORITY, 5),
    {TCP4, "SO_LINGER", SOL_SOCKET, SO_LINGER, {1, 7}, 8},
    INT(TCP4, IPPROTO_TCP, TCP_NODELAY, 1),
    INT(TCP4, IPPROTO_TCP, TCP_KEEPIDLE, 77),
    INT(TCP4, IPPROTO_TCP, TCP_KEEPINTVL, 11),
    INT(TCP4, IPPROTO_TCP, TCP_KEEPCNT, 4),
    INT(TCP4, IPPROTO_TCP, TCP_USER_TIMEOUT, 12345),
    INT(TCP4, IPPROTO_TCP, TCP_SYNCNT, 3),
    INT(TCP4, IPPROTO_IP, IP_TOS, 0x10),
    INT(LISTEN6, SOL_SOCKET, SO_REUSEADDR, 1),
    INT(LISTEN6, IPPROTO_IPV6, IPV6_V6ONLY, 1),
    INT(LISTEN6, IPPROTO_TCP, TCP_DEFER_ACCEPT, 3),
    INT(UDP4, SOL_SOCKET, SO_BROADCAST, 1),
    INT(UDP4, IPPROTO_IP, IP_TTL, 33),
    INT(UDP4, IPPROTO_IP, IP_RECVTTL, 1),
    INT(UDP4, IPPROTO_IP, IP_RECVTOS, 1),
    INT(UDP4, IPPROTO_IP, IP_PKTINFO, 1),
    INT(UDP4, IPPROTO_IP, IP_RECVERR, 1),
    INT(UDP4, IPPROTO_IP, IP_MULTICAST_TTL, 9),
    INT(UDP4, IPPROTO_IP, IP_MULTICAST_LOOP, 0),
    INT(UDP6, IPPROTO_IPV6, IPV6_UNICAST_HOPS, 44),
    INT(UDP6, IPPROTO_IPV6, IPV6_RECVHOPLIMIT, 1),
    INT(UDP6, IPPROTO_IPV6, IPV6_RECVPKTINFO, 1),
    INT(UDP6, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, 6),
    INT(NETLINK, SOL_SOCKET, SO_RCVBUF, 200000),
    INT(UNIX, SOL_SOCKET, SO_PASSCRED, 1),
};
#define OPTS ((int) (sizeof(opts) / sizeof(opts[0])))

// Files that signal: a socket and a pipe, each with something in it already.
static int signals[2][2];
static void look_signals(const char *when) {
    int sig = SIGRTMIN + 5;
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, sig);
    for (int i = 0; i < 2; i++) {
        struct timespec none = {0, 100000000}, wait = {3, 0};
        siginfo_t info = {0};
        int early = sigtimedwait(&set, &info, &none);
        ssize_t put = write(signals[i][1], "b", 1);
        int got = sigtimedwait(&set, &info, &wait);
        int fd = signals[i][0], kept = (fcntl(fd, F_GETFL) & O_ASYNC) != 0 && fcntl(fd, F_GETSIG) == sig &&
            fcntl(fd, F_GETOWN) == getpid();
        printf("%s %s signals %s: %d with nothing new, then %d (put %zd) for %d, flags %skept\n",
               early < 0 && got == sig && info.si_fd == fd && info.si_code == POLL_IN && kept ? "OK" : "BAD",
               i == 0 ? "socket" : "pipe", when, early, got, put, got < 0 ? -1 : info.si_fd, kept ? "" : "not ");
    }
}

static void look(const char *when, int first) {
    look_signals(when);
    for (int i = 0; i < OPTS; i++) {
        char now[32] = "";
        socklen_t len = sizeof(now);
        int err = getsockopt(socks[opts[i].sock], opts[i].level, opts[i].option, now, &len) < 0 ? errno : 0;
        if (first) {
            memcpy(opts[i].before, now, sizeof(now));
            opts[i].before_len = len;
        }
        int same = err == 0 && len == opts[i].before_len && memcmp(now, opts[i].before, len) == 0;
        printf("%s %s %s %s: %d, was %d (%s)\n", same ? "OK" : "BAD", names[opts[i].sock], opts[i].name, when,
               *(int *) now, *(int *) opts[i].before, strerror(err));
    }
    // A timeout is known by waiting it out.
    int timed[] = {UDP4, UDP6, NETLINK, UNIX};
    for (int i = 0; i < 4; i++) {
        struct timespec a, b;
        char c;
        clock_gettime(CLOCK_MONOTONIC, &a);
        alarm(5);
        ssize_t n = recv(socks[timed[i]], &c, 1, 0);
        int err = errno;
        alarm(0);
        clock_gettime(CLOCK_MONOTONIC, &b);
        double took = (double) (b.tv_sec - a.tv_sec) + (double) (b.tv_nsec - a.tv_nsec) / 1e9;
        printf("%s %s SO_RCVTIMEO %s: %zd (%s) after %.3f s\n",
               n < 0 && err == EAGAIN && took > 0.28 && took < 2 ? "OK" : "BAD", names[timed[i]], when, n,
               strerror(err), took);
    }
    fflush(stdout);
}

int main(void) {
    int pair[2];
    socks[TCP4] = socket(AF_INET, SOCK_STREAM, 0);
    socks[LISTEN6] = socket(AF_INET6, SOCK_STREAM, 0);
    socks[UDP4] = socket(AF_INET, SOCK_DGRAM, 0);
    socks[UDP6] = socket(AF_INET6, SOCK_DGRAM, 0);
    socks[NETLINK] = socket(16 /* AF_NETLINK */, SOCK_RAW, 0);
    socketpair(AF_UNIX, SOCK_STREAM, 0, pair);
    socks[UNIX] = pair[0];
    for (int i = 0; i < OPTS; i++)
        if (setsockopt(socks[opts[i].sock], opts[i].level, opts[i].option, opts[i].value, opts[i].len) < 0)
            printf("BAD %s %s set: %s\n", names[opts[i].sock], opts[i].name, strerror(errno));
    struct timeval tv = {0, 300000};
    for (int i = 0; i < NSOCKS; i++)
        setsockopt(socks[i], SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in6 any = {.sin6_family = AF_INET6};
    struct sockaddr_in lo = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (bind(socks[LISTEN6], (struct sockaddr *) &any, sizeof(any)) < 0 || listen(socks[LISTEN6], 4) < 0 ||
            bind(socks[UDP4], (struct sockaddr *) &lo, sizeof(lo)) < 0)
        printf("BAD bind: %s\n", strerror(errno));
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGRTMIN + 5);
    sigprocmask(SIG_BLOCK, &set, NULL);
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, signals[0]) < 0 || pipe(signals[1]) < 0)
        printf("BAD signals: %s\n", strerror(errno));
    for (int i = 0; i < 2; i++) {
        int fd = signals[i][0];
        if (write(signals[i][1], "a", 1) != 1 || fcntl(fd, F_SETOWN, getpid()) < 0 || fcntl(fd, F_SETSIG, SIGRTMIN + 5) < 0 ||
                fcntl(fd, F_SETFL, O_ASYNC) < 0)
            printf("BAD signals %d: %s\n", i, strerror(errno));
    }
    look("before", 1);

    int ready = open("/realmnt/ready", O_CREAT | O_WRONLY, 0644);
    close(ready);
    // Until it runs in the restored machine, which says so.
    for (int i = 0; i < 600; i++) {
        char text[4096] = "";
        int fd = open("/proc/ish/checkpoint", O_RDONLY);
        ssize_t n = read(fd, text, sizeof(text) - 1);
        close(fd);
        if (n > 0 && strstr(text, "restored        yes") != NULL) {
            look("after", 0);
            printf("DONE\n");
            return 0;
        }
        usleep(100000);
    }
    printf("BAD never restored\n");
    return 1;
}
