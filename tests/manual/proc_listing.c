// What a process listing reads of /proc that AOK had otherwise, found by
// comparing two ps on one /proc: the foreground group of a process with no
// terminal (field 8 of stat) is -1, not 0; the threads in task/ come lowest
// number first, not last, and with those that have ended but are not waited for;
// and kthreadd has signal masks, a statm and a thread.
// Linux 6.18 passes this.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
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

static char text[8192];
static int slurp(const char *path) {
    FILE *f = fopen(path, "r");
    if (f == NULL)
        return -errno;
    size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = '\0';
    return (int) n;
}
// The field of a stat line, the state being number 3.
static long field(int want) {
    char *at = strrchr(text, ')');
    for (int i = 2; at != NULL && i < want; i++)
        at = strchr(at + 1, ' ');
    return at != NULL ? atol(at + 1) : -99;
}

static pthread_barrier_t up, down;
static pid_t tids[4];
static void *thread(void *arg) {
    tids[(long) arg] = (pid_t) syscall(SYS_gettid);
    pthread_barrier_wait(&up);
    pthread_barrier_wait(&down);
    return NULL;
}

static void no_terminal(void) {
    int out[2];
    if (pipe(out) < 0)
        return;
    pid_t child = fork();
    if (child == 0) {
        long got[2] = {-99, -99};
        setsid();
        if (slurp("/proc/self/stat") > 0)
            got[0] = field(7), got[1] = field(8);
        _exit(write(out[1], got, sizeof(got)) != sizeof(got));
    }
    long got[2] = {0, 0};
    ck("a process in a new session", read(out[0], got, sizeof(got)), sizeof(got));
    ck("... has no terminal", got[0], 0);
    ck("... and no foreground group", got[1], -1);
    waitpid(child, NULL, 0);
}

static void threads(void) {
    pthread_t t[4];
    pthread_barrier_init(&up, NULL, 5);
    pthread_barrier_init(&down, NULL, 5);
    for (long i = 0; i < 4; i++) {
        pthread_create(&t[i], NULL, thread, (void *) i);
        // One after another, so that their numbers go up.
        while (__atomic_load_n(&tids[i], __ATOMIC_ACQUIRE) == 0)
            usleep(1000);
    }
    pthread_barrier_wait(&up);
    int found[8], count = 0;
    DIR *dir = opendir("/proc/self/task");
    for (struct dirent *e; dir != NULL && (e = readdir(dir)) != NULL;) {
        if (e->d_name[0] != '.' && count < 8)
            found[count++] = atoi(e->d_name);
    }
    if (dir != NULL)
        closedir(dir);
    ck("threads listed", count, 5);
    ck("the first is the process", count > 0 ? found[0] : 0, getpid());
    for (int i = 0; i < 4 && i + 1 < count; i++)
        ck("... then in the order they were made", found[i + 1], tids[i]);
    pthread_barrier_wait(&down);
    for (int i = 0; i < 4; i++)
        pthread_join(t[i], NULL);
}

static int listed(pid_t pid, pid_t *first) {
    char path[64];
    int count = 0;
    snprintf(path, sizeof(path), "/proc/%d/task", (int) pid);
    DIR *dir = opendir(path);
    for (struct dirent *e; dir != NULL && (e = readdir(dir)) != NULL;) {
        if (e->d_name[0] != '.' && count++ == 0)
            *first = atoi(e->d_name);
    }
    if (dir != NULL)
        closedir(dir);
    return count;
}
static int state(pid_t pid) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int) pid);
    char *at = slurp(path) > 0 ? strrchr(text, ')') : NULL;
    return at != NULL ? at[2] : 0;
}
static void *stays(void *arg) {
    (void) arg;
    pause();
    return NULL;
}

// One that has ended is listed until it is waited for, whether that is the
// whole process or its main thread alone.
static void ended(void) {
    for (int others = 0; others < 2; others++) {
        pid_t child = fork(), first = 0;
        if (child == 0) {
            pthread_t t;
            if (!others)
                _exit(0);
            pthread_create(&t, NULL, stays, NULL);
            pthread_exit(NULL);
        }
        for (int i = 0; i < 2000 && state(child) != 'Z'; i++)
            usleep(1000);
        ck(others ? "a main thread that has ended" : "a zombie", state(child), 'Z');
        ck("... threads listed", listed(child, &first), 1 + others);
        ck("... itself first", first, child);
        kill(child, SIGKILL);
        waitpid(child, NULL, 0);
    }
}

static void kernel_thread(void) {
    if (slurp("/proc/2/stat") <= 0 || strstr(text, "(kthreadd)") == NULL) {
        test_logf("process 2 is not kthreadd here\n");
        return;
    }
    ck("kthreadd's foreground group", field(8), -1);
    int fields = 1;
    for (const char *c = text; *c != '\0'; c++)
        fields += *c == ' ';
    ck("... and as many fields as any", fields, 52);
    ck("its status", slurp("/proc/2/status") > 0, 1);
    ck("... ignores every signal", strstr(text, "SigIgn:\tffffffffffffffff\n") != NULL, 1);
    ck("... catches none", strstr(text, "SigCgt:\t0000000000000000\n") != NULL, 1);
    slurp("/proc/2/statm");
    ck("its memory", strcmp(text, "0 0 0 0 0 0 0\n"), 0);
    ck("its thread", slurp("/proc/2/task/2/stat") > 0 && strncmp(text, "2 (kthreadd)", 12) == 0, 1);
    int count = 0;
    DIR *dir = opendir("/proc/2/task");
    for (struct dirent *e; dir != NULL && (e = readdir(dir)) != NULL;)
        count += e->d_name[0] != '.';
    if (dir != NULL)
        closedir(dir);
    ck("... the only one", count, 1);
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(30));
    no_terminal();
    threads();
    ended();
    kernel_thread();
    return finish_suite("proc_listing");
}
