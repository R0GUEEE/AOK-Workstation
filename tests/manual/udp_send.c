// Sends on a datagram socket that are more than one datagram handed over:
// UDP_SEGMENT, UDP_CORK and MSG_MORE, the control messages that say how one
// goes, a connected socket sending past its peer, and datagrams of any size.
//
//   Control messages were not looked at, so a server that answered from the
//   address it was asked at, or marked a packet for ECN, did neither and was not
//   told. UDP_SEGMENT, which QUIC servers send with, was refused. MSG_MORE sent
//   two datagrams for one. sendto() with an address on a connected socket was
//   EISCONN, a datagram over 9 KiB EMSGSIZE, and FIONREAD counted every datagram
//   there was, with their addresses.
//
// Measured on Linux 6.18, arm64.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include "test_common.h"

enum { SEGMENT = 103, CORK = 1 };

static void ck(const char *label, long got, long want) {
    if (got != want)
        failf(label, (uint64_t) got, 0, 0, (uint64_t) want, 0, 0);
    test_logf("  %-52s got=%-8ld want=%ld\n", label, got, want);
}

static char out[70000], in[70000];
static int family;
static socklen_t name_size;

static int bound(struct sockaddr_storage *a) {
    int s = socket(family, SOCK_DGRAM, 0), one = 1, room = 1 << 20;
    memset(a, 0, sizeof(*a));
    a->ss_family = family;
    if (family == AF_INET)
        ((struct sockaddr_in *) a)->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    else
        ((struct sockaddr_in6 *) a)->sin6_addr = in6addr_loopback;
    if (s < 0 || bind(s, (struct sockaddr *) a, name_size) < 0)
        return -1;
    socklen_t len = sizeof(*a);
    getsockname(s, (struct sockaddr *) a, &len);
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, &room, sizeof(room));
    if (family == AF_INET) {
        setsockopt(s, IPPROTO_IP, IP_RECVTOS, &one, sizeof(one));
        setsockopt(s, IPPROTO_IP, IP_RECVTTL, &one, sizeof(one));
    } else {
        setsockopt(s, IPPROTO_IPV6, IPV6_RECVTCLASS, &one, sizeof(one));
        setsockopt(s, IPPROTO_IPV6, IPV6_RECVHOPLIMIT, &one, sizeof(one));
    }
    return s;
}
static in_port_t port(const struct sockaddr_storage *a) {
    return ((const struct sockaddr_in *) a)->sin_port; // in the same place in both
}

// What arrived, as "size size ..."; and of the last one its class, its hops and
// its sender's port.
static int got_tos, got_ttl;
static in_port_t got_port;
static const char *arrived(int s) {
    static char text[2048];
    size_t at = 0;
    text[0] = '\0';
    got_tos = got_ttl = -1;
    struct pollfd p = {.fd = s, .events = POLLIN};
    while (poll(&p, 1, at == 0 ? 500 : 60) > 0) {
        char control[256];
        struct sockaddr_storage from;
        struct iovec iov = {in, sizeof(in)};
        struct msghdr m = {.msg_name = &from, .msg_namelen = sizeof(from), .msg_iov = &iov, .msg_iovlen = 1,
            .msg_control = control, .msg_controllen = sizeof(control)};
        ssize_t n = recvmsg(s, &m, MSG_DONTWAIT);
        if (n < 0)
            break;
        got_port = port(&from);
        for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c != NULL; c = CMSG_NXTHDR(&m, c)) {
            if ((c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_TOS) ||
                    (c->cmsg_level == IPPROTO_IPV6 && c->cmsg_type == IPV6_TCLASS))
                got_tos = *(unsigned char *) CMSG_DATA(c);
            else
                memcpy(&got_ttl, CMSG_DATA(c), sizeof(got_ttl));
        }
        at += snprintf(text + at, sizeof(text) - at, at != 0 ? " %zd" : "%zd", n);
        if (at > sizeof(text) - 16)
            break;
    }
    return text;
}
static void ck_arrived(const char *label, int s, const char *want) {
    const char *got = arrived(s);
    if (strcmp(got, want) != 0) {
        printf("%s: arrived \"%s\", want \"%s\"\n", label, got, want);
        failf(label, 0, 0, 0, 1, 0, 0);
    }
    test_logf("  %-52s \"%s\"\n", label, got);
}

