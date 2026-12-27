// Keyrings after a checkpoint and a restore: the same numbers, contents and
// permissions, in the same keyrings, and each task with those it had.
// Run by checkpoint_keys.sh, which saves the machine once `ready` exists and runs
// the image.
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

enum { GET_ID, JOIN, UPDATE, REVOKE, CHOWN, SETPERM, DESCRIBE, CLEAR, LINK, UNLINK, SEARCH, READ,
    SET_TIMEOUT = 15, RESTRICT = 29 };
enum { THREAD = -1, PROCESS = -2, SESSION = -3, USER = -4 };

static long session, process, thread, user, key, logon, ring, revoked, brief, owned;
static int to_child[2], from_child[2];

static long keyctl(int cmd, long a, long b, long c, long d) {
    long r = syscall(SYS_keyctl, cmd, a, b, c, d);
    return r < 0 ? -errno : r;
}
static long add(const char *type, const char *desc, const void *data, size_t len, long where) {
    long r = syscall(SYS_add_key, type, desc, data, len, where);
    return r < 0 ? -errno : r;
}
static void ok(const char *name, int good, const char *when) {
    printf("%s %s %s\n", good ? "OK" : "BAD", name, when);
    fflush(stdout);
}
static int is(long k, const char *want) {
    char text[256] = "";
    return keyctl(DESCRIBE, k, (long) text, sizeof(text), 0) > 0 && strcmp(text, want) == 0;
}
static int says(long k, const char *want) {
    char text[64];
    return keyctl(READ, k, (long) text, sizeof(text), 0) == (long) strlen(want) && memcmp(text, want, strlen(want)) == 0;
}
static void look(const char *when) {
    int in[8];
    ok("own-keyrings", keyctl(GET_ID, SESSION, 0, 0, 0) == session && keyctl(GET_ID, PROCESS, 0, 0, 0) == process &&
       keyctl(GET_ID, THREAD, 0, 0, 0) == thread && keyctl(GET_ID, USER, 0, 0, 0) == user, when);
    ok("contents", says(key, "secret words") && says(owned, "u"), when);
    ok("described", is(key, "user;0;0;3f0b0000;key") && is(owned, "user;77;88;3f010000;owned") &&
       is(ring, "keyring;0;0;3f010000;ring"), when);
    ok("links", keyctl(READ, ring, (long) in, sizeof(in), 0) == 8 && in[0] == key && in[1] == logon, when);
    ok("logon", keyctl(READ, logon, 0, 0, 0) == -EOPNOTSUPP, when);
    ok("revoked", keyctl(READ, revoked, 0, 0, 0) == -EKEYREVOKED, when);
    ok("restricted", keyctl(LINK, key, process, 0, 0) == -EPERM, when);
    // The child has a session keyring of its own, and says what is in it.
    char c = 0;
    ok("another-task", write(to_child[1], "?", 1) == 1 && read(from_child[0], &c, 1) == 1 && c == 'y', when);
}

int main(void) {
    if (pipe(to_child) != 0 || pipe(from_child) != 0)
        return 1;
    pid_t child = fork();
    if (child == 0) {
        long own = keyctl(JOIN, 0, 0, 0, 0), mine = add("user", "childs", "c", 1, SESSION);
        char c;
        close(to_child[1]);
        while (read(to_child[0], &c, 1) == 1) {
            int good = keyctl(GET_ID, SESSION, 0, 0, 0) == own && says(mine, "c") &&
                syscall(SYS_request_key, "user", "childs", NULL, 0) == mine &&
                syscall(SYS_request_key, "user", "key", NULL, 0) < 0 && errno == ENOKEY;
            if (write(from_child[1], good ? "y" : "n", 1) != 1)
                break;
        }
        _exit(0);
    }
    session = keyctl(JOIN, 0, 0, 0, 0);
    process = keyctl(GET_ID, PROCESS, 1, 0, 0);
    thread = keyctl(GET_ID, THREAD, 1, 0, 0);
    user = keyctl(GET_ID, USER, 1, 0, 0);
    ring = add("keyring", "ring", NULL, 0, SESSION);
    key = add("user", "key", "secret words", 12, ring);
    logon = add("logon", "svc:pw", "pw", 2, ring);
    owned = add("user", "owned", "u", 1, SESSION);
    revoked = add("user", "revoked", "r", 1, SESSION);
    brief = add("user", "brief", "b", 1, SESSION);
    if (session < 0 || ring < 0 || key < 0 || logon < 0 || owned < 0 || revoked < 0 || brief < 0 ||
            keyctl(SETPERM, key, 0x3f0b0000, 0, 0) != 0 || keyctl(CHOWN, owned, 77, 88, 0) != 0 ||
            keyctl(REVOKE, revoked, 0, 0, 0) != 0 || keyctl(SET_TIMEOUT, brief, 3, 0, 0) != 0 ||
            keyctl(RESTRICT, process, 0, 0, 0) != 0) {
        puts("FAIL setup");
        return 1;
    }
    look("before");
    FILE *f = fopen("/realmnt/ready", "w");
    if (f == NULL)
        return 1;
    fputs("up\n", f);
    fclose(f);
    sleep(4);
    puts("restored-or-continued");

    look("after");
    ok("expired", keyctl(READ, brief, 0, 0, 0) == -EKEYEXPIRED, "after");
    ok("changes", keyctl(UPDATE, key, (long) "new", 3, 0) == 0 && says(key, "new"), "after");
    long more = add("user", "more", "m", 1, ring);
    ok("another", more > 0 && more != key && syscall(SYS_request_key, "user", "more", NULL, 0) == more, "after");
    close(to_child[1]);
    waitpid(child, NULL, 0);
    puts("DONE");
    return 0;
}
