// Native offload: guest commands implemented by the embedding app.
//
// native_program (kernel/native.h) is a compiled-in table of programs reached
// through /AOK/native. This is the run-time counterpart for an embedder: a
// handler registered under a command name is run when the guest execs a path
// with that basename, whether or not a file exists there. The interface is
// ish-arm64's, so its handlers build unchanged; everything about being a
// process (address space, close-on-exec, credentials, wait status) is
// native_program's, because each entry IS one.
//
// A handler is host code using host descriptors and host paths, so argv is
// translated on the way in, output goes through pipes to the guest's
// descriptors, and files it created are given metadata on the way out.

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "kernel/calls.h"
#include "kernel/native.h"
#include "kernel/native_offload.h"
#include "kernel/native_offload_policy.h"
#include "kernel/task.h"
#include "fs/fake-path.h"
#include "fs/fd.h"
#include "fs/path.h"
#include "fs/real.h"

struct offload_entry {
    struct native_program prog; // first: native_program_running() finds us
    native_handler_func handler;
    native_abort_func abort_fn;
};

// Append-only, and an entry is complete before the count covers it.
static struct offload_entry offload_entries[NATIVE_OFFLOAD_MAX];
static int offload_count;
static pthread_mutex_t offload_lock = PTHREAD_MUTEX_INITIALIZER;

static int offload_main(int argc, char *const argv[], char *const envp[]);

static struct offload_entry *offload_find(const char *path) {
    const char *base = strrchr(path, '/');
    base = base != NULL ? base + 1 : path;
    int count = __atomic_load_n(&offload_count, __ATOMIC_ACQUIRE);
    for (int i = 0; i < count; i++)
        if (strcmp(base, offload_entries[i].prog.name) == 0)
            return &offload_entries[i];
    return NULL;
}

int native_offload_add_handler(const char *guest_name, native_handler_func handler) {
    int err = -1;
    pthread_mutex_lock(&offload_lock);
    char *name;
    if (offload_count < NATIVE_OFFLOAD_MAX && (name = strdup(guest_name)) != NULL) {
        offload_entries[offload_count] = (struct offload_entry) {
            .prog = {.name = name, .main = offload_main},
            .handler = handler,
        };
        __atomic_store_n(&offload_count, offload_count + 1, __ATOMIC_RELEASE);
        err = 0;
    }
    pthread_mutex_unlock(&offload_lock);
    if (err < 0)
        printk("native_offload: cannot register %s\n", guest_name);
    return err;
}

int native_offload_set_abort_handler(const char *guest_name, native_abort_func abort_fn) {
    struct offload_entry *entry = offload_find(guest_name);
    if (entry == NULL)
        return -1;
    __atomic_store_n(&entry->abort_fn, abort_fn, __ATOMIC_RELEASE);
    return 0;
}

static bool is_shebang_script(const char *path) {
    struct fd *fd = generic_open(path, O_RDONLY_, 0);
    if (IS_ERR(fd))
        return false;
    char magic[2];
    ssize_t n = generic_read(fd, magic, sizeof(magic));
    fd_close(fd);
    return n == 2 && magic[0] == '#' && magic[1] == '!';
}

const struct native_program *native_offload_lookup_exec(const char *path, const char *envp) {
    struct offload_entry *entry = offload_find(path);
    if (entry == NULL)
        return NULL;
    const char *name = entry->prog.name;
    if (!native_offload_path_allowed(name, path) || native_offload_env_disabled(name, envp))
        return NULL;
    // A wrapper script by a real program's name is the user's own.
    if (native_offload_name_is_generic(name) && is_shebang_script(path))
        return NULL;
    return &entry->prog;
}

static struct offload_entry *offload_running(struct task *task) {
    const struct native_program *prog = native_program_running(task);
    if (prog == NULL || prog->main != offload_main)
        return NULL;
    return (struct offload_entry *) prog;
}

void native_offload_signal(struct task *task, int sig) {
    if (sig != SIGKILL_ && sig != SIGTERM_ && sig != SIGINT_ && sig != SIGQUIT_ && sig != SIGHUP_)
        return;
    struct offload_entry *entry = offload_running(task);
    if (entry == NULL)
        return;
    native_abort_func abort_fn = __atomic_load_n(&entry->abort_fn, __ATOMIC_ACQUIRE);
    if (abort_fn != NULL)
        abort_fn(sig);
}

