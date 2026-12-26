// Handlers for the command-line build only (-DISH_OFFLOAD_SELFTEST), to
// exercise kernel/native_offload.c without the app.
#include "kernel/native_offload.h"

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

static void offload_selftest_register(void) {
    native_offload_add_handler("minis-echo", offload_test_echo);
    native_offload_add_handler("minis-cat", offload_test_cat);
    native_offload_add_handler("minis-copy", offload_test_copy);
    native_offload_add_handler("minis-wait", offload_test_wait);
    native_offload_set_abort_handler("minis-wait", offload_test_abort);
    native_offload_add_handler("ffmpeg", offload_test_echo);
}
