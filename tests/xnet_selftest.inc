// CLI-only test commands for fs/xnet.c (offload_selftest.inc).
static int xnet_test(int argc, char **argv, int UNUSED(in), int out, int UNUSED(err)) {
    const char *what = argc > 1 ? argv[1] : "stats";
    if (strcmp(what, "off") == 0) {
        ish_xnet_set_enabled(false);
        dprintf(out, "enabled: %d\n", ish_xnet_enabled());
        return 0;
    }
    if (strcmp(what, "on") == 0) {
        if (argc < 3)
            return 2;
        unsigned port = (unsigned) strtoul(argv[2], NULL, 10);
        int r = ish_xnet_configure((uint16_t) port, "shell", "secret", false);
        const char *hook[] = {"10.0.0.0/8"};
        r = ish_xnet_set_routes(7, hook, 1, NULL, 0, false, NULL, 0, false);
        ish_xnet_set_enabled(true);
        dprintf(out, "configure=%d routes=%d enabled=%d\n", r, r, ish_xnet_enabled());
        return 0;
    }
    if (strcmp(what, "file") == 0 && argc > 2) {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "/%s", argv[2]);
        dprintf(out, "load: %d\n", ish_xnet_load_file(path));
        return 0;
    }
    struct ish_xnet_stats st;
    ish_xnet_stats(&st);
    char buf[2048];
    ish_xnet_describe(buf, sizeof(buf));
    dprintf(out, "%s", buf);
    dprintf(out, "configured=%d supported=%d generation=%llu hooked=%llu connected=%llu\n",
            st.configured, st.supported, (unsigned long long) st.generation,
            (unsigned long long) st.hooked, (unsigned long long) st.connected);
    return 0;
}
