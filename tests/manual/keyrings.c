// add_key(2), request_key(2), keyctl(2), /proc/keys and /proc/key-users.
//
// What a key is, who may do what to it, whose keyrings a fork, an exec, a thread
// and a set-user-ID change leave a task with, and what a user may have of them.
// All of it answered by Linux 6.18 first. Needs root.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/fsuid.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

enum { GET_ID, JOIN, UPDATE, REVOKE, CHOWN, SETPERM, DESCRIBE, CLEAR, LINK, UNLINK, SEARCH, READ,
    SET_TIMEOUT = 15, TO_PARENT = 18, INVALIDATE = 21, RESTRICT = 29, MOVE, CAPABILITIES };
enum { THREAD = -1, PROCESS = -2, SESSION = -3, USER = -4, USER_SESSION = -5 };

static int failures, checks;
static void check(int ok, const char *what, long got) {
    checks++;
    if (!ok) {
        failures++;
        printf("FAIL: %s: %ld (%s)\n", what, got, got < 0 ? strerror((int) -got) : "");
        fflush(stdout);
    }
}
#define IS(what, value, want) do { long got_ = (value); check(got_ == (long) (want), what, got_); } while (0)

static long keyctl(int cmd, long a, long b, long c, long d) {
    long r = syscall(SYS_keyctl, cmd, a, b, c, d);
    return r < 0 ? -errno : r;
}
static long add(const char *type, const char *desc, const void *data, size_t len, long ring) {
    long r = syscall(SYS_add_key, type, desc, data, len, ring);
    return r < 0 ? -errno : r;
}
static long request(const char *type, const char *desc, long dest) {
    long r = syscall(SYS_request_key, type, desc, NULL, dest);
    return r < 0 ? -errno : r;
}
static const char *describe(long key) {
    static char text[5000];
    long r = keyctl(DESCRIBE, key, (long) text, sizeof(text), 0);
    if (r < 0)
        snprintf(text, sizeof(text), "%s", strerror((int) -r));
    return text;
}
static void described(const char *what, long key, const char *want) {
    const char *got = describe(key);
    if (strcmp(got, want) != 0)
        printf("(%s, not %s)\n", got, want);
    check(strcmp(got, want) == 0, what, 0);
}
static long id(int special) {
    return keyctl(GET_ID, special, 0, 0, 0);
}
static int holds(long ring, long key) {
    int keys[64];
    long r = keyctl(READ, ring, (long) keys, sizeof(keys), 0);
    for (long i = 0; i < r / 4 && i < 64; i++)
        if (keys[i] == key)
            return 1;
    return 0;
}
// A child's failures are the test's.
static int waited(pid_t pid) {
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        failures++;
        printf("FAIL: a child ended with %#x\n", status);
        return 0;
    }
    return 1;
}
#define CHILD(...) do { fflush(stdout); pid_t pid_ = fork(); if (pid_ == 0) { failures = 0; __VA_ARGS__; \
        fflush(stdout); _exit(failures != 0); } waited(pid_); } while (0)
static void become(uid_t uid) {
    if (setresgid(uid, uid, uid) < 0 || setresuid(uid, uid, uid) < 0)
        check(0, "setresuid", -errno);
}

