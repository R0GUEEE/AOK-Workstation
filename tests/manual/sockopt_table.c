// The socket options that were not there (fs/sock/opttab.c), as Linux 6.18
// (arm64) has them: which kinds of socket have each, what it says before it is
// set, what it takes and says after, and the errors. And the ones that have
// something to deliver, delivered:
//
//   - SO_PASSPIDFD and SO_PEERPIDFD, of a sender that is there and of one that
//     has gone; SO_PEERGROUPS, SO_PEERNAME;
//   - the four timestamp options, on UDP and between Unix sockets;
//   - IP_RECVORIGDSTADDR and IPV6_RECVORIGDSTADDR, with and without the packet
//     information they are made from, IP_PKTINFO's address to answer from, and
//     IPv4's at an IPv6 socket;
//   - IPV6_RECVTCLASS, SO_RCVMARK, TCP_INQ;
//   - SO_COOKIE, SO_MEMINFO, SO_BINDTOIFINDEX and its name;
//   - what an accepted socket has of its listener's.
//
// Also three older faults: MSG_PEEK in the flags a receive gives back, a
// getpeername that forgot a peer when it closed, and options of another kind
// of socket (TCP_NODELAY on a Unix one) accepted.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "test_common.h"

static void ck(const char *label, long long got, long long want) {
    if (got != want)
        failf(label, (uint64_t) got, 0, 0, (uint64_t) want, 0, 0);
    test_logf("  %-60s got=%-10lld want=%lld\n", label, got, want);
}

enum { TCP4, UDP4, TCP6, UDP6, UNIX, NETLINK, KINDS };
static const char *const kind_name[KINDS] = {"tcp4", "udp4", "tcp6", "udp6", "unix", "netlink"};
#define B(k) (1 << (k))
#define INET4 (B(TCP4) | B(UDP4))
#define INET6 (B(TCP6) | B(UDP6))
#define STREAM (B(TCP4) | B(TCP6))
#define DGRAM (B(UDP4) | B(UDP6))
#define EACH 0x3f

static int make(int kind) {
    static const int domain[KINDS] = {AF_INET, AF_INET, AF_INET6, AF_INET6, AF_UNIX, 16 /* AF_NETLINK */};
    static const int type[KINDS] = {SOCK_STREAM, SOCK_DGRAM, SOCK_STREAM, SOCK_DGRAM, SOCK_STREAM, SOCK_RAW};
    return socket(domain[kind], type[kind], 0);
}

// The value, or -errno - 1000000.
#define ERR(e) (-1000000LL - (e))
static long long get(int s, int level, int option) {
    int v = 0;
    socklen_t len = sizeof(v);
    return getsockopt(s, level, option, &v, &len) < 0 ? ERR(errno) : len == sizeof(v) ? v : -2000000LL - len;
}
static long long set(int s, int level, int option, int v) {
    return setsockopt(s, level, option, &v, sizeof(v)) < 0 ? ERR(errno) : get(s, level, option);
}

