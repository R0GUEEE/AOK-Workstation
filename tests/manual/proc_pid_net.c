// /proc/<pid>/net: each process's own network, with /proc/net a link to the
// reader's (proc(5)), and the tables programs read there.
//
// AOK had one /proc/net, always the reader's, and no /proc/<pid>/net at all, so
// nothing could look into a container's network from outside (lsof, ss -N, cat
// /proc/<pid>/net/dev). Of the tables it had the sockets, dev, route and
// if_inet6; its arp named a router nobody had, and its route header was not
// Linux's. netstat -s, nstat, ss -s, tc, netstat -g and scripts that look for
// a container's address in fib_trie read the others.
//
// Runs as root, on real Linux too.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "test_common.h"

// The whole of a file, NULL if it does not open.
static char *slurp(const char *path) {
    static char text[1 << 18];
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return NULL;
    size_t len = 0;
    ssize_t n;
    while (len < sizeof(text) - 1 && (n = read(fd, text + len, sizeof(text) - 1 - len)) > 0)
        len += (size_t) n;
    close(fd);
    text[len] = '\0';
    return text;
}

static char *net_file(pid_t pid, const char *name) {
    static char path[64];
    if (pid == 0)
        snprintf(path, sizeof(path), "/proc/net/%s", name);
    else
        snprintf(path, sizeof(path), "/proc/%d/net/%s", (int) pid, name);
    return slurp(path);
}

static int lines(const char *text) {
    int n = 0;
    for (; text != NULL && *text != '\0'; text++)
        n += *text == '\n';
    return n;
}

static bool has(const char *text, const char *what) {
    return text != NULL && strstr(text, what) != NULL;
}

// Is this inode in a table? It is a column of its own.
static bool names_inode(const char *text, int sock) {
    struct stat st;
    char what[32];
    if (text == NULL || fstat(sock, &st) < 0)
        return false;
    snprintf(what, sizeof(what), " %lu", (unsigned long) st.st_ino);
    for (const char *at = text; (at = strstr(at, what)) != NULL; at++) {
        char after = at[strlen(what)];
        if (after == ' ' || after == '\n' || after == '\0')
            return true;
    }
    return false;
}

static int listener(uint16_t *port) {
    struct sockaddr_in at = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof(at);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (bind(fd, (struct sockaddr *) &at, sizeof(at)) < 0 || listen(fd, 1) < 0 ||
            getsockname(fd, (struct sockaddr *) &at, &len) < 0) {
        close(fd);
        return -1;
    }
    *port = ntohs(at.sin_port);
    return fd;
}

static int loopback_up(void) {
    struct ifreq req = {.ifr_name = "lo"};
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    int err = ioctl(fd, SIOCGIFFLAGS, &req);
    if (err == 0 && !(req.ifr_flags & IFF_UP)) {
        req.ifr_flags |= IFF_UP;
        err = ioctl(fd, SIOCSIFFLAGS, &req);
    }
    close(fd);
    return err;
}

static void test_link(void) {
    char to[64] = "";
    ssize_t n = readlink("/proc/net", to, sizeof(to) - 1);
    test_check_eq("/proc/net is a link", n, 8);
    test_check_eq("  to self/net", strcmp(to, "self/net"), 0);
    struct stat st;
    test_check_eq("/proc/self/net", stat("/proc/self/net", &st), 0);
    test_check_eq("  is a directory anybody may list", st.st_mode, S_IFDIR | 0555);
    test_check_eq("/proc/thread-self/net", stat("/proc/thread-self/net", &st), 0);
    // What is in it is root's, whoever's the process is.
    pid_t child = fork();
    if (child == 0) {
        if (setgid(1234) != 0 || setuid(1234) != 0)
            _exit(9);
        struct stat mine;
        if (stat("/proc/self/net", &mine) != 0 || mine.st_uid != 1234)
            _exit(1);
        if (stat("/proc/self/net/dev", &mine) != 0 || mine.st_uid != 0 || mine.st_mode != (S_IFREG | 0444))
            _exit(2);
        _exit(slurp("/proc/self/net/dev") == NULL ? 3 : 0);
    }
    int status;
    waitpid(child, &status, 0);
    test_check_eq("another user's: the directory theirs, the files root's", status, 0);
}