static void contents(void) {
    char buf[64];
    long ring = add("keyring", "ring", NULL, 0, PROCESS), key = add("user", "name", "hello", 5, ring);
    check(ring > 0 && key > 0, "a keyring and a key in it", key);
    described("the key", key, "user;0;0;3f010000;name");
    described("the keyring", ring, "keyring;0;0;3f010000;ring");
    IS("read", keyctl(READ, key, (long) buf, sizeof(buf), 0), 5);
    check(memcmp(buf, "hello", 5) == 0, "what it says", 0);
    strcpy(buf, "zz");
    IS("read into too little", keyctl(READ, key, (long) buf, 2, 0), 5);
    check(strcmp(buf, "zz") == 0, "copies nothing", 0);
    IS("the same again", add("user", "name", "world!", 6, ring), key);
    IS("holds the new", keyctl(READ, key, (long) buf, sizeof(buf), 0), 6);
    IS("update", keyctl(UPDATE, key, (long) "x", 1, 0), 0);
    IS("update to nothing", keyctl(UPDATE, key, 0, 0, 0), -EINVAL);
    IS("request", request("user", "name", 0), key);
    IS("request what is not there", request("user", "none", 0), -ENOKEY);
    IS("search", keyctl(SEARCH, ring, (long) "user", (long) "name", 0), key);
    IS("the wrong type", keyctl(SEARCH, ring, (long) "logon", (long) "name", 0), -ENOKEY);
    IS("no such type", add("nosuch", "a", "a", 1, ring), -ENODEV);
    IS("a type with a dot", add(".a", "a", "a", 1, ring), -EPERM);
    IS("no description", add("user", "", "a", 1, ring), -EINVAL);
    IS("no contents", add("user", "a", NULL, 0, ring), -EINVAL);
    IS("contents at nothing", add("user", "a", NULL, 4, ring), -EFAULT);
    IS("into a key", add("user", "a", "a", 1, key), -ENOTDIR);
    IS("a keyring in itself", keyctl(LINK, ring, ring, 0, 0), -EDEADLK);
    long below = add("keyring", "below", NULL, 0, ring);
    IS("a keyring in one below it", keyctl(LINK, ring, below, 0, 0), -EDEADLK);
    long deep = add("user", "deep", "d", 1, below);
    IS("found further down", request("user", "deep", 0), deep);
    IS("moved", keyctl(MOVE, deep, below, ring, 0), 0);
    check(holds(ring, deep) && !holds(below, deep), "is where it was moved", 0);
    IS("moved from where it is not", keyctl(MOVE, deep, below, ring, 0), -ENOENT);
    IS("unlinked", keyctl(UNLINK, deep, ring, 0, 0), 0);
    check(!holds(ring, deep), "is not there", 0);

    long logon = add("logon", "svc:pw", "secret", 6, ring);
    described("a logon key", logon, "logon;0;0;3d010000;svc:pw");
    IS("cannot be read", keyctl(READ, logon, (long) buf, sizeof(buf), 0), -EOPNOTSUPP);
    IS("has a service", add("logon", "pw", "secret", 6, ring), -EINVAL);

    IS("no permissions", keyctl(SETPERM, key, 0, 0, 0), 0);
    IS("cannot be read either", keyctl(READ, key, (long) buf, sizeof(buf), 0), -EACCES);
    key = add("user", "going", "g", 1, ring);
    IS("a time to live", keyctl(SET_TIMEOUT, key, 1, 0, 0), 0);
    IS("is still there", keyctl(READ, key, (long) buf, sizeof(buf), 0), 1);
    sleep(2);
    IS("has expired", keyctl(READ, key, (long) buf, sizeof(buf), 0), -EKEYEXPIRED);
    key = add("user", "revoked", "g", 1, ring);
    IS("revoke", keyctl(REVOKE, key, 0, 0, 0), 0);
    IS("is revoked", keyctl(READ, key, (long) buf, sizeof(buf), 0), -EKEYREVOKED);
    long again = add("user", "revoked", "g", 1, ring);
    check(again > 0 && again != key, "a new one in its place", again);
    IS("invalidate", keyctl(INVALIDATE, again, 0, 0, 0), 0);
    IS("cannot be found", request("user", "revoked", 0), -ENOKEY);
    IS("clear", keyctl(CLEAR, ring, 0, 0, 0), 0);
    IS("is empty", keyctl(READ, ring, 0, 0, 0), 0);
    IS("restrict", keyctl(RESTRICT, ring, 0, 0, 0), 0);
    IS("takes no more", add("user", "a", "a", 1, ring), -EPERM);
    IS("no such command", keyctl(200, 0, 0, 0, 0), -EOPNOTSUPP);
}

static void *thread(void *arg) {
    long *was = arg;
    IS("a thread's session keyring", id(SESSION), was[0]);
    IS("a thread's process keyring", id(PROCESS), was[1]);
    long own = id(THREAD);
    check(own > 0 && own != was[2], "a thread's own", own);
    return NULL;
}