#define NONE 0x7fffffff
static const struct row {
    int level, option, on;
    int first;                          // before it is set
    struct { int v; long long says; } then[3];
} rows[] = {
    {SOL_SOCKET, 14, EACH, 0, {{1, 0}, {5, 0}, {NONE, 0}}},                      // SO_BSDCOMPAT
    {SOL_SOCKET, 40, EACH, 0, {{1, 1}, {5, 1}, {0, 0}}},                         // SO_RXQ_OVFL
    {SOL_SOCKET, 45, EACH, 0, {{1, 1}, {0, 0}, {NONE, 0}}},                      // SO_SELECT_ERR_QUEUE
    {SOL_SOCKET, 48, EACH, 64, {{1, ERR(ENOPROTOOPT)}, {NONE, 0}}},              // SO_BPF_EXTENSIONS
    {SOL_SOCKET, 72, EACH, 0, {{3, 3}, {4, ERR(EINVAL)}, {0, 0}}},               // SO_BUF_LOCK
    {SOL_SOCKET, 74, STREAM, 1, {{0, 0}, {2, ERR(EINVAL)}, {-1, 1}}},            // SO_TXREHASH
    {SOL_SOCKET, 75, EACH, 0, {{1, 1}, {7, 1}, {0, 0}}},                         // SO_RCVMARK
    {SOL_SOCKET, 76, B(UNIX), 0, {{1, 1}, {7, 1}, {0, 0}}},                      // SO_PASSPIDFD
    {SOL_SOCKET, 44, EACH, 0, {{1, 1}, {0, ERR(EPERM)}, {NONE, 0}}},             // SO_LOCK_FILTER
    {IPPROTO_IP, 6, INET4 | INET6, 0, {{1, 1}, {0, 0}, {NONE, 0}}},              // IP_RECVOPTS
    {IPPROTO_IP, 10, INET4 | INET6, 1, {{2, 2}, {5, 5}, {6, ERR(EINVAL)}}},      // IP_MTU_DISCOVER
    {IPPROTO_IP, 15, INET4 | INET6, 0, {{1, 1}, {300, 1}, {0, 0}}},              // IP_FREEBIND
    {IPPROTO_IP, 20, INET4 | INET6, 0, {{1, 1}, {0, 0}, {NONE, 0}}},             // IP_RECVORIGDSTADDR
    {IPPROTO_IP, 24, INET4 | INET6, 0, {{1, 1}, {0, 0}, {NONE, 0}}},             // IP_BIND_ADDRESS_NO_PORT
    {IPPROTO_IP, 26, INET4 | INET6, 0, {{1, 1}, {2, ERR(EINVAL)}, {0, 0}}},      // IP_RECVERR_RFC4884
    {IPPROTO_IP, 33, DGRAM, 1, {{255, 255}, {256, ERR(EINVAL)}, {-1, 1}}},       // IP_MULTICAST_TTL
    {IPPROTO_IP, 34, DGRAM, 1, {{0, 0}, {7, 1}, {NONE, 0}}},                     // IP_MULTICAST_LOOP
    {IPPROTO_IP, 2, INET6, 64, {{3, 3}, {256, ERR(EINVAL)}, {-1, 64}}},          // IP_TTL, at an IPv6 socket
    {IPPROTO_IP, 8, INET6, 0, {{1, 1}, {0, 0}, {NONE, 0}}},                      // IP_PKTINFO
    {IPPROTO_IP, 12, INET6, 0, {{1, 1}, {0, 0}, {NONE, 0}}},                     // IP_RECVTTL
    {IPPROTO_IP, 13, INET6, 0, {{1, 1}, {0, 0}, {NONE, 0}}},                     // IP_RECVTOS
    {IPPROTO_TCP, 6, STREAM, 9, {{4, 4}, {0, ERR(EINVAL)}, {128, ERR(EINVAL)}}}, // TCP_KEEPCNT
    {IPPROTO_TCP, 16, STREAM, 0, {{1, 1}, {2, ERR(EINVAL)}, {0, 0}}},            // TCP_THIN_LINEAR_TIMEOUTS
    {IPPROTO_TCP, 25, STREAM, 0, {{16384, 16384}, {-1, -1}, {0, 0}}},            // TCP_NOTSENT_LOWAT
    {IPPROTO_TCP, 30, STREAM, 0, {{1, 1}, {2, ERR(EINVAL)}, {0, 0}}},            // TCP_FASTOPEN_CONNECT
    {IPPROTO_TCP, 34, STREAM, 0, {{1, 1}, {2, ERR(EINVAL)}, {0, 0}}},            // TCP_FASTOPEN_NO_COOKIE
    {IPPROTO_TCP, 36, STREAM, 0, {{1, 1}, {2, ERR(EINVAL)}, {0, 0}}},            // TCP_INQ
    {IPPROTO_UDP, 101, DGRAM, 0, {{1, 1}, {5, 1}, {0, 0}}},                      // UDP_NO_CHECK6_TX
    {IPPROTO_UDP, 104, DGRAM, 0, {{1, 1}, {5, 1}, {0, 0}}},                      // UDP_GRO
    {IPPROTO_IPV6, 23, INET6, 1, {{2, 2}, {6, ERR(EINVAL)}, {0, 0}}},            // IPV6_MTU_DISCOVER
    {IPPROTO_IPV6, 53, INET6, 0, {{1, 1}, {0, 0}, {NONE, 0}}},                   // IPV6_RECVHOPOPTS
    {IPPROTO_IPV6, 60, INET6, 0, {{1, 1}, {0, 0}, {NONE, 0}}},                   // IPV6_RECVPATHMTU
    {IPPROTO_IPV6, 62, INET6, 0, {{1, 1}, {0, 0}, {NONE, 0}}},                   // IPV6_DONTFRAG
    {IPPROTO_IPV6, 66, INET6, 0, {{1, 1}, {0, 0}, {NONE, 0}}},                   // IPV6_RECVTCLASS
    {IPPROTO_IPV6, 16, INET6, 64, {{5, 5}, {300, ERR(EINVAL)}, {-1, 64}}},       // IPV6_UNICAST_HOPS
    {IPPROTO_IPV6, 72, INET6, 0x500, {{1, 0x401}, {NONE, 0}}},                   // IPV6_ADDR_PREFERENCES
    {IPPROTO_IPV6, 74, INET6, 0, {{1, 1}, {0, 0}, {NONE, 0}}},                   // IPV6_RECVORIGDSTADDR
    {270, 3, B(NETLINK), 0, {{1, 1}, {0, 0}, {NONE, 0}}},                        // NETLINK_PKTINFO
    {270, 4, B(NETLINK), 0, {{1, 1}, {0, 0}, {NONE, 0}}},                        // NETLINK_BROADCAST_ERROR
    {SOL_SOCKET, SO_REUSEADDR, B(NETLINK), 0, {{1, 1}, {0, 0}, {NONE, 0}}},
};

