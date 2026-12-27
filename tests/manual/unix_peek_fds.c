// A MSG_PEEK of a message with descriptors in it gives descriptors too, its own, and
// the read that follows still has them. AOK left them out, on datagram and
// SEQPACKET sockets; on a stream it does still (docs/TODO.md), so that is only
// checked for not losing them. Measured on Linux 6.18.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>
#include "test_common.h"

static void check(int ok, const char *kind, const char *what, long got) {
    if (!ok) {
        failures_total++;
        printf("FAIL: %s, %s: %ld (%s)\n", kind, what, got, strerror(errno));
    }
}
#define FDS 2
struct message {
    char data[8];
    int fd[FDS];
    int fds;
};
static long transfer(int sock, struct message *m, int flags, int sending, int room) {
    union {
        char b[CMSG_SPACE(FDS * sizeof(int))];
        struct cmsghdr align;
    } u;
    memset(&u, 0, sizeof(u));
    struct iovec iov = {m->data, 5};
    struct msghdr h = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = room ? u.b : NULL,
        .msg_controllen = room ? sizeof(u.b) : 0};
    if (sending) {
        struct cmsghdr *c = CMSG_FIRSTHDR(&h);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(FDS * sizeof(int));
        memcpy(CMSG_DATA(c), m->fd, FDS * sizeof(int));
        return sendmsg(sock, &h, flags);
    }
    m->fds = 0;
    long got = recvmsg(sock, &h, flags);
    struct cmsghdr *c = got >= 0 ? CMSG_FIRSTHDR(&h) : NULL;
    if (c != NULL && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
        m->fds = (int) ((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        memcpy(m->fd, CMSG_DATA(c), m->fds * sizeof(int));
    }
    return got;
}
static int same_files(const struct message *m, const struct stat *want) {
    for (int i = 0; i < FDS; i++) {
        struct stat s;
        if (fstat(m->fd[i], &s) != 0 || s.st_ino != want[i].st_ino || s.st_dev != want[i].st_dev)
            return 0;
    }
    return 1;
}
static void close_all(struct message *m) {
    for (int i = 0; i < m->fds; i++)
        close(m->fd[i]);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    const struct {
        int type;
        const char *name;
    } kinds[] = {{SOCK_DGRAM, "dgram"}, {SOCK_SEQPACKET, "seqpacket"}, {SOCK_STREAM, "stream"}};
    for (int k = 0; k < 3; k++) {
        const char *name = kinds[k].name;
        int sv[2];
        struct message out = {.data = "hello"}, in = {.fds = 0};
        struct stat want[FDS];
        socketpair(AF_UNIX, kinds[k].type, 0, sv);
        out.fd[0] = open("/dev/null", O_RDONLY);
        out.fd[1] = open("/proc/self/exe", O_RDONLY);
        for (int i = 0; i < FDS; i++)
            fstat(out.fd[i], &want[i]);
        long r = transfer(sv[0], &out, 0, 1, 1);
        check(r == 5, name, "sent", r);
        for (int i = 0; i < FDS; i++)
            close(out.fd[i]);
        int before = dup(0);
        close(before);
        for (int i = 0; i < 2; i++) {
            r = transfer(sv[1], &in, MSG_PEEK, 0, 1);
            check(r == 5 && memcmp(in.data, "hello", 5) == 0, name, "peeked", r);
            if (kinds[k].type != SOCK_STREAM)
                check(in.fds == FDS && same_files(&in, want), name, "a peek's descriptors", in.fds);
            close_all(&in);
        }
        // Looked at with nowhere to put them, there are none to close.
        r = transfer(sv[1], &in, MSG_PEEK, 0, 0);
        check(r == 5 && in.fds == 0, name, "peeked with no room", r);
        int after = dup(0);
        close(after);
        check(after == before, name, "none left open", after - before);
        r = transfer(sv[1], &in, 0, 0, 1);
        check(r == 5 && in.fds == FDS && same_files(&in, want), name, "the read has them all the same", in.fds);
        close_all(&in);
        close(sv[0]);
        close(sv[1]);
    }
    return finish_suite("unix_peek_fds");
}
