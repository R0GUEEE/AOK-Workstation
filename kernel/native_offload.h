#ifndef NATIVE_OFFLOAD_H
#define NATIVE_OFFLOAD_H

#include <stdbool.h>

// Guest commands implemented by the embedding app. See native_offload.c.

struct task;
struct native_program;

#define NATIVE_OFFLOAD_MAX 64

// Runs on the guest task's thread. Absolute guest paths in argv have been
// translated to host paths, the working directory is the host form of the
// guest's, and stdout_fd/stderr_fd are pipes to the guest's. stdin_fd is -1
// when the guest's stdin has no host descriptor. Returns the exit status.
typedef int (*native_handler_func)(int argc, char **argv,
                                   int stdin_fd, int stdout_fd, int stderr_fd);

// Run `handler` when the guest execs a path whose basename is guest_name.
// Returns 0, or -1 when the table is full.
int native_offload_add_handler(const char *guest_name, native_handler_func handler);

// Called on the SIGNALLING thread, with kernel locks held, when a terminating
// signal is sent to a task inside the handler: it must only ask the handler to
// return soon (signal an event), and take no lock the handler holds. Returns
// whether the handler will. The signal is delivered as usual either way.
typedef bool (*native_abort_func)(int sig);
int native_offload_set_abort_handler(const char *guest_name, native_abort_func abort_fn);

// For kernel/exec.c: the program for this path, or NULL. envp is the packed
// environment block of the exec.
const struct native_program *native_offload_lookup_exec(const char *path, const char *envp);
// For kernel/signal.c.
void native_offload_signal(struct task *task, int sig);

#endif