// ------------------------------------------------------------------- paths

// The host file a guest path names, and for one on a fakefs, its mount
// (retained) and its path there. False when the guest path is not backed by
// host files at all (/proc, a tmpfs).
static bool host_path_for_guest(const char *path, char *host, size_t size,
        struct mount **fake_mount, char *fake_path) {
    char norm[MAX_PATH];
    if (path_normalize(AT_PWD, path, norm, N_SYMLINK_FOLLOW) < 0)
        return false;
    struct mount *mount = find_mount_and_trim_path(norm);
    if (mount == NULL)
        return false;
    bool fake = mount->fs == &fakefs;
    bool ok = false;
    if (fake || mount->fs == &realfs || mount->fs == &hostfs) {
        char rel[MAX_PATH + 1];
        if (!fake)
            ok = snprintf(rel, sizeof(rel), "%s", norm) < (int) sizeof(rel);
        else
            ok = fake_path_to_host(norm, rel, sizeof(rel)) != NULL;
        int n = ok ? snprintf(host, size, "%s%s", mount->source, rel) : -1;
        ok = n > 0 && (size_t) n < size;
    }
    if (ok && fake && fake_mount != NULL) {
        strcpy(fake_path, norm);
        *fake_mount = mount;
    } else {
        mount_release(mount);
    }
    return ok;
}

// ---------------------------------------------------------------- metadata

static void register_file(struct mount *mount, const char *path, const char *host) {
    struct stat st;
    if (lstat(host, &st) < 0 || !S_ISREG(st.st_mode))
        return;
    struct fakefs_db *fs = fakefs_db_thread(&mount->fakefs);
    // Nearly every file looked at already has its row: a read settles it.
    db_begin_read(fs);
    bool known = path_get_inode(fs, path) != 0;
    db_commit(fs);
    if (known)
        return;
    db_begin_write(fs);
    if (path_get_inode(fs, path) == 0) {
        struct ish_stat ishstat = {
            .mode = S_IFREG | (st.st_mode & 0777),
            .uid = current->euid,
            .gid = current->egid,
        };
        path_create(fs, path, &ishstat);
    }
    db_commit(fs);
}

static void register_dir(const char *dir) {
    char host[PATH_MAX], path[MAX_PATH];
    struct mount *mount = NULL;
    if (!host_path_for_guest(dir, host, sizeof(host), &mount, path) || mount == NULL)
        return;
    DIR *d = opendir(host);
    struct dirent *ent;
    while (d != NULL && (ent = readdir(d)) != NULL) {
        if (ent->d_type != DT_REG && ent->d_type != DT_UNKNOWN)
            continue;
        char host_file[PATH_MAX], file[MAX_PATH], name[NAME_MAX * 3 + 1];
        snprintf(name, sizeof(name), "%s", ent->d_name);
        fake_path_from_host(name);
        if (snprintf(host_file, sizeof(host_file), "%s/%s", host, ent->d_name) >= (int) sizeof(host_file) ||
                snprintf(file, sizeof(file), "%s/%s", path, name) >= (int) sizeof(file))
            continue;
        register_file(mount, file, host_file);
    }
    if (d != NULL)
        closedir(d);
    mount_release(mount);
}

static bool is_path_arg(const char *arg) {
    return (arg[0] == '/' || strncmp(arg, "./", 2) == 0 || strncmp(arg, "../", 3) == 0) &&
        strstr(arg, "://") == NULL;
}

// A handler writes beside the paths it was given or into its directory.
static void register_new_files(int argc, char *const argv[]) {
    register_dir(".");
    for (int i = 1; i < argc; i++) {
        if (argv[i] == NULL || !is_path_arg(argv[i]))
            continue;
        char parent[MAX_PATH];
        if (snprintf(parent, sizeof(parent), "%s", argv[i]) >= (int) sizeof(parent))
            continue;
        char *slash = strrchr(parent, '/');
        slash[slash == parent] = '\0';
        register_dir(parent);
    }
}

