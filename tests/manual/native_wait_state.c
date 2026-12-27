// A native program that waits is asleep to /proc/<pid>/stat, and so to ps, top and
// the load average, whatever it waits for.
//
// One in nanosleep read as running, because its wait is the host's and not a guest
// system call: `sleep 25 &` in a native terminal showed R for as long as it slept.
// Its sleep was also a chain of 50 ms ones, each a little long, so it ran over by
// more the longer it was.
#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "test_common.h"

#define SMALLCLUE "/AOK/native/smallclue"

static long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}

static char state_of(pid_t pid) {
    char path[64], buf[512];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int) pid);
    int fd = open(path, O_RDONLY);
    ssize_t n = fd < 0 ? -1 : read(fd, buf, sizeof(buf) - 1);
    if (fd >= 0)
        close(fd);
    if (n <= 0)
        return '?';
    buf[n] = '\0';
    char *end = strrchr(buf, ')');
    return end != NULL && end[1] == ' ' ? end[2] : '?';
}

static pid_t start(char *const argv[], int in) {
    pid_t pid = fork();
    if (pid == 0) {
        if (in >= 0)
            dup2(in, 0);
        execv(argv[0], argv);
        _exit(127);
    }
    return pid;
}

static void expect_asleep(const char *what, pid_t pid) {
    char seen[21] = "";
    int asleep = 0;
    usleep(400000);
    for (int i = 0; i < 20; i++) {
        seen[i] = state_of(pid);
        asleep += seen[i] == 'S';
        usleep(20000);
    }
    // It looks round every 50 ms, so a sample can find it awake.
    if (asleep < 15) {
        printf("FAIL: %s: states %s\n", what, seen);
        failures_total++;
    }
}

int main(int argc, char **argv) {
    test_init(argc, argv);
    alarm(test_watchdog_secs(60));
    if (access(SMALLCLUE, X_OK) != 0) {
        printf("native_wait_state: SKIP (no native programs here)\n");
        return 0;
    }
    int idle[2], status = -1;
    if (pipe2(idle, O_CLOEXEC) != 0)
        return 1;

    long began = now_ms();
    pid_t pid = start((char *[]) {SMALLCLUE, "sleep", "3", NULL}, -1);
    expect_asleep("sleep", pid);
    waitpid(pid, &status, 0);
    long took = now_ms() - began;
    if (status != 0 || took < 3000 || took > 4500) {
        printf("FAIL: sleep 3 took %ld ms, status %#x\n", took, status);
        failures_total++;
    }

    pid = start((char *[]) {SMALLCLUE, "sleep", "60", NULL}, -1);
    expect_asleep("a longer sleep", pid);
    began = now_ms();
    kill(pid, SIGTERM);
    waitpid(pid, &status, 0);
    if (!WIFSIGNALED(status) || now_ms() - began > 2000) {
        printf("FAIL: SIGTERM of a sleep: status %#x after %ld ms\n", status, now_ms() - began);
        failures_total++;
    }

    pid = start((char *[]) {SMALLCLUE, "cat", NULL}, idle[0]);
    expect_asleep("cat of an idle pipe", pid);
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);

    pid = start((char *[]) {"/AOK/native/dash", "-c", "read x", NULL}, idle[0]);
    expect_asleep("dash reading an idle pipe", pid);
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);

    pid = start((char *[]) {"/AOK/native/dash", "-c", SMALLCLUE " sleep 60; :", NULL}, -1);
    expect_asleep("dash waiting for a child", pid);
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    return finish_suite("native_wait_state");
}
