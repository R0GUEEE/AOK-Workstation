// How much a unix socket holds before its writer waits, what it says when it is
// full, and how long a datagram may be.
//
// Linux holds a writer to its SO_SNDBUF, 212992 to begin with. AOK had the host's
// sizes: 8 KiB for a stream and 2 for a datagram, so a program that wrote a little
// more before anybody read stood still, a 4 KiB datagram was EMSGSIZE, and a full
// queue was ENOBUFS, also to a sender that would have waited. Linux counts its own
// overhead, so what fits is a range here; this passes on Linux 6.18.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include "test_common.h"

static char data[300000];

static void check(int cond, const char *fmt, ...) {
    va_list args;
    if (cond)
        return;
    printf("FAIL: ");
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    printf("\n");
    failures_total++;
}

static int size_of(int fd, int option) {
    int value = -1;
    socklen_t len = sizeof(value);
    getsockopt(fd, SOL_SOCKET, option, &value, &len);
    return value;
}

static long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}

// Writes of `size` until one is refused; what was taken.
static long fill(int fd, size_t size) {
    long total = 0;
    ssize_t n;
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    while (total < 4000000 && (n = send(fd, data, size, MSG_NOSIGNAL)) > 0)
        total += n;
    return total;
}

static void test_room(int type, const char *name) {
    static const struct { size_t size; int sndbuf; long least; } cases[] = {
        {1000, 0, 60000}, {4096, 0, 100000}, {100000, 0, 200000}, {1000, 20000, 15000}, {4096, 20000, 20000},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int pair[2];
        socketpair(AF_UNIX, type, 0, pair);
        check(size_of(pair[0], SO_SNDBUF) == 212992 && size_of(pair[1], SO_RCVBUF) == 212992,
              "%s: SO_SNDBUF %d, SO_RCVBUF %d", name, size_of(pair[0], SO_SNDBUF), size_of(pair[1], SO_RCVBUF));
        if (cases[i].sndbuf != 0) {
            setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &cases[i].sndbuf, sizeof(int));
            check(size_of(pair[0], SO_SNDBUF) == 2 * cases[i].sndbuf, "%s: SO_SNDBUF after setting it", name);
        }
        long held = fill(pair[0], cases[i].size);
        int err = errno;
        check(held >= cases[i].least && held <= 700000, "%s: %ld held of writes of %zu, SO_SNDBUF %d", name, held,
              cases[i].size, cases[i].sndbuf);
        check(err == EAGAIN, "%s: full is %s", name, strerror(err));
        // All of it, and in order, is there to read.
        long got = 0;
        ssize_t n;
        fcntl(pair[1], F_SETFL, O_NONBLOCK);
        static char back[300000];
        while ((n = recv(pair[1], back, sizeof(back), 0)) > 0)
            got += n;
        check(got == held, "%s: %ld written and %ld read", name, held, got);
        check(send(pair[0], data, cases[i].size, MSG_NOSIGNAL) == (ssize_t) cases[i].size, "%s: room again", name);
        close(pair[0]);
        close(pair[1]);
    }
}

// The longest datagram is SO_SNDBUF less 32.
static void test_longest(int type, const char *name) {
    static const int sndbufs[] = {0, 20000, 4000};
    for (unsigned i = 0; i < 3; i++) {
        int pair[2];
        socketpair(AF_UNIX, type, 0, pair);
        if (sndbufs[i] != 0)
            setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &sndbufs[i], sizeof(int));
        size_t most = (size_t) size_of(pair[0], SO_SNDBUF) - 32;
        for (int call = 0; call < 3; call++) {
            for (size_t size = most; size <= most + 1; size++) {
                struct iovec v = {data, size};
                struct msghdr m = {.msg_iov = &v, .msg_iovlen = 1};
                errno = 0;
                ssize_t n = call == 0 ? write(pair[0], data, size) : call == 1 ? send(pair[0], data, size, 0) :
                    sendmsg(pair[0], &m, 0);
                check(size == most ? n == (ssize_t) size : n < 0 && errno == EMSGSIZE,
                      "%s: %zu bytes with SO_SNDBUF %zu: %zd %s", name, size, most + 32, n, strerror(errno));
                if (n > 0)
                    check(recv(pair[1], data, sizeof(data), 0) == n, "%s: and it comes through whole", name);
            }
        }
        close(pair[0]);
        close(pair[1]);
    }
}

static void *reads_later(void *arg) {
    static char back[300000];
    usleep(200000);
    // All of it: Linux wakes the writer once most has gone, not at the first of it.
    while (recv(*(int *) arg, back, sizeof(back), MSG_DONTWAIT) > 0)
        ;
    return NULL;
}