static void processes(const char *self) {
    long session = keyctl(JOIN, 0, 0, 0, 0), process = keyctl(GET_ID, PROCESS, 1, 0, 0),
        own = keyctl(GET_ID, THREAD, 1, 0, 0);
    check(session > 0 && process > 0 && own > 0, "three keyrings", session);
    described("a session keyring", session, "keyring;0;0;3f030000;_ses");
    described("a process keyring", process, "keyring;0;0;3f010000;_pid");
    long key = add("user", "kept", "k", 1, SESSION);
    long was[] = {session, process, own};
    pthread_t t;
    pthread_create(&t, NULL, thread, was);
    pthread_join(t, NULL);
    CHILD({
        IS("a child's session keyring", id(SESSION), session);
        IS("a child's process keyring", id(PROCESS), -ENOKEY);
        IS("a child's thread keyring", id(THREAD), -ENOKEY);
        IS("a child finds the key", request("user", "kept", 0), key);
        long new = keyctl(JOIN, 0, 0, 0, 0);
        check(new > 0 && new != session, "a session keyring of its own", new);
        IS("does not find it from there", request("user", "kept", 0), -ENOKEY);
    });
    IS("the parent's is as it was", id(SESSION), session);
    char want[64];
    snprintf(want, sizeof(want), "%ld", session);
    CHILD({
        keyctl(GET_ID, PROCESS, 1, 0, 0);
        execl(self, self, "exec", want, (char *) NULL);
        _exit(99);
    });
    // One by name is everybody's who may search it.
    char name[32];
    snprintf(name, sizeof(name), "named.%d", getpid());
    snprintf(want, sizeof(want), "keyring;0;0;3f130000;%s", name);
    CHILD({
        long named = keyctl(JOIN, (long) name, 0, 0, 0);
        check(named > 0, "join by name", named);
        described("which is", named, want);
        // Found by name only if its permissions let it be searched for.
        IS("let it be found", keyctl(SETPERM, named, 0x3f3f0808, 0, 0), 0);
        IS("join it again", keyctl(JOIN, (long) name, 0, 0, 0), 0);
        CHILD({
            keyctl(JOIN, 0, 0, 0, 0);
            IS("another process joins it", keyctl(JOIN, (long) name, 0, 0, 0), named);
        });
    });
    // A program that gives its parent the session keyring it made.
    int p[2];
    long made = 0;
    if (pipe(p) < 0)
        return;
    CHILD({
        // (this one's parent is no init, and has a mother of the same ids)
        pid_t pid = fork();
        if (pid == 0) {
            made = keyctl(JOIN, 0, 0, 0, 0);
            IS("to the parent", keyctl(TO_PARENT, 0, 0, 0, 0), 0);
            check(write(p[1], &made, sizeof(made)) == sizeof(made), "write", 0);
            _exit(failures != 0);
        }
        waited(pid);
        check(read(p[0], &made, sizeof(made)) == sizeof(made), "read", 0);
        IS("the parent has it", id(SESSION), made);
    });
}