static long result(long n) {
    return n < 0 ? -errno : n;
}
static long to(int s, size_t len, struct sockaddr_storage *a, int flags) {
    return result(sendto(s, out, len, flags, (struct sockaddr *) a, a != NULL ? name_size : 0));
}
static long set(int s, int option, int value) {
    return result(setsockopt(s, IPPROTO_UDP, option, &value, sizeof(value)));
}
// 250 bytes in two parts with one control message.
static long with(int s, struct sockaddr_storage *a, int level, int type, const void *data, size_t len) {
    char control[128] = {0};
    struct iovec iov[2] = {{out, 100}, {out + 100, 150}};
    struct msghdr m = {.msg_name = a, .msg_namelen = a != NULL ? name_size : 0, .msg_iov = iov, .msg_iovlen = 2,
        .msg_control = control, .msg_controllen = CMSG_SPACE(len)};
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    c->cmsg_level = level;
    c->cmsg_type = type;
    c->cmsg_len = CMSG_LEN(len);
    memcpy(CMSG_DATA(c), data, len);
    return result(sendmsg(s, &m, 0));
}
static long with_int(int s, struct sockaddr_storage *a, int level, int type, int value) {
    return with(s, a, level, type, &value, sizeof(value));
}

static void segments(int tx, int rx, struct sockaddr_storage *a) {
    ck("UDP_SEGMENT -1", set(tx, SEGMENT, -1), -EINVAL);
    ck("UDP_SEGMENT 65536", set(tx, SEGMENT, 65536), -EINVAL);
    ck("UDP_SEGMENT 100", set(tx, SEGMENT, 100), 0);
    int v = 0;
    socklen_t len = sizeof(v);
    getsockopt(tx, IPPROTO_UDP, SEGMENT, &v, &len);
    ck("... read back", v, 100);
    ck("100 of 100", to(tx, 100, a, 0), 100);
    ck_arrived("... is one", rx, "100");
    ck("250 of 100", to(tx, 250, a, 0), 250);
    ck_arrived("... are three", rx, "100 100 50");
    ck("... the last from where it should be", in[0], out[200]);
    ck("128 of them", to(tx, 12800, a, 0), 12800);
    int count = 0;
    for (const char *c = arrived(rx); *c != '\0'; c++)
        count += *c == ' ';
    ck("... arrive", count + 1, 128);
    ck("more than 128", to(tx, 12801, a, 0), -EINVAL);
    ck("more than a datagram holds", to(tx, 66000, a, 0), -EMSGSIZE);
    uint16_t size = 200;
    ck("a message's own size", with(tx, a, IPPROTO_UDP, SEGMENT, &size, sizeof(size)), 250);
    ck_arrived("... is over the socket's", rx, "200 50");
    size = 0;
    ck("a message with none", with(tx, a, IPPROTO_UDP, SEGMENT, &size, sizeof(size)), 250);
    ck_arrived("... goes whole", rx, "250");
    ck("a size in an int", with_int(tx, a, IPPROTO_UDP, SEGMENT, 100), -EINVAL);
    ck("no such message", with(tx, a, IPPROTO_UDP, 99, &size, sizeof(size)), -EINVAL);
    ck("UDP_SEGMENT 0", set(tx, SEGMENT, 0), 0);
    ck("250", to(tx, 250, a, 0), 250);
    ck_arrived("... go whole", rx, "250");
}

static void corks(int tx, int rx, struct sockaddr_storage *a) {
    ck("MSG_MORE", to(tx, 10, a, MSG_MORE), 10);
    ck("... and the rest", to(tx, 20, a, 0), 20);
    ck_arrived("... are one", rx, "30");
    ck("UDP_CORK", set(tx, CORK, 1), 0);
    ck("10", to(tx, 10, a, 0), 10);
    ck("20", to(tx, 20, a, 0), 20);
    struct pollfd p = {.fd = rx, .events = POLLIN};
    ck("nothing yet", poll(&p, 1, 60), 0);
    ck("uncorked", set(tx, CORK, 0), 0);
    ck_arrived("... they are one", rx, "30");
    int s = socket(family, SOCK_DGRAM, 0);
    ck("MSG_MORE to nobody", to(s, 5, NULL, MSG_MORE), -EDESTADDRREQ);
    close(s);
}

