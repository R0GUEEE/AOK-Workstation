// A server for fs/netfs.c, in the command-line build only (offload_selftest.inc).
// /hello.txt, /big (3 MB), /dir/deep/leaf, /private (EACCES), and /slow, whose
// stat takes 20 seconds unless it is cancelled.
#include "fs/netfs.h"

#define NETTEST_BIG 3000000
static _Atomic uint64_t nettest_cancelled[64];
static _Atomic int nettest_cancels, nettest_calls, nettest_attached, nettest_lists;
static _Atomic uint64_t nettest_key;

static int nettest_attach(const char *source, const char *options, uint64_t *handle) {
    if (strcmp(source, "bad") == 0)
        return 22;
    printk("nettest: attach %s (%s)\n", source, options);
    nettest_attached++;
    *handle = 42;
    return 0;
}
static void nettest_detach(uint64_t UNUSED(handle)) {
    nettest_attached--;
}
static void nettest_cancel(uint64_t call) {
    nettest_cancels++;
    nettest_cancelled[call % 64] = call;
}
static int nettest_stat(uint64_t handle, const char *path, uint64_t call, uint64_t key, struct netfs_host_attr *out) {
    nettest_calls++;
    nettest_key = key;
    if (handle != 42)
        return 5;
    *out = (struct netfs_host_attr) {.mtime_sec = 1000000000, .size = 6};
    if (strcmp(path, "/hello.txt") == 0 || strcmp(path, "/dir/deep/leaf") == 0)
        return 0;
    if (strcmp(path, "/big") == 0) {
        out->size = NETTEST_BIG;
        return 0;
    }
    if (strcmp(path, "/dir") == 0 || strcmp(path, "/dir/deep") == 0) {
        out->is_dir = true;
        return 0;
    }
    if (strncmp(path, "/private", 8) == 0)
        return 13;
    if (strncmp(path, "/slow", 5) != 0)
        return 2;
    for (int i = 0; i < 2000; i++) {
        if (nettest_cancelled[call % 64] == call)
            return 4;
        usleep(10000);
    }
    return 110;
}
static int nettest_readdir(uint64_t UNUSED(handle), const char *path, uint64_t UNUSED(call), uint64_t UNUSED(key),
        struct netfs_host_dirent **out, size_t *count) {
    static const char *const root[] = {"hello.txt", "big", "dir", "private"};
    struct netfs_host_dirent *entries = calloc(4, sizeof(*entries));
    nettest_calls++;
    nettest_lists++;
    *count = path[0] == '\0' ? 4 : 1;
    for (size_t i = 0; i < *count; i++) {
        strcpy(entries[i].name, path[0] == '\0' ? root[i] : strcmp(path, "/dir") == 0 ? "deep" : "leaf");
        entries[i].attr.is_dir = strcmp(entries[i].name, "dir") == 0 || strcmp(entries[i].name, "deep") == 0;
    }
    *out = entries;
    return 0;
}
static void nettest_free(struct netfs_host_dirent *entries) {
    nettest_lists--;
    free(entries);
}
static int nettest_read(uint64_t UNUSED(handle), const char *path, uint64_t offset, void *buf, size_t len,
        uint64_t UNUSED(call), uint64_t UNUSED(key), size_t *n) {
    bool big = strcmp(path, "/big") == 0;
    uint64_t size = big ? NETTEST_BIG : 6;
    nettest_calls++;
    *n = 0;
    while (*n < len && offset < size) {
        ((char *) buf)[(*n)++] = big ? (char) ('a' + offset % 23) : "hello\n"[offset];
        offset++;
    }
    return 0;
}
static int nettest_status(uint64_t handle, char *buf, size_t size) {
    snprintf(buf, size, "handle: %llu\nstate: online\n", (unsigned long long) handle);
    return 0;
}

// minis-net mount POINT [SOURCE] | umount POINT | off | on | stats
static int nettest_main(int argc, char **argv, int UNUSED(in), int out, int UNUSED(err)) {
    static const struct netfs_host_ops ops = {
        .abi = NETFS_HOST_ABI, .size = sizeof(ops),
        .attach = nettest_attach, .detach = nettest_detach, .stat = nettest_stat,
        .readdir = nettest_readdir, .free_dirents = nettest_free, .read = nettest_read,
        .cancel = nettest_cancel, .status = nettest_status,
    };
    const char *what = argc > 1 ? argv[1] : "";
    char point[MAX_PATH] = "";
    if (argc > 2)
        snprintf(point, sizeof(point), "/%s", argv[2]);
    if (strcmp(what, "mount") == 0)
        dprintf(out, "mount: %d\n", netfs_mount(point, argc > 3 ? argv[3] : "smb://nas/share", "id=1,soft"));
    else if (strcmp(what, "umount") == 0)
        dprintf(out, "umount: %d\n", netfs_umount(point));
    else if (strcmp(what, "on") == 0 || strcmp(what, "off") == 0)
        dprintf(out, "ops: %d\n", netfs_set_host_ops(what[1] == 'n' ? &ops : NULL));
    else
        dprintf(out, "attached=%d cancels=%d lists_open=%d key=%#llx\n", nettest_attached, nettest_cancels,
                nettest_lists, (unsigned long long) nettest_key);
    return 0;
}