static void table(void) {
    char label[96];
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        const struct row *r = &rows[i];
        for (int k = 0; k < KINDS; k++) {
            if (!(r->on & B(k)))
                continue;
            int s = make(k);
            if (s < 0)
                continue;
            snprintf(label, sizeof(label), "%s %d/%d first", kind_name[k], r->level, r->option);
            ck(label, get(s, r->level, r->option), r->first);
            for (int j = 0; j < 3 && r->then[j].v != NONE; j++) {
                snprintf(label, sizeof(label), "%s %d/%d set to %d", kind_name[k], r->level, r->option, r->then[j].v);
                ck(label, set(s, r->level, r->option, r->then[j].v), r->then[j].says);
            }
            close(s);
        }
    }
    // Another kind's.
    int u = make(UNIX), d = make(UDP4), n = make(NETLINK);
    ck("TCP_NODELAY on a Unix socket", set(u, IPPROTO_TCP, 1, 1), ERR(EOPNOTSUPP));
    ck("IP_TOS on a Unix socket", set(u, IPPROTO_IP, 1, 1), ERR(EOPNOTSUPP));
    ck("TCP_NODELAY on a UDP socket", set(d, IPPROTO_TCP, 1, 1), ERR(ENOPROTOOPT));
    ck("TCP_NODELAY of a UDP socket", get(d, IPPROTO_TCP, 1), ERR(EOPNOTSUPP));
    ck("IP_TTL of a netlink socket", get(n, IPPROTO_IP, 2), ERR(ENOPROTOOPT));
    ck("SO_PASSPIDFD on a UDP socket", set(d, SOL_SOCKET, 76, 1), ERR(EOPNOTSUPP));
    // An int's worth is asked for, and more is let be.
    long long wide = 1;
    int six = make(UDP6);
    ck("IPV6_RECVTCLASS from eight bytes", setsockopt(six, IPPROTO_IPV6, 66, &wide, 8), 0);
    ck("SO_COOKIE cannot be set", set(d, SOL_SOCKET, 57, 1), ERR(ENOPROTOOPT));
    close(six);
    close(u);
    close(d);
    close(n);
}