static void *signals_later(void *arg) {
    usleep(200000);
    pthread_kill(*(pthread_t *) arg, SIGUSR1);
    return NULL;
}

static void handler(int sig) {
    (void) sig;
}

// Full, and the writer waits: for room, for its timeout, or for a signal.
static void test_wait(int type, const char *name) {
    int pair[2];
    socketpair(AF_UNIX, type, 0, pair);
    fill(pair[0], 60000);
    fill(pair[0], 1);
    fcntl(pair[0], F_SETFL, 0);
    struct timeval half = {.tv_usec = 300000}, none = {0};
    setsockopt(pair[0], SOL_SOCKET, SO_SNDTIMEO, &half, sizeof(half));
    long began = now_ms();
    ssize_t n = send(pair[0], data, 1000, MSG_NOSIGNAL);
    int err = errno;
    long took = now_ms() - began;
    check(n < 0 && err == EAGAIN && took >= 250 && took < 3000, "%s: SO_SNDTIMEO: %zd %s after %ld ms", name, n,
          strerror(err), took);
    setsockopt(pair[0], SOL_SOCKET, SO_SNDTIMEO, &none, sizeof(none));

    struct sigaction action = {.sa_handler = handler};
    sigaction(SIGUSR1, &action, NULL);
    pthread_t self = pthread_self(), thread;
    pthread_create(&thread, NULL, signals_later, &self);
    n = send(pair[0], data, 1000, MSG_NOSIGNAL);
    check(n < 0 && errno == EINTR, "%s: a signal ends the wait: %zd %s", name, n, strerror(errno));
    pthread_join(thread, NULL);

    pthread_create(&thread, NULL, reads_later, &pair[1]);
    began = now_ms();
    n = send(pair[0], data, 1000, MSG_NOSIGNAL);
    took = now_ms() - began;
    check(n == 1000 && took >= 100, "%s: waits for room: %zd after %ld ms", name, n, took);
    pthread_join(thread, NULL);
    close(pair[0]);
    close(pair[1]);
}

// One made with connect(2) has the same, at both ends.
static void test_connected(void) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    socklen_t len = (socklen_t) (sizeof(sa_family_t) + 1 +
        (size_t) snprintf(a.sun_path + 1, 60, "unix_socket_room.%d", (int) getpid()));
    int l = socket(AF_UNIX, SOCK_STREAM, 0), c = socket(AF_UNIX, SOCK_STREAM, 0);
    if (bind(l, (struct sockaddr *) &a, len) != 0 || listen(l, 1) != 0 ||
            connect(c, (struct sockaddr *) &a, len) != 0) {
        check(0, "connecting: %s", strerror(errno));
        return;
    }
    long before = fill(c, 4096);    // nobody has accepted it yet
    int s = accept(l, NULL, NULL);
    long back = fill(s, 4096);
    check(before >= 100000 && back >= 100000, "connected: %ld one way and %ld the other", before, back);
    check(size_of(s, SO_SNDBUF) == 212992 && size_of(c, SO_RCVBUF) == 212992, "connected: the sizes");
    close(c);
    close(s);
    close(l);

    // An unconnected datagram, to an address.
    int to = socket(AF_UNIX, SOCK_DGRAM, 0), from = socket(AF_UNIX, SOCK_DGRAM, 0);
    a.sun_path[1] = 'd';
    bind(to, (struct sockaddr *) &a, len);
    ssize_t n = sendto(from, data, 60000, 0, (struct sockaddr *) &a, len);
    check(n == 60000 && recv(to, data, sizeof(data), 0) == 60000, "sendto of 60000: %zd %s", n, strerror(errno));
    int full = 0;
    for (int i = 0; i < 2000 && !full; i++)
        full = sendto(from, data, 1000, MSG_DONTWAIT, (struct sockaddr *) &a, len) < 0;
    check(full && errno == EAGAIN, "sendto a full queue: %s", full ? strerror(errno) : "never full");
    close(to);
    close(from);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    test_room(SOCK_STREAM, "stream");
    test_room(SOCK_DGRAM, "dgram");
    test_room(SOCK_SEQPACKET, "seqpacket");
    test_longest(SOCK_DGRAM, "dgram");
    test_longest(SOCK_SEQPACKET, "seqpacket");
    test_wait(SOCK_STREAM, "stream");
    test_wait(SOCK_DGRAM, "dgram");
    test_connected();
    return finish_suite("unix_socket_room");
}