static void test_tables(void) {
    // Each with a word of its header, or of its first line.
    static const struct { const char *name, *word; } tables[] = {
        {"arp", "IP address"}, {"dev", "Inter-|"}, {"dev_mcast", ""}, {"fib_trie", "Main:"},
        {"icmp", "local_address"}, {"icmp6", "remote_address"}, {"if_inet6", ""}, {"igmp", "Querier"},
        {"igmp6", ""}, {"ipv6_route", ""}, {"netlink", "Groups"}, {"netstat", "TcpExt: SyncookiesSent"},
        {"psched", "000003e8"}, {"raw", "local_address"}, {"raw6", "remote_address"},
        {"route", "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT"},
        {"snmp", "Ip: Forwarding"}, {"snmp6", "Ip6InReceives"}, {"sockstat", "sockets: used"},
        {"sockstat6", "TCP6: inuse"}, {"softnet_stat", ""}, {"tcp", "local_address"},
        {"tcp6", "remote_address"}, {"udp", "local_address"}, {"udp6", "remote_address"}, {"unix", "RefCount"},
    };
    for (size_t i = 0; i < sizeof(tables) / sizeof(tables[0]); i++) {
        const char *text = net_file(0, tables[i].name);
        char what[64];
        snprintf(what, sizeof(what), "/proc/net/%s", tables[i].name);
        test_check_eq(what, text != NULL && strstr(text, tables[i].word) != NULL, 1);
    }

    // Two lines each: names, then as many numbers.
    static const char *const pairs[] = {"snmp", "netstat"};
    for (int i = 0; i < 2; i++) {
        char *text = net_file(0, pairs[i]);
        int groups = 0, uneven = 0;
        while (text != NULL && *text != '\0') {
            int words[2] = {0};
            for (int j = 0; j < 2; j++) {
                char *end = strchr(text, '\n');
                if (end == NULL)
                    break;
                for (char *at = text; at < end; at++)
                    words[j] += *at == ' ';
                text = end + 1;
            }
            groups++;
            uneven += words[0] != words[1] || words[0] == 0;
        }
        test_check_eq(pairs[i], groups >= 2 && uneven == 0, 1);
    }
    test_check_eq("snmp has Udp", has(net_file(0, "snmp"), "\nUdp: InDatagrams "), 1);

    // A line of route is as long as Linux's.
    const char *route = net_file(0, "route");
    test_check_eq("route's header is padded", route != NULL ? (long) (strchr(route, '\n') - route) : 0, 127);

    // A CPU each.
    test_check_eq("softnet_stat has a line for each CPU", lines(net_file(0, "softnet_stat")) > 0, 1);

    // An address of the machine's own, which is what fib_trie is read for.
    test_check_eq("fib_trie has 127.0.0.1", has(net_file(0, "fib_trie"), "|-- 127.0.0.1\n"), 1);
    const char *trie = net_file(0, "fib_trie");
    trie = trie != NULL ? strstr(trie, "|-- 127.0.0.1\n") : NULL;
    test_check_eq("  as this host's", trie != NULL && strncmp(strchr(trie, '\n') + 1 +
            strspn(strchr(trie, '\n') + 1, " "), "/32 host LOCAL\n", 15) == 0, 1);

    struct stat st;
    test_check_eq("dev_snmp6 has lo", stat("/proc/net/dev_snmp6/lo", &st), 0);
    test_check_eq("  which says its number", has(slurp("/proc/net/dev_snmp6/lo"), "ifIndex"), 1);
    test_check_eq("  and not what is not there", stat("/proc/net/dev_snmp6/none", &st) == -1 && errno == ENOENT, 1);
}

static unsigned sockstat(const char *what) {
    const char *text = net_file(0, "sockstat"), *at = text != NULL ? strstr(text, what) : NULL;
    return at != NULL ? (unsigned) atoi(at + strlen(what)) : 0;
}

static void test_sockets(void) {
    unsigned used = sockstat("sockets: used "), raws = sockstat("RAW: inuse "), tcp = sockstat("TCP: inuse ");
    uint16_t port;
    int listening = listener(&port);
    int raw = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP), raw6 = socket(AF_INET6, SOCK_RAW, IPPROTO_ICMPV6);
    int netlink = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE), udp = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_nl to = {.nl_family = AF_NETLINK, .nl_groups = 5};
    bind(netlink, (struct sockaddr *) &to, sizeof(to));
    struct sockaddr_in any = {.sin_family = AF_INET};
    bind(udp, (struct sockaddr *) &any, sizeof(any));

    test_check_eq("tcp lists a listener", names_inode(net_file(0, "tcp"), listening), 1);
    test_check_eq("raw lists a raw socket", names_inode(net_file(0, "raw"), raw), 1);
    test_check_eq("  with its protocol for a port", has(net_file(0, "raw"), "00000000:0001 "), 1);
    test_check_eq("  and udp does not", names_inode(net_file(0, "udp"), raw), 0);
    test_check_eq("raw6 lists one", names_inode(net_file(0, "raw6"), raw6), 1);
    test_check_eq("udp lists a datagram socket", names_inode(net_file(0, "udp"), udp), 1);
    test_check_eq("netlink lists one", names_inode(net_file(0, "netlink"), netlink), 1);
    test_check_eq("  with its groups", has(net_file(0, "netlink"), " 00000005 "), 1);
    test_check_eq("sockstat counts all five", sockstat("sockets: used ") - used, 5);
    test_check_eq("  the raw one", sockstat("RAW: inuse ") - raws, 1);
    test_check_eq("  and the listener", sockstat("TCP: inuse ") - tcp, 1);
    close(listening);
    close(raw);
    close(raw6);
    close(netlink);
    close(udp);
}