static void past_the_peer(void) {
    struct sockaddr_storage a, b, c;
    int first = bound(&a), other = bound(&b), s = bound(&c);
    ck("connect", connect(s, (struct sockaddr *) &a, name_size), 0);
    ck("sendto another", to(s, 7, &b, 0), 7);
    ck_arrived("... arrives", other, "7");
    ck("... from the same port", got_port == port(&c), 1);
    ck("sendto the peer", to(s, 8, &a, 0), 8);
    ck_arrived("... arrives", first, "8");
    ck("sendmsg to another", with_int(s, &b, family == AF_INET ? IPPROTO_IP : IPPROTO_IPV6,
        family == AF_INET ? IP_TOS : IPV6_TCLASS, 2), 250);
    ck_arrived("... arrives", other, "250");
    ck("... with its class", got_tos, 2);
    ck("the other's answer", to(other, 9, &c, 0), 9);
    ck_arrived("... is not for a connected socket", s, "");
    ck("a send still goes to the peer", to(s, 5, NULL, 0), 5);
    ck_arrived("... and arrives", first, "5");
    close(first);
    close(other);
    close(s);
}

static void sizes(int tx, int rx, struct sockaddr_storage *a) {
    long max = family == AF_INET ? 65507 : 65527;
    ck("the largest datagram", to(tx, (size_t) max, a, 0), max);
    char want[16];
    snprintf(want, sizeof(want), "%ld", max);
    ck_arrived("... arrives", rx, want);
    ck("one more", to(tx, (size_t) max + 1, a, 0), -EMSGSIZE);
    int small = 4096;
    setsockopt(tx, SOL_SOCKET, SO_SNDBUF, &small, sizeof(small));
    ck("20000 with a small SO_SNDBUF", to(tx, 20000, a, 0), 20000);
    ck_arrived("... arrive", rx, "20000");
    to(tx, 250, a, 0);
    to(tx, 30, a, 0);
    usleep(60000);
    int next = -1;
    ioctl(rx, FIONREAD, &next);
    ck("FIONREAD is the next one's size", next, 250);
    ck_arrived("both", rx, "250 30");
}

static void controls4(int tx, int rx, struct sockaddr_storage *a) {
    ck("IP_TOS", with_int(tx, a, IPPROTO_IP, IP_TOS, 2), 250);
    ck_arrived("... arrives", rx, "250");
    ck("... as it was", got_tos, 2);
    ck("IP_TOS in a byte", with(tx, a, IPPROTO_IP, IP_TOS, "\x01", 1), 250);
    arrived(rx);
    ck("... as it was", got_tos, 1);
    ck("IP_TTL", with_int(tx, a, IPPROTO_IP, IP_TTL, 9), 250);
    arrived(rx);
    ck("... as it was", got_ttl, 9);
    ck("without", to(tx, 5, a, 0), 5);
    arrived(rx);
    ck("... the socket's TTL", got_ttl, 64);
    ck("... and TOS", got_tos, 0);
    ck("IP_TOS 256", with_int(tx, a, IPPROTO_IP, IP_TOS, 256), -EINVAL);
    ck("IP_TTL 0", with_int(tx, a, IPPROTO_IP, IP_TTL, 0), -EINVAL);
    ck("IP_TTL in a byte", with(tx, a, IPPROTO_IP, IP_TTL, "\x09", 1), -EINVAL);
    ck("no such message", with_int(tx, a, IPPROTO_IP, 99, 1), -EINVAL);
    ck("nor at the socket's level", with_int(tx, a, SOL_SOCKET, 99, 1), -EINVAL);
    ck("another level's", with_int(tx, a, 255, 1, 1), 250);
    arrived(rx);
    struct in_pktinfo info = {.ipi_spec_dst.s_addr = htonl(INADDR_LOOPBACK)};
    ck("IP_PKTINFO", with(tx, a, IPPROTO_IP, IP_PKTINFO, &info, sizeof(info)), 250);
    ck_arrived("... arrives", rx, "250");
    ck("IP_PKTINFO, short", with(tx, a, IPPROTO_IP, IP_PKTINFO, &info, 8), -EINVAL);
    info.ipi_spec_dst.s_addr = inet_addr("192.0.2.77");
    ck("... from an address not ours", with(tx, a, IPPROTO_IP, IP_PKTINFO, &info, sizeof(info)) < 0, 1);
    info.ipi_spec_dst.s_addr = 0;
    info.ipi_ifindex = 9977;
    ck("... by no such interface", with(tx, a, IPPROTO_IP, IP_PKTINFO, &info, sizeof(info)), -ENODEV);
    ck_arrived("none of those", rx, "");
}

