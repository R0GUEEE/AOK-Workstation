// What ipcs and lsipc ask: IPC_INFO, SHM_INFO, SEM_INFO and MSG_INFO, the *_STAT
// commands that go by place and not by id, SHM_LOCK, and /proc/sysvipc. AOK
// refused the first, took an id for a place, and listed no shared memory at all.
// The answers are Linux 6.18's. Needs root.
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef SHM_STAT_ANY
#define SHM_STAT_ANY 15
#endif
union arg { int val; void *buf; };

static int failures;
static void check(int ok, const char *what, long got) {
    if (!ok) {
        failures++;
        printf("FAIL: %s: %ld (%s)\n", what, got, strerror(errno));
    }
}
#define FAILS(what, call, why) do { errno = 0; long r_ = (call); check(r_ == -1 && errno == (why), what, r_); } while (0)
#define IS(what, value, want) do { errno = 0; long r_ = (long) (value); check(r_ == (long) (want), what, r_); } while (0)

// The place where `id` is, among those up to the last.
static int shm_place(int id, struct shmid_ds *d) {
    struct shm_info info;
    int last = shmctl(0, SHM_INFO, (void *) &info);
    for (int i = 0; i <= last; i++)
        if (shmctl(i, SHM_STAT, d) == id)
            return i;
    return -1;
}
static int listed(const char *path, int id, const char *format) {
    char line[512], want[64];
    int found = 0, n;
    snprintf(want, sizeof(want), format, id);
    FILE *f = fopen(path, "r");
    while (f != NULL && fgets(line, sizeof(line), f) != NULL)
        found |= sscanf(line, "%*d %d", &n) == 1 && n == id && strstr(line, want) != NULL;
    if (f != NULL)
        fclose(f);
    return found;
}

int main(void) {
    if (geteuid() != 0) {
        printf("SKIP: needs root\n");
        return 77;
    }
    struct shm_info was, now;
    struct shminfo limits;
    struct shmid_ds d;
    struct seminfo sems, sem_limits;
    struct msginfo msgs, msg_limits;
    struct semid_ds sd;
    struct msqid_ds md;

    check(shmctl(0, SHM_INFO, (void *) &was) >= 0, "SHM_INFO", -1);
    int seg = shmget(IPC_PRIVATE, 20000, 0640 | IPC_CREAT);
    char *p = shmat(seg, NULL, 0);
    check(seg >= 0 && p != (void *) -1, "a segment", seg);
    p[0] = p[17000] = 1;
    check(shmctl(0, SHM_INFO, (void *) &now) >= 0, "SHM_INFO again", -1);
    IS("one more segment", now.used_ids - was.used_ids, 1);
    IS("its pages", now.shm_tot - was.shm_tot, (20000 + getpagesize() - 1) / getpagesize());
    check(now.shm_rss > was.shm_rss, "some are in memory", (long) now.shm_rss);
    check(shmctl(0, IPC_INFO, (void *) &limits) >= 0, "IPC_INFO", -1);
    IS("shmmni", limits.shmmni, 4096);
    IS("shmmin", limits.shmmin, 1);
    int at = shm_place(seg, &d);
    check(at >= 0, "SHM_STAT finds it", at);
    IS("its size", d.shm_segsz, 20000);
    IS("attached once", d.shm_nattch, 1);
    IS("SHM_STAT_ANY", shmctl(at, SHM_STAT_ANY, &d), seg);
    FAILS("past the last", shmctl(30000, SHM_STAT, &d), EINVAL);
    FAILS("before the first", shmctl(-1, SHM_STAT, &d), EINVAL);
    IS("SHM_LOCK", shmctl(seg, SHM_LOCK, NULL), 0);
    shmctl(seg, IPC_STAT, &d);
    IS("is in the mode", d.shm_perm.mode, 02640);
    IS("/proc/sysvipc/shm", listed("/proc/sysvipc/shm", seg, " %d  2640 "), 1);
    IS("SHM_UNLOCK", shmctl(seg, SHM_UNLOCK, NULL), 0);
    int bare = shmget(IPC_PRIVATE, 1, 0600);
    shmctl(bare, IPC_STAT, &d);
    IS("nobody attached it yet", d.shm_lpid, 0);

    int set = semget(IPC_PRIVATE, 3, 0640 | IPC_CREAT);
    int last = semctl(0, 0, SEM_INFO, (union arg) {.buf = &sems});
    check(last >= 0 && sems.semusz >= 1 && sems.semaem >= 3, "SEM_INFO", last);
    check(semctl(0, 0, IPC_INFO, (union arg) {.buf = &sem_limits}) >= 0, "sem IPC_INFO", -1);
    IS("semmsl", sem_limits.semmsl, 32000);
    IS("semvmx", sem_limits.semvmx, 32767);
    int found = 0;
    for (int i = 0; i <= last; i++)
        found += semctl(i, 0, SEM_STAT, (union arg) {.buf = &sd}) == set && sd.sem_nsems == 3;
    IS("SEM_STAT finds it", found, 1);
    IS("/proc/sysvipc/sem", listed("/proc/sysvipc/sem", set, " %d   640 "), 1);

    int queue = msgget(IPC_PRIVATE, 0640 | IPC_CREAT);
    struct { long type; char text[8]; } m = {1, "abc"};
    IS("a message", msgsnd(queue, &m, 5, 0), 0);
    last = msgctl(0, MSG_INFO, (void *) &msgs);
    check(last >= 0 && msgs.msgpool >= 1 && msgs.msgmap >= 1 && msgs.msgtql >= 5, "MSG_INFO", last);
    check(msgctl(0, IPC_INFO, (void *) &msg_limits) >= 0, "msg IPC_INFO", -1);
    IS("msgmax", msg_limits.msgmax, 8192);
    IS("msgseg", msg_limits.msgseg, 0xffff);
    found = 0;
    for (int i = 0; i <= last; i++)
        found += msgctl(i, MSG_STAT, &md) == queue && md.msg_qnum == 1;
    IS("MSG_STAT finds it", found, 1);
    IS("/proc/sysvipc/msg", listed("/proc/sysvipc/msg", queue, " %d   640 "), 1);

    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        failures = 0;
        if (setresgid(1000, 1000, 1000) < 0 || setresuid(1000, 1000, 1000) < 0)
            _exit(2);
        FAILS("another user's SHM_STAT", shmctl(at, SHM_STAT, &d), EACCES);
        IS("but SHM_STAT_ANY", shmctl(at, SHM_STAT_ANY, &d), seg);
        FAILS("another user's SHM_LOCK", shmctl(seg, SHM_LOCK, NULL), EPERM);
        int own = shmget(IPC_PRIVATE, 4096, 0600);
        IS("its own", shmctl(own, SHM_LOCK, NULL), 0);
        shmctl(own, IPC_RMID, NULL);
        fflush(stdout);
        _exit(failures != 0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    check(status == 0, "another user", status);

    shmctl(bare, IPC_RMID, NULL);
    shmctl(seg, IPC_RMID, NULL);
    semctl(set, 0, IPC_RMID);
    msgctl(queue, IPC_RMID, NULL);
    printf("sysv_info: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures != 0;
}
