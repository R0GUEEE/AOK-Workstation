// SysV semaphores and message queues after a checkpoint and a restore: the values,
// who has something to undo, the messages, and those who were waiting for either.
// Run by checkpoint_sysv.sh, which saves the machine once `ready` exists and runs
// the image. They used to be gone, and semop on an id that had worked was EINVAL.
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define KEY 0x5e110a0c
union arg { int val; struct semid_ds *buf; unsigned short *array; };
struct message { long type; char text[8000]; };
static int sem, queue, full;
static pid_t holder, waiter, zero, reader, writer;

static void die(const char *what) {
    printf("FAIL setup %s: %s\n", what, strerror(errno));
    exit(1);
}
static void ok(const char *name, int good, const char *when) {
    printf("%s %s %s\n", good ? "OK" : "BAD", name, when);
    fflush(stdout);
}
static int op(int num, int by, int flags) {
    struct sembuf b = {(unsigned short) num, (short) by, (short) flags};
    return semop(sem, &b, 1);
}
static int get(int num, int what) {
    return semctl(sem, num, what);
}
static pid_t child(void (*run)(void)) {
    pid_t pid = fork();
    if (pid < 0)
        die("fork");
    if (pid == 0) {
        run();
        _exit(1);
    }
    return pid;
}
static void hold(void) {
    if (op(0, -2, SEM_UNDO) == 0)
        for (;;)
            pause();
}
static void wait_up(void) {
    _exit(op(1, -3, 0) == 0 ? 0 : errno);
}
static void wait_zero(void) {
    _exit(op(0, 0, 0) == 0 ? 0 : errno);
}
static void take(void) {
    static struct message m;
    ssize_t n = msgrcv(queue, &m, sizeof(m.text), 9, 0);
    _exit(n == 4 && memcmp(m.text, "nine", 4) == 0 ? 0 : 2);
}
static void put(void) {
    static struct message m = {.type = 3};
    _exit(msgsnd(full, &m, 7000, 0) == 0 ? 0 : errno);
}
static int ended(pid_t pid) {
    int status = -1;
    for (int i = 0; i < 100; i++) {
        if (waitpid(pid, &status, WNOHANG) == pid)
            return WIFEXITED(status) ? WEXITSTATUS(status) : 1000 + WTERMSIG(status);
        usleep(50000);
    }
    return -1;
}
// How everything stands, before the save and after the restore alike.
static void look(const char *when) {
    struct semid_ds s;
    struct msqid_ds q;
    for (int i = 0; i < 100 && (get(1, GETNCNT) != 1 || get(0, GETZCNT) != 1 || get(0, GETVAL) != 3); i++)
        usleep(50000);
    ok("same-ids", semget(KEY, 0, 0) == sem && msgget(KEY, 0) == queue, when);
    ok("values", get(0, GETVAL) == 3 && get(1, GETVAL) == 1 && get(2, GETVAL) == 32767, when);
    ok("last-pid", get(0, GETPID) == holder && get(1, GETPID) == getpid(), when);
    ok("waiters", get(1, GETNCNT) == 1 && get(0, GETZCNT) == 1, when);
    ok("sem-stat", semctl(sem, 0, IPC_STAT, (union arg) {.buf = &s}) == 0 && s.sem_nsems == 3 &&
       (s.sem_perm.mode & 0777) == 0640 && s.sem_perm.uid == 12 && s.sem_otime != 0, when);
    ok("queue-stat", msgctl(queue, IPC_STAT, &q) == 0 && q.msg_qnum == 3 && q.msg_cbytes == 7 &&
       (q.msg_perm.mode & 0777) == 0604 && q.msg_lspid == getpid() && q.msg_stime != 0, when);
    ok("still-waiting", waitpid(-1, NULL, WNOHANG) == 0, when);
}

