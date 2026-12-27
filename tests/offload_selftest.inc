// Handlers for the command-line build only (-DISH_OFFLOAD_SELFTEST), to
// exercise kernel/native_offload.c without the app.
#include "kernel/native_offload.h"
#include "kernel/diag.h"
#include "kernel/host_policy.h"
#include "kernel/errno.h"
#define ISH_INTERNAL
#include "fs/fake.h"

static int offload_test_echo(int argc, char **argv, int UNUSED(in), int out, int err) {
    for (int i = 1; i < argc; i++)
        dprintf(out, "arg%d=%s\n", i, argv[i]);
    dprintf(err, "to stderr\n");
    return 7;
}

static int offload_test_cat(int UNUSED(argc), char **UNUSED(argv), int in, int out, int UNUSED(err)) {
    char buf[256];
    ssize_t n;
    while ((n = read(in, buf, sizeof(buf))) > 0)
        if (write(out, buf, (size_t) n) < 0)
            return 1;
    return n < 0 ? 2 : 0;
}

// Reads argv[1] and writes it to argv[2], both host paths by now.
static int offload_test_copy(int argc, char **argv, int UNUSED(in), int UNUSED(out), int err) {
    FILE *from = argc > 2 ? fopen(argv[1], "r") : NULL;
    FILE *to = from != NULL ? fopen(argv[2], "w") : NULL;
    if (to == NULL) {
        dprintf(err, "copy: %s\n", strerror(errno));
        return 1;
    }
    int c;
    while ((c = getc(from)) != EOF)
        putc(c, to);
    fclose(from);
    fclose(to);
    return 0;
}

static volatile bool offload_test_stop;
static bool offload_test_abort(int UNUSED(sig)) {
    offload_test_stop = true;
    return true;
}
static int offload_test_wait(int UNUSED(argc), char **UNUSED(argv), int UNUSED(in), int out, int UNUSED(err)) {
    offload_test_stop = false;
    dprintf(out, "waiting\n");
    for (int i = 0; i < 200 && !offload_test_stop; i++)
        usleep(100000);
    return offload_test_stop ? 0 : 99;
}

// Puts the calling shell in fs_context argv[1], as the app stamps one.
static int hostfs_test_context(int argc, char **argv, int UNUSED(in), int UNUSED(out), int UNUSED(err)) {
    if (argc < 2 || current->parent == NULL)
        return 1;
    current->parent->group->fs_context = strtoull(argv[1], NULL, 10);
    return 0;
}

// ISH_TEST_ROUTE=/guest/dir=/host/base: context N sees /host/base/N there.
static char hostfs_test_guest[MAX_PATH], hostfs_test_base[MAX_PATH];
static bool hostfs_test_hook(const char *path, uint64_t context, char *out, size_t size) {
    size_t len = strlen(hostfs_test_guest);
    if (strncmp(path, hostfs_test_guest, len) != 0 || (path[len] != '/' && path[len] != '\0'))
        return false;
    snprintf(out, size, "%s/%llu%s", hostfs_test_base, (unsigned long long) context, path + len);
    return true;
}

static void hostfs_test_events(const struct fakefs_change_event *batch, int count) {
    for (int i = 0; i < count; i++)
        fprintf(stderr, "event %d ctx=%llu %s\n", batch[i].op,
                (unsigned long long) batch[i].fs_context, batch[i].linux_path);
}

static int hostfs_test_bind(int argc, char **argv, int UNUSED(in), int out, int UNUSED(err)) {
    // hostbind GUEST HOST [ro] | hostbind -u GUEST, guest paths without the
    // leading slash so that they arrive untranslated
    char guest[MAX_PATH];
    int res;
    if (argc == 3 && strcmp(argv[1], "-u") == 0) {
        snprintf(guest, sizeof(guest), "/%s", argv[2]);
        res = fakefs_bind_unmount(guest);
    } else {
        char host[MAX_PATH];
        snprintf(guest, sizeof(guest), "/%s", argv[1]);
        snprintf(host, sizeof(host), "/%s", argv[2]);
        res = fakefs_bind_mount(guest, host, argc > 3);
    }
    dprintf(out, "bind: %d\n", res);
    return res < 0;
}

static _Atomic int policy_refuse;
static _Atomic unsigned long policy_ticks;
static int policy_test_guard(void) {
    return policy_refuse ? _EAGAIN : 0;
}
static int policy_test_tick(void) {
    policy_ticks++;
    return 0;
}
// minis-policy rate PER_SEC BURST | refuse 0|1 | mem LIMIT AVAIL CRITICAL (MB) | stats | crash
static int policy_test(int argc, char **argv, int UNUSED(in), int out, int UNUSED(err)) {
    const char *what = argc > 1 ? argv[1] : "";
    unsigned long n[3] = {0};
    for (int i = 2; i < argc && i < 5; i++)
        n[i - 2] = strtoul(argv[i], NULL, 10);
    if (strcmp(what, "rate") == 0)
        ish_set_fork_rate_limit((unsigned) n[0], (unsigned) n[1]);
    else if (strcmp(what, "refuse") == 0)
        policy_refuse = (int) n[0];
    else if (strcmp(what, "mem") == 0)
        ish_set_memory_status((uint64_t) n[0] << 20, (uint64_t) n[1] << 20, n[2] != 0);
    else if (strcmp(what, "crash") == 0)
        ish_diag_write_crash(out);
    else {
        uint64_t throttled, bypassed, slept;
        ish_fork_rate_stats(&throttled, &bypassed, &slept);
        dprintf(out, "live=%lld ticks=%s throttled=%llu bypassed=%llu slept_ms=%llu\n",
                (long long) ish_live_guest_procs, policy_ticks > 0 ? "yes" : "no",
                (unsigned long long) throttled, (unsigned long long) bypassed,
                (unsigned long long) slept / 1000000);
    }
    return 0;
}

#include "tests/netfs_selftest.inc"
#include "tests/xnet_selftest.inc"

static void offload_selftest_register(void) {
    native_offload_add_handler("minis-net", nettest_main);
    native_offload_add_handler("minis-xnet", xnet_test);
    native_offload_add_handler("minis-policy", policy_test);
    ish_set_fork_guard(policy_test_guard);
    ish_set_timer_tick_hook(policy_test_tick);
    native_offload_add_handler("minis-context", hostfs_test_context);
    native_offload_add_handler("minis-bind", hostfs_test_bind);
    if (getenv("ISH_TEST_EVENTS") != NULL)
        fakefs_install_change_consumer(hostfs_test_events);
    const char *route = getenv("ISH_TEST_ROUTE");
    if (route != NULL && sscanf(route, "%1000[^=]=%1000s", hostfs_test_guest, hostfs_test_base) == 2)
        fakefs_set_path_translate_hook(hostfs_test_hook);
    native_offload_add_handler("minis-echo", offload_test_echo);
    native_offload_add_handler("minis-cat", offload_test_cat);
    native_offload_add_handler("minis-copy", offload_test_copy);
    native_offload_add_handler("minis-wait", offload_test_wait);
    native_offload_set_abort_handler("minis-wait", offload_test_abort);
    native_offload_add_handler("ffmpeg", offload_test_echo);
}