// ------------------------------------------------------------------ output

struct forward {
    int pipe[2];
    struct fd *fd;
    struct task *task;
    pthread_t thread;
};

static void *forward_thread(void *arg) {
    struct forward *fwd = arg;
    signal_thread_locals_init();
    current = fwd->task; // a tty write asks whose job is writing
    char buf[4096];
    ssize_t n;
    while ((n = read(fwd->pipe[0], buf, sizeof(buf))) > 0 || (n < 0 && errno == EINTR)) {
        // Progress lines: a lone \r becomes a newline.
        for (ssize_t i = 0; i < n; i++)
            if (buf[i] == '\r' && !(i + 1 < n && buf[i + 1] == '\n'))
                buf[i] = '\n';
        ssize_t done = 0;
        while (done < n) {
            ssize_t res = generic_write(fwd->fd, buf + done, (size_t) (n - done));
            if (res == _EINTR || res == _EAGAIN) {
                if (__atomic_load_n(&fwd->task->exiting, __ATOMIC_ACQUIRE))
                    goto out;
                usleep(1000);
                continue;
            }
            if (res <= 0)
                goto out;
            done += res;
        }
    }
out:
    // The handler's next write fails, as it would with the reader gone.
    close(fwd->pipe[0]);
    current = NULL;
    return NULL;
}

// Returns the descriptor the handler writes to, or -1.
static int forward_start(struct forward *fwd, fd_t fd_no) {
    fwd->fd = f_get_retain(fd_no);
    if (fwd->fd == NULL)
        return -1;
    fwd->task = current;
    if (pipe(fwd->pipe) == 0) {
        fcntl(fwd->pipe[0], F_SETFD, FD_CLOEXEC);
        fcntl(fwd->pipe[1], F_SETFD, FD_CLOEXEC);
#ifdef F_SETNOSIGPIPE
        fcntl(fwd->pipe[1], F_SETNOSIGPIPE, 1);
#endif
        if (pthread_create(&fwd->thread, NULL, forward_thread, fwd) == 0)
            return fwd->pipe[1];
        close(fwd->pipe[0]);
        close(fwd->pipe[1]);
    }
    fd_close(fwd->fd);
    fwd->fd = NULL;
    return -1;
}

static void forward_finish(struct forward *fwd) {
    if (fwd->fd == NULL)
        return;
    close(fwd->pipe[1]);
    pthread_join(fwd->thread, NULL);
    fd_close(fwd->fd);
}

// --------------------------------------------------------------------- run

static int offload_main(int argc, char *const argv[], char *const UNUSED(envp[])) {
    struct offload_entry *entry = offload_running(current);
    char **host_argv = calloc((size_t) argc + 1, sizeof(*host_argv));
    if (host_argv == NULL)
        return 126;
    char host[PATH_MAX];
    for (int i = 0; i < argc; i++) {
        bool translate = argv[i][0] == '/' && strstr(argv[i], "://") == NULL &&
            host_path_for_guest(argv[i], host, sizeof(host), NULL, NULL);
        host_argv[i] = strdup(translate ? host : argv[i]);
    }

    struct fd *in = f_get_retain(0);
    struct forward out = {0}, err = {0};
    int out_fd = forward_start(&out, 1);
    int err_fd = forward_start(&err, 2);

    // The app's one working directory, as handlers written for ish-arm64
    // expect; concurrent handlers share it, which is that interface's limit.
    char saved[PATH_MAX];
    bool moved = host_path_for_guest(".", host, sizeof(host), NULL, NULL) &&
        getcwd(saved, sizeof(saved)) != NULL && chdir(host) == 0;

    int status = entry->handler(argc, host_argv, in != NULL ? in->real_fd : -1, out_fd, err_fd);

    if (moved && chdir(saved) < 0)
        printk("native_offload: cannot return to %s\n", saved);
    forward_finish(&out);
    forward_finish(&err);
    if (in != NULL)
        fd_close(in);
    for (int i = 0; i < argc; i++)
        free(host_argv[i]);
    free(host_argv);
    register_new_files(argc, argv);
    return status;
}