int main(void) {
    static struct message m;
    struct semid_ds s;
    sem = semget(KEY, 3, IPC_CREAT | IPC_EXCL | 0640);
    queue = msgget(KEY, IPC_CREAT | IPC_EXCL | 0604);
    full = msgget(IPC_PRIVATE, 0600);
    if (sem < 0 || queue < 0 || full < 0)
        die("get");
    if (semctl(sem, 0, IPC_STAT, (union arg) {.buf = &s}) != 0)
        die("IPC_STAT");
    s.sem_perm.uid = 12;
    if (semctl(sem, 0, IPC_SET, (union arg) {.buf = &s}) != 0)
        die("IPC_SET");
    if (op(0, 5, 0) != 0 || op(1, 1, 0) != 0 || op(2, 32767, 0) != 0)
        die("semop");
    m.type = 5;
    memcpy(m.text, "fi\0ve", 5);
    if (msgsnd(queue, &m, 5, 0) != 0)
        die("msgsnd");
    m.type = 2;
    if (msgsnd(queue, &m, 0, 0) != 0)
        die("msgsnd");
    memcpy(m.text, "tw", 2);
    if (msgsnd(queue, &m, 2, 0) != 0)
        die("msgsnd");
    if (msgsnd(full, &m, 8000, 0) != 0 || msgsnd(full, &m, 8000, 0) != 0)
        die("msgsnd");
    int gone_sem = semget(IPC_PRIVATE, 1, 0600), gone_queue = msgget(IPC_PRIVATE, 0600);
    semctl(gone_sem, 0, IPC_RMID);
    msgctl(gone_queue, IPC_RMID, NULL);
    holder = child(hold);
    for (int i = 0; i < 100 && get(0, GETVAL) != 3; i++)
        usleep(50000);
    waiter = child(wait_up);
    zero = child(wait_zero);
    reader = child(take);
    writer = child(put);

    look("before");
    usleep(300000);
    FILE *f = fopen("/realmnt/ready", "w");
    if (f == NULL)
        die("/realmnt/ready");
    fputs("up\n", f);
    fclose(f);
    sleep(3);
    puts("restored-or-continued");

    look("after");
    ok("not-used-again", semget(IPC_PRIVATE, 1, 0600) != gone_sem && msgget(IPC_PRIVATE, 0600) != gone_queue,
       "after");
    ok("raised", op(1, 2, 0) == 0 && ended(waiter) == 0 && get(1, GETVAL) == 0, "after");
    kill(holder, SIGKILL);
    ok("undone", ended(holder) == 1000 + SIGKILL && get(0, GETVAL) == 5, "after");
    ok("zero", op(0, -5, 0) == 0 && ended(zero) == 0, "after");
    ok("message-by-type", msgrcv(queue, &m, sizeof(m.text), 5, IPC_NOWAIT) == 5 &&
       memcmp(m.text, "fi\0ve", 5) == 0, "after");
    ok("messages-in-order", msgrcv(queue, &m, sizeof(m.text), 0, IPC_NOWAIT) == 0 && m.type == 2 &&
       msgrcv(queue, &m, sizeof(m.text), 0, IPC_NOWAIT) == 2 && memcmp(m.text, "tw", 2) == 0 &&
       msgrcv(queue, &m, sizeof(m.text), 0, IPC_NOWAIT) == -1 && errno == ENOMSG, "after");
    m.type = 9;
    memcpy(m.text, "nine", 4);
    ok("reader", msgsnd(queue, &m, 4, 0) == 0 && ended(reader) == 0, "after");
    ok("writer", msgrcv(full, &m, sizeof(m.text), 0, IPC_NOWAIT) == 8000 && ended(writer) == 0, "after");
    ok("removed", semctl(sem, 0, IPC_RMID) == 0 && msgctl(queue, IPC_RMID, NULL) == 0 &&
       semget(KEY, 0, 0) == -1 && errno == ENOENT, "after");
    puts("DONE");
    return 0;
}