static void users(void) {
    char buf[64];
    long key = add("user", "roots", "r", 1, SESSION);
    long open = add("user", "open", "o", 1, SESSION);
    IS("for all to see and read", keyctl(SETPERM, open, 0x3f010003, 0, 0), 0);
    IS("root's, seen by nobody else", keyctl(SETPERM, key, 0x003f0000, 0, 0), 0);
    IS("and out of reach", keyctl(SETPERM, SESSION, 0x003f0000, 0, 0), 0);
    CHILD({
        become(1234);
        IS("another user's", keyctl(READ, key, (long) buf, sizeof(buf), 0), -EACCES);
        IS("one for all", keyctl(READ, open, (long) buf, sizeof(buf), 0), 1);
        IS("not to change", keyctl(UPDATE, open, (long) "x", 1, 0), -EACCES);
        IS("nor to give away", keyctl(CHOWN, open, 1234, -1, 0), -EACCES);
        IS("a session of its own", keyctl(JOIN, 0, 0, 0, 0) > 0, 1);
        described("is its own", SESSION, "keyring;1234;1234;3f030000;_ses");
        described("its user keyring", USER, "keyring;1234;65534;1f3f0000;_uid.1234");
        described("its user session keyring", USER_SESSION, "keyring;1234;65534;1f3f0000;_uid_ses.1234");
        check(holds(USER_SESSION, id(USER)), "holds the first", 0);
        long mine = add("user", "mine", "m", 1, USER);
        described("its key", mine, "user;1234;1234;3f010000;mine");
        IS("to nobody else", keyctl(CHOWN, mine, 0, -1, 0), -EACCES);
        IS("linked to its session", keyctl(LINK, USER, SESSION, 0, 0), 0);
        IS("found from there", request("user", "mine", 0), mine);
        CHILD(IS("and by its child", request("user", "mine", 0), mine));
    });
    // The user's keyring outlasts its processes.
    CHILD({
        become(1234);
        IS("still there", keyctl(SEARCH, USER, (long) "user", (long) "mine", 0) > 0, 1);
        IS("put away", keyctl(CLEAR, USER, 0, 0, 0), 0);
    });
    // A thread keyring is the filesystem user's.
    CHILD({
        keyctl(GET_ID, THREAD, 1, 0, 0);
        described("a thread keyring", THREAD, "keyring;0;0;3f010000;_tid");
        if (setfsuid(1234) != 0) {}
        described("after setfsuid", THREAD, "keyring;1234;0;3f010000;_tid");
    });
    // And there is only so much a user may have.
    CHILD({
        become(4321);
        long ring = keyctl(JOIN, 0, 0, 0, 0), r = 0;
        int n = 0;
        static char big[8000];
        IS("much", add("user", "a", big, sizeof(big), ring) > 0, 1);
        IS("more", add("user", "b", big, sizeof(big), ring) > 0, 1);
        IS("too much", add("user", "c", big, sizeof(big), ring), -EDQUOT);
        IS("clear", keyctl(CLEAR, ring, 0, 0, 0), 0);
        usleep(200000); // (Linux takes them back a little later)
        for (; n < 300; n++) {
            char desc[16];
            snprintf(desc, sizeof(desc), "%d", n);
            if ((r = add("user", desc, "x", 1, ring)) < 0)
                break;
        }
        IS("too many", r, -EDQUOT);
        check(n >= 190 && n < 200, "how many", n);
    });
}

static int in_file(const char *path, const char *text) {
    static char buf[65536];
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -errno;
    size_t len = 0;
    ssize_t n;
    while (len < sizeof(buf) - 1 && (n = read(fd, buf + len, sizeof(buf) - 1 - len)) > 0)
        len += (size_t) n;
    close(fd);
    buf[len] = '\0';
    return strstr(buf, text) != NULL;
}

int main(int argc, char **argv) {
    if (argc > 2 && strcmp(argv[1], "exec") == 0) {
        IS("the session keyring after an exec", id(SESSION), atol(argv[2]));
        IS("the process keyring after an exec", id(PROCESS), -ENOKEY);
        return failures != 0;
    }
    if (geteuid() != 0) {
        printf("SKIP: needs root\n");
        return 77;
    }
    if (keyctl(JOIN, 0, 0, 0, 0) == -ENOSYS) {
        printf("SKIP: no keyrings in this kernel\n");
        return 77;
    }
    CHILD(contents());
    CHILD(processes(argv[0]));
    CHILD(users());

    long key = add("user", "in:proc", "12345", 5, SESSION);
    char line[80];
    snprintf(line, sizeof(line), "%08lx I--Q---     1 perm 3f010000     0     0 user      in:proc: 5\n", key);
    IS("/proc/keys", in_file("/proc/keys", line), 1);
    IS("/proc/key-users", in_file("/proc/key-users", "    0: "), 1);
    IS("maxkeys", in_file("/proc/sys/kernel/keys/maxkeys", "200\n"), 1);
    unsigned char able[4] = {0};
    IS("capabilities", keyctl(CAPABILITIES, (long) able, sizeof(able), 0, 0), 2);
    check((able[0] & 0xe1) == 0xe1 && (able[1] & 1), "which", able[0]);
    printf("keyrings: %s (%d checks)\n", failures == 0 ? "PASS" : "FAIL", checks);
    return failures != 0;
}