// What a receive gave: the bytes, the flags, and the control messages in order.
struct msg {
    ssize_t got;
    int flags, count;
    struct { int level, type, len; unsigned char data[64]; } c[8];
};
static struct msg receive(int s, int flags) {
    struct msg m = {0};
    char data[64];
    union { struct cmsghdr align; char b[1024]; } u;
    struct iovec iov = {data, 4};
    struct msghdr h = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = &u, .msg_controllen = sizeof(u)};
    struct pollfd p = {.fd = s, .events = POLLIN};
    if (poll(&p, 1, 5000) != 1)
        ck("something to receive", 0, 1);
    m.got = recvmsg(s, &h, flags | MSG_DONTWAIT);
    m.flags = h.msg_flags;
    for (struct cmsghdr *c = m.got < 0 ? NULL : CMSG_FIRSTHDR(&h); c != NULL && m.count < 8; c = CMSG_NXTHDR(&h, c)) {
        int n = (int) (c->cmsg_len - CMSG_LEN(0));
        m.c[m.count].level = c->cmsg_level;
        m.c[m.count].type = c->cmsg_type;
        m.c[m.count].len = n;
        memcpy(m.c[m.count++].data, CMSG_DATA(c), (size_t) (n < 64 ? n : 64));
    }
    return m;
}
static const unsigned char *find(const struct msg *m, int level, int type, int len) {
    for (int i = 0; i < m->count; i++)
        if (m->c[i].level == level && m->c[i].type == type)
            return m->c[i].len == len ? m->c[i].data : NULL;
    return NULL;
}

static void put(int s, const char *what) {
    if (write(s, what, strlen(what)) != (ssize_t) strlen(what))
        ck("a write", -errno, 0);
}

static int bound(int family, int type, struct sockaddr_storage *a, socklen_t *len) {
    int s = socket(family, type, 0);
    memset(a, 0, sizeof(*a));
    a->ss_family = (sa_family_t) family;
    *len = family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6);
    if (family == AF_INET)
        ((struct sockaddr_in *) a)->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    else
        ((struct sockaddr_in6 *) a)->sin6_addr = in6addr_loopback;
    if (bind(s, (struct sockaddr *) a, *len) < 0) {
        close(s);
        return -1;
    }
    getsockname(s, (struct sockaddr *) a, len);
    return s;
}

// Whether a timestamp of this option's kind is of the last few seconds.
static bool recent(const struct msg *m, int option) {
    // On a 32-bit guest musl adds the other form of the older two, in its own
    // time_t.
    if (m->count != 1 && !(sizeof(long) == 4 && option < 63 && m->count == 2))
        return false;
    bool ns = option == 35 || option == 64, wide = option >= 63 || sizeof(long) == 8;
    const unsigned char *d = find(m, SOL_SOCKET, option, wide ? 16 : 8);
    if (d == NULL)
        return false;
    long long sec = 0, part = 0;
    if (wide) {
        memcpy(&sec, d, 8);
        memcpy(&part, d + 8, 8);
    } else {
        int v[2];
        memcpy(v, d, 8);
        sec = v[0];
        part = v[1];
    }
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    return now.tv_sec - sec >= 0 && now.tv_sec - sec < 30 && part >= 0 && part < (ns ? 1000000000 : 1000000);
}