static void controls6(int tx, int rx, struct sockaddr_storage *a) {
    ck("IPV6_TCLASS", with_int(tx, a, IPPROTO_IPV6, IPV6_TCLASS, 2), 250);
    ck_arrived("... arrives", rx, "250");
    ck("... as it was", got_tos, 2);
    ck("IPV6_HOPLIMIT", with_int(tx, a, IPPROTO_IPV6, IPV6_HOPLIMIT, 9), 250);
    arrived(rx);
    ck("... as it was", got_ttl, 9);
    ck("IPV6_TCLASS 256", with_int(tx, a, IPPROTO_IPV6, IPV6_TCLASS, 256), -EINVAL);
    ck("IPV6_HOPLIMIT 256", with_int(tx, a, IPPROTO_IPV6, IPV6_HOPLIMIT, 256), -EINVAL);
    ck("no such message", with_int(tx, a, IPPROTO_IPV6, 99, 1), -EINVAL);
    struct in6_pktinfo info = {.ipi6_addr = in6addr_loopback};
    ck("IPV6_PKTINFO", with(tx, a, IPPROTO_IPV6, IPV6_PKTINFO, &info, sizeof(info)), 250);
    ck_arrived("... arrives", rx, "250");
    inet_pton(AF_INET6, "2001:db8::77", &info.ipi6_addr);
    ck("... from an address not ours", with(tx, a, IPPROTO_IPV6, IPV6_PKTINFO, &info, sizeof(info)), -EINVAL);
    memset(&info, 0, sizeof(info));
    info.ipi6_ifindex = 9977;
    ck("... by no such interface", with(tx, a, IPPROTO_IPV6, IPV6_PKTINFO, &info, sizeof(info)), -ENODEV);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    for (size_t i = 0; i < sizeof(out); i++)
        out[i] = (char) (i / 100 + i);
    // (A kernel just started has its loopback interface down.)
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct ifreq lo = {.ifr_name = "lo"};
    if (ioctl(s, SIOCGIFFLAGS, &lo) == 0 && !(lo.ifr_flags & IFF_UP)) {
        lo.ifr_flags |= IFF_UP;
        ioctl(s, SIOCSIFFLAGS, &lo);
        sleep(1);
    }
    close(s);
    for (int v6 = 0; v6 < 2; v6++) {
        family = v6 ? AF_INET6 : AF_INET;
        name_size = v6 ? sizeof(struct sockaddr_in6) : sizeof(struct sockaddr_in);
        struct sockaddr_storage a;
        int rx = bound(&a), tx = socket(family, SOCK_DGRAM, 0);
        if (rx < 0) {
            if (v6) {
                printf("no IPv6 loopback, so IPv4 only\n");
                break;
            }
            ck("a socket on the loopback", -errno, 0);
            break;
        }
        test_logf("IPv%d\n", v6 ? 6 : 4);
        segments(tx, rx, &a);
        corks(tx, rx, &a);
        if (v6)
            controls6(tx, rx, &a);
        else
            controls4(tx, rx, &a);
        sizes(tx, rx, &a);
        past_the_peer();
        close(rx);
        close(tx);
    }
    return finish_suite("udp_send");
}
