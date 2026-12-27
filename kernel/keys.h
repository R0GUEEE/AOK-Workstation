#ifndef KERNEL_KEYS_H
#define KERNEL_KEYS_H

#include <stddef.h>
#include "misc.h"

// Keyrings (kernel/keys.c): add_key(2), request_key(2) and keyctl(2).

struct key;
struct task;
struct user_namespace;
struct proc_data;

// A thread's own keyrings. NULL until something asks for one.
struct task_keys {
    struct key *thread, *process, *session;
    int request_dest;           // KEYCTL_SET_REQKEY_KEYRING's, kept and said back
    uid_t_ fsuid, fsgid;        // when `thread` was made or last followed them
};

// A new task: its creator's session keyring, and of the others nothing.
void keys_task_new(struct task *task, struct task *parent);
// ...and it is another thread of the calling process.
void keys_task_thread(struct task *task);
void keys_task_gone(struct task *task);
// The calling task's thread and process keyrings go at an exec.
void keys_exec(void);
void keys_user_ns_gone(struct user_namespace *ns);

void keys_show(struct proc_data *buf);          // /proc/keys
void keys_show_users(struct proc_data *buf);    // /proc/key-users
// /proc/sys/kernel/keys, by number; NULL past the last.
const char *keys_limit_name(unsigned n);
unsigned *keys_limit(unsigned n);

// Every key of the initial namespace, and which of them each task has, as bytes,
// malloc'd. The restore replaces every key there is; `task_of` says which task has
// this pid now.
int keys_ckpt_save(struct task *const *tasks, unsigned count, char **data, size_t *size);
int keys_ckpt_restore(const char *data, size_t size, struct task *(*task_of)(void *ctx, uint32_t pid), void *ctx);

#endif