static void stamps(void) {
    static const int option[] = {29, 35, 63, 64};
    char label[64];
    for (int i = 0; i < 4; i++) {
        struct sockaddr_storage a;
        socklen_t len;
        int s = bound(AF_INET, SOCK_DGRAM, &a, &len), c = socket(AF_INET, SOCK_DGRAM, 0), p[2];
        connect(c, (struct sockaddr *) &a, len);
        snprintf(label, sizeof(label), "timestamp option %d", option[i]);
        ck(label, set(s, SOL_SOCKET, option[i], 1), 1);
        put(c, "abcd");
        struct msg m = receive(s, 0);
        snprintf(label, sizeof(label), "  a datagram's stamp, %d", option[i]);
        ck(label, recent(&m, option[i]), 1);
        // Any of them turns off whichever is on.
        snprintf(label, sizeof(label), "  off by another's name, %d", option[i]);
        set(s, SOL_SOCKET, option[(i + 1) % 4], 0);
        ck(label, get(s, SOL_SOCKET, option[i]), 0);
        put(c, "abcd");
        m = receive(s, 0);
        ck("  and none comes", m.count, 0);
        close(s);
        close(c);
        if (socketpair(AF_UNIX, SOCK_DGRAM, 0, p) == 0) {
            set(p[0], SOL_SOCKET, option[i], 1);
            put(p[1], "abcd");
            m = receive(p[0], 0);
            snprintf(label, sizeof(label), "  a Unix datagram's, %d", option[i]);
            ck(label, recent(&m, option[i]), 1);
            close(p[0]);
            close(p[1]);
        }
    }
}

static void destinations(void) {
    struct sockaddr_storage a;
    socklen_t len;
    int s = bound(AF_INET, SOCK_DGRAM, &a, &len), c = socket(AF_INET, SOCK_DGRAM, 0);
    connect(c, (struct sockaddr *) &a, len);
    set(s, IPPROTO_IP, 20, 1);
    put(c, "abcd");
    struct msg m = receive(s, 0);
    const unsigned char *d = find(&m, IPPROTO_IP, 20, sizeof(struct sockaddr_in));
    ck("IP_RECVORIGDSTADDR: where it was sent", d != NULL && memcmp(d, &a, 8) == 0, 1);
    ck("  and only that", m.count, 1);
    set(s, IPPROTO_IP, 8, 1);
    set(s, SOL_SOCKET, 75, 1);
    put(c, "abcd");
    m = receive(s, 0);
    d = find(&m, IPPROTO_IP, 8, 12);
    int home = htonl(INADDR_LOOPBACK);
    ck("IP_PKTINFO: an address to answer from", d != NULL && memcmp(d + 4, &home, 4) == 0, 1);
    ck("  and the one it was sent to", d != NULL && memcmp(d + 8, &home, 4) == 0, 1);
    ck("  the other as well", find(&m, IPPROTO_IP, 20, sizeof(struct sockaddr_in)) != NULL, 1);
    d = find(&m, SOL_SOCKET, 36, 4);
    ck("SO_RCVMARK: no mark", d != NULL && memcmp(d, "\0\0\0", 4) == 0, 1);
    close(s);
    close(c);

    s = bound(AF_INET6, SOCK_DGRAM, &a, &len);
    if (s < 0) {
        test_logf("  no IPv6 loopback here\n");
        return;
    }
    c = socket(AF_INET6, SOCK_DGRAM, 0);
    connect(c, (struct sockaddr *) &a, len);
    set(s, IPPROTO_IPV6, 74, 1);
    put(c, "abcd");
    m = receive(s, 0);
    d = find(&m, IPPROTO_IPV6, 74, 28);
    ck("IPV6_RECVORIGDSTADDR: where it was sent", d != NULL && memcmp(d, &a, 24) == 0, 1);
    ck("  and only that", m.count, 1);
    set(s, IPPROTO_IPV6, 66, 1);
    set(c, IPPROTO_IPV6, 67, 2);
    put(c, "abcd");
    m = receive(s, 0);
    d = find(&m, IPPROTO_IPV6, 67, 4);
    ck("IPV6_RECVTCLASS: the class it came with", d != NULL ? d[0] : -1, 2);
    close(s);
    close(c);

    // IPv4 at an IPv6 socket: told of in IPv4's own terms.
    s = socket(AF_INET6, SOCK_DGRAM, 0);
    int off = 0;
    setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off));
    struct sockaddr_in6 any = {.sin6_family = AF_INET6};
    len = sizeof(any);
    if (bind(s, (struct sockaddr *) &any, len) == 0 && getsockname(s, (struct sockaddr *) &any, &len) == 0) {
        struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = any.sin6_port, .sin_addr = {htonl(INADDR_LOOPBACK)}};
        c = socket(AF_INET, SOCK_DGRAM, 0);
        connect(c, (struct sockaddr *) &to, sizeof(to));
        set(s, IPPROTO_IP, 8, 1);
        put(c, "abcd");
        m = receive(s, 0);
        d = find(&m, IPPROTO_IP, 8, 12);
        ck("IP_PKTINFO at an IPv6 socket", d != NULL && memcmp(d + 8, &home, 4) == 0, 1);
        ck("  and only that", m.count, 1);
        close(c);
    }
    close(s);
}