// The routes in an IPv6 dump, and the ones in ipv6_route: the same but for the
// last line, which is only in the file.
static void test_route6(void) {
    int fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);
    struct { struct nlmsghdr hdr; struct rtmsg msg; } req = {
        {.nlmsg_len = sizeof(req), .nlmsg_type = RTM_GETROUTE, .nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP},
        {.rtm_family = AF_INET6},
    };
    send(fd, &req, sizeof(req), 0);
    static char reply[1 << 16];
    int locals = 0, others = 0;
    for (bool done = false; !done; ) {
        ssize_t n = recv(fd, reply, sizeof(reply), 0);
        if (n <= 0)
            break;
        size_t left = (size_t) n;
        for (struct nlmsghdr *at = (struct nlmsghdr *) reply; NLMSG_OK(at, left); at = NLMSG_NEXT(at, left)) {
            if (at->nlmsg_type == NLMSG_DONE || at->nlmsg_type == NLMSG_ERROR) {
                done = true;
                break;
            }
            const struct rtmsg *msg = NLMSG_DATA(at);
            others += msg->rtm_family != AF_INET6;
            locals += msg->rtm_family == AF_INET6 && msg->rtm_type == RTN_LOCAL && msg->rtm_dst_len == 128;
        }
    }
    close(fd);
    int in_file = 0;
    const char *text = net_file(0, "ipv6_route");
    for (const char *at = text; at != NULL && (at = strstr(at, " 80200001 ")) != NULL; at++)
        in_file++;
    test_check_eq("an IPv6 route dump has no other family's", others, 0);
    test_check_eq("  and as many routes to this host as ipv6_route", locals, in_file);
    test_check_eq("  ::1 among them", has(text, "00000000000000000000000000000001 80 "), 1);
}

static void test_other_network(void) {
    int up[2], down[2];
    if (pipe(up) < 0 || pipe(down) < 0)
        return;
    pid_t child = fork();
    if (child == 0) {
        uint16_t port = 0;
        if (unshare(CLONE_NEWNET) < 0) {
            port = (uint16_t) -1;
        } else {
            loopback_up();
            listener(&port);
        }
        if (write(up[1], &port, sizeof(port)) < 0 || read(down[0], &port, 1) < 0)
            _exit(1);
        _exit(0);
    }
    uint16_t theirs = 0, mine = 0;
    if (read(up[0], &theirs, sizeof(theirs)) != sizeof(theirs))
        theirs = 0;
    if (theirs == (uint16_t) -1) {
        printf("skip: no network namespaces here\n");
    } else {
        int fd = listener(&mine);
        char row_theirs[32], row_mine[32];
        snprintf(row_theirs, sizeof(row_theirs), "0100007F:%04X ", theirs);
        snprintf(row_mine, sizeof(row_mine), "0100007F:%04X ", mine);
        test_check_eq("another network's tcp has its listener", has(net_file(child, "tcp"), row_theirs), 1);
        if (mine != theirs)
            test_check_eq("  and not ours", has(net_file(child, "tcp"), row_mine), 0);
        test_check_eq("  ours is in ours", has(net_file(getpid(), "tcp"), row_mine), 1);
        if (mine != theirs)
            test_check_eq("  and theirs is not", has(net_file(0, "tcp"), row_theirs), 0);
        test_check_eq("its dev has lo alone", lines(net_file(child, "dev")), 3);
        test_check_eq("its fib_trie has 127.0.0.1", has(net_file(child, "fib_trie"), "|-- 127.0.0.1\n"), 1);
        test_check_eq("its sockstat has one socket", has(net_file(child, "sockstat"), "sockets: used 1\n"), 1);
        char path[64];
        snprintf(path, sizeof(path), "/proc/%d/task/%d/net/dev", (int) child, (int) child);
        test_check_eq("task/<tid>/net is the same", lines(slurp(path)), 3);

        // A file that is open goes on being about that network.
        snprintf(path, sizeof(path), "/proc/%d/net/dev", (int) child);
        int open_file = open(path, O_RDONLY);
        static char text[4096];
        ssize_t n = read(open_file, text, sizeof(text) - 1);
        text[n > 0 ? n : 0] = '\0';
        test_check_eq("an open one reads", lines(text), 3);
        close(open_file);
        close(fd);
    }
    if (write(down[1], "", 1) < 0)
        perror("write");
    siginfo_t info;
    waitid(P_PID, (id_t) child, &info, WEXITED | WNOWAIT);
    // Ended and not waited for: it has no network any more.
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/net/dev", (int) child);
    test_check_eq("a zombie has none", open(path, O_RDONLY), -1);
    waitpid(child, NULL, 0);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    if (geteuid() != 0) {
        printf("SKIP: needs root\n");
        return 0;
    }
    loopback_up();
    alarm(60);
    test_link();
    test_tables();
    test_sockets();
    test_route6();
    test_other_network();
    return finish_suite("proc_pid_net");
}