// The process a pidfd is for, -1 for one that has gone, -9 for no pidfd.
static long pidfd_pid(int fd) {
    char path[64], text[512] = "";
    snprintf(path, sizeof(path), "/proc/self/fdinfo/%d", fd);
    int f = open(path, O_RDONLY);
    if (f < 0)
        return -9;
    ssize_t n = read(f, text, sizeof(text) - 1);
    close(f);
    char *at = n > 0 ? strstr(text, "Pid:") : NULL;
    return at != NULL ? atol(at + 4) : -9;
}
static int passed_pidfd(const struct msg *m) {
    const unsigned char *d = find(m, SOL_SOCKET, 4, 4);
    int fd = -1;
    if (d != NULL)
        memcpy(&fd, d, 4);
    return fd;
}
static int peer_pidfd(int s) {
    int fd = -1;
    socklen_t len = sizeof(fd);
    return getsockopt(s, SOL_SOCKET, 77, &fd, &len) < 0 ? -errno : fd;
}

static void peers(void) {
    static const int types[] = {SOCK_STREAM, SOCK_DGRAM, SOCK_SEQPACKET};
    for (int i = 0; i < 3; i++) {
        int p[2], fd;
        if (socketpair(AF_UNIX, types[i], 0, p) < 0)
            continue;
        set(p[0], SOL_SOCKET, 76, 1);
        put(p[1], "abcd");
        struct msg m = receive(p[0], 0);
        fd = passed_pidfd(&m);
        ck("SO_PASSPIDFD: the sender's pidfd", pidfd_pid(fd), getpid());
        ck("  close-on-exec, and only that", m.count == 1 && fcntl(fd, F_GETFD) == FD_CLOEXEC, 1);
        close(fd);
        set(p[0], SOL_SOCKET, SO_PASSCRED, 1);
        put(p[1], "abcd");
        m = receive(p[0], 0);
        ck("  with credentials, after them", m.count == 2 && m.c[0].type == SCM_CREDENTIALS && m.c[1].type == 4, 1);
        close(passed_pidfd(&m));
        fd = peer_pidfd(p[0]);
        ck("SO_PEERPIDFD", pidfd_pid(fd), getpid());
        close(fd);
        close(p[0]);
        close(p[1]);
    }

    // A client that is there, and has gone.
    struct sockaddr_un a = {.sun_family = AF_UNIX}, name;
    a.sun_path[0] = '\0';
    int n = snprintf(a.sun_path + 1, sizeof(a.sun_path) - 1, "sockopt_table.%d", getpid());
    socklen_t alen = (socklen_t) (offsetof(struct sockaddr_un, sun_path) + 1 + (size_t) n), len;
    int l = socket(AF_UNIX, SOCK_STREAM, 0), go[2];
    set(l, SOL_SOCKET, 76, 1);
    if (bind(l, (struct sockaddr *) &a, alen) < 0 || listen(l, 4) < 0 || pipe(go) < 0) {
        ck("a listener", errno, 0);
        return;
    }
    pid_t child = fork();
    if (child == 0) {
        char byte;
        int c = socket(AF_UNIX, SOCK_STREAM, 0);
        close(go[1]);
        if (connect(c, (struct sockaddr *) &a, alen) < 0 || write(c, "abcdefgh", 8) != 8)
            _exit(1);
        _exit(read(go[0], &byte, 1) != 0);
    }
    close(go[0]);
    int s = accept(l, NULL, NULL);
    ck("an accepted socket has its listener's SO_PASSPIDFD", get(s, SOL_SOCKET, 76), 1);
    struct msg m = receive(s, MSG_PEEK);
    ck("MSG_PEEK is not in the flags given back", m.flags & MSG_PEEK, 0);
    close(passed_pidfd(&m));
    m = receive(s, 0);
    int fd = passed_pidfd(&m);
    ck("the client's pidfd with its bytes", pidfd_pid(fd), child);
    close(fd);
    gid_t groups[256];
    len = sizeof(groups);
    ck("SO_PEERGROUPS", getsockopt(s, SOL_SOCKET, 59, groups, &len), 0);
    ck("  as many as we have", len / sizeof(gid_t), getgroups(0, NULL));
    int c = socket(AF_UNIX, SOCK_STREAM, 0);
    connect(c, (struct sockaddr *) &a, alen);
    memset(&name, 0, sizeof(name));
    len = alen;
    ck("SO_PEERNAME", getsockopt(c, SOL_SOCKET, 28, &name, &len), 0);
    ck("  the listener's", memcmp(&name, &a, alen), 0);
    len = sizeof(name);
    ck("  into more room than it takes", getsockopt(c, SOL_SOCKET, 28, &name, &len) < 0 ? errno : 0, EINVAL);

    close(go[1]);
    int status = -1;
    waitpid(child, &status, 0);
    ck("the client is done", status, 0);
    m = receive(s, 0);
    fd = passed_pidfd(&m);
    ck("the pidfd of one that has gone", pidfd_pid(fd), -1);
    struct pollfd p = {.fd = fd, .events = POLLIN};
    ck("  which is readable", poll(&p, 1, 0) == 1 && (p.revents & POLLIN) != 0, 1);
    close(fd);
    fd = peer_pidfd(s);
    ck("SO_PEERPIDFD of it", pidfd_pid(fd), -1);
    close(fd);
    len = sizeof(name);
    ck("getpeername still has a peer", getpeername(s, (struct sockaddr *) &name, &len), 0);
    ck("  which had no name", len, sizeof(sa_family_t));
    close(s);
    // And the other way round: the end with the name closes.
    s = accept(l, NULL, NULL);
    close(s);
    len = sizeof(name);
    memset(&name, 0, sizeof(name));
    ck("getpeername of a server's end that closed", getpeername(c, (struct sockaddr *) &name, &len), 0);
    ck("  has its name", len == alen && memcmp(&name, &a, alen) == 0, 1);
    close(c);
    close(l);

    // A datagram socket's.
    l = socket(AF_UNIX, SOCK_DGRAM, 0);
    c = socket(AF_UNIX, SOCK_DGRAM, 0);
    bind(l, (struct sockaddr *) &a, alen);
    len = sizeof(name);
    ck("getpeername before a datagram socket is connected",
       getpeername(c, (struct sockaddr *) &name, &len) < 0 ? errno : 0, ENOTCONN);
    ck("  connect", connect(c, (struct sockaddr *) &a, alen), 0);
    len = sizeof(name);
    memset(&name, 0, sizeof(name));
    ck("  and after", getpeername(c, (struct sockaddr *) &name, &len), 0);
    ck("  the name", len == alen && memcmp(&name, &a, alen) == 0, 1);
    close(c);
    close(l);
}

static long long wide(int s, int option) {
    long long v = -5;
    socklen_t len = sizeof(v);
    return getsockopt(s, SOL_SOCKET, option, &v, &len) < 0 ? ERR(errno) : v;
}

static void tcp(void) {
    struct sockaddr_storage a;
    socklen_t len;
    int l = bound(AF_INET, SOCK_STREAM, &a, &len);
    set(l, IPPROTO_TCP, 36, 1);
    set(l, IPPROTO_TCP, 25, 4096);
    set(l, IPPROTO_IP, 10, 2);
    listen(l, 4);
    int c = socket(AF_INET, SOCK_STREAM, 0);
    connect(c, (struct sockaddr *) &a, len);
    int s = accept(l, NULL, NULL);
    ck("accepted: TCP_INQ", get(s, IPPROTO_TCP, 36), 1);
    ck("accepted: TCP_NOTSENT_LOWAT", get(s, IPPROTO_TCP, 25), 4096);
    ck("accepted: IP_MTU_DISCOVER", get(s, IPPROTO_IP, 10), 2);
    put(c, "abcdefghij");
    int queued = 0;
    for (int i = 0; i < 500 && queued < 10; i++) {
        usleep(10000);
        ioctl(s, FIONREAD, &queued);
    }
    for (int left = 6; left >= 2; left -= 4) {
        struct msg m = receive(s, 0);
        const unsigned char *d = find(&m, IPPROTO_TCP, 36, 4);
        ck("TCP_INQ: what is left", d != NULL ? d[0] : -1, left);
    }
    receive(s, 0);
    shutdown(c, SHUT_WR);
    struct msg m = receive(s, 0);
    const unsigned char *d = find(&m, IPPROTO_TCP, 36, 4);
    ck("TCP_INQ: 1 at the end", m.got == 0 && d != NULL ? d[0] : -1, 1);
    long long mine = wide(c, 57);
    ck("SO_COOKIE: a number", mine > 0, 1);
    ck("  the same again", wide(c, 57), mine);
    ck("  and no other's", wide(s, 57) != mine && wide(l, 57) != wide(s, 57), 1);
    unsigned mem[9] = {0};
    len = sizeof(mem);
    ck("SO_MEMINFO", getsockopt(s, SOL_SOCKET, 55, mem, &len), 0);
    ck("  nine numbers, with the buffers' sizes", len == sizeof(mem) && mem[1] != 0 && mem[3] != 0, 1);
    ck("SO_MAX_PACING_RATE: none", wide(s, 47), -1);
    ck("  as it is set", (set(s, SOL_SOCKET, 47, 125000), wide(s, 47)), 125000);
    close(s);
    close(c);
    close(l);

    int u = make(UDP4);
    struct { int clock; unsigned flags; } tx = {CLOCK_MONOTONIC, 1}, back = {0, 0};
    ck("SO_TXTIME", setsockopt(u, SOL_SOCKET, 61, &tx, sizeof(tx)), 0);
    len = sizeof(back);
    getsockopt(u, SOL_SOCKET, 61, &back, &len);
    ck("  as it was set", len == sizeof(back) && memcmp(&tx, &back, sizeof(tx)) == 0, 1);
    tx.flags = 8;
    ck("  with a flag there is not", setsockopt(u, SOL_SOCKET, 61, &tx, sizeof(tx)) < 0 ? errno : 0, EINVAL);
    int lo = (int) if_nametoindex("lo");
    char name[IFNAMSIZ] = "";
    ck("SO_BINDTOIFINDEX", set(u, SOL_SOCKET, 62, lo), lo);
    len = sizeof(name);
    getsockopt(u, SOL_SOCKET, SO_BINDTODEVICE, name, &len);
    ck("  by name", strcmp(name, "lo"), 0);
    ck("  and by neither", set(u, SOL_SOCKET, 62, 0), 0);
    ck("IP_UNICAST_IF, an index in network order", set(u, IPPROTO_IP, 50, (int) htonl((unsigned) lo)), (int) htonl((unsigned) lo));
    close(u);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    // (A machine started for this test alone has its loopback down.)
    struct ifreq up = {.ifr_name = "lo"};
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (ioctl(s, SIOCGIFFLAGS, &up) == 0 && !(up.ifr_flags & IFF_UP)) {
        up.ifr_flags |= IFF_UP;
        ioctl(s, SIOCSIFFLAGS, &up);
        usleep(300000);
    }
    close(s);
    table();
    stamps();
    destinations();
    peers();
    tcp();
    return finish_suite("sockopt_table");
}
