// The small files of /proc/<pid> that say how a process is limited, charged and
// chosen: limits, schedstat, oom_score, oom_adj, timerslack_ns, personality,
// syscall, wchan and mountstats. Included by fs/proc/pid.c.

static int proc_pid_limits_show(struct proc_entry *entry, struct proc_data *buf) {
    static const struct {
        const char *name, *unit;
    } names[RLIMIT_NLIMITS_] = {
        [RLIMIT_CPU_] = {"Max cpu time", "seconds"},
        [RLIMIT_FSIZE_] = {"Max file size", "bytes"},
        [RLIMIT_DATA_] = {"Max data size", "bytes"},
        [RLIMIT_STACK_] = {"Max stack size", "bytes"},
        [RLIMIT_CORE_] = {"Max core file size", "bytes"},
        [RLIMIT_RSS_] = {"Max resident set", "bytes"},
        [RLIMIT_NPROC_] = {"Max processes", "processes"},
        [RLIMIT_NOFILE_] = {"Max open files", "files"},
        [RLIMIT_MEMLOCK_] = {"Max locked memory", "bytes"},
        [RLIMIT_AS_] = {"Max address space", "bytes"},
        [RLIMIT_LOCKS_] = {"Max file locks", "locks"},
        [RLIMIT_SIGPENDING_] = {"Max pending signals", "signals"},
        [RLIMIT_MSGQUEUE_] = {"Max msgqueue size", "bytes"},
        [RLIMIT_NICE_] = {"Max nice priority", NULL},
        [RLIMIT_RTPRIO_] = {"Max realtime priority", NULL},
        [RLIMIT_RTTIME_] = {"Max realtime timeout", "us"},
    };
    struct task *task = proc_get_task(entry);
    if (task == NULL)
        return _ESRCH;
    struct rlimit_ limits[RLIMIT_NLIMITS_];
    lock(&task->group->lock, 0);
    memcpy(limits, task->group->limits, sizeof(limits));
    unlock(&task->group->lock);
    proc_put_task(task);

    // Linux pads the last column too, where there is one.
    proc_printf(buf, "%-25s %-20s %-20s %-10s\n", "Limit", "Soft Limit", "Hard Limit", "Units");
    for (int i = 0; i < RLIMIT_NLIMITS_; i++) {
        proc_printf(buf, "%-25s ", names[i].name);
        for (int hard = 0; hard < 2; hard++) {
            rlim_t_ value = hard ? limits[i].max : limits[i].cur;
            if (value == RLIM_INFINITY_)
                proc_printf(buf, "%-20s ", "unlimited");
            else
                proc_printf(buf, "%-20llu ", (unsigned long long) value);
        }
        if (names[i].unit != NULL)
            proc_printf(buf, "%-10s", names[i].unit);
        proc_printf(buf, "\n");
    }
    return 0;
}

// CPU time, time spent runnable and waiting for a CPU, and turns on one. Darwin
// tells nobody the second, and nothing counts the third.
static int proc_pid_schedstat_show(struct proc_entry *entry, struct proc_data *buf) {
    struct task *task = proc_get_task(entry);
    if (task == NULL)
        return _ESRCH;
    uint64_t user = 0, system = 0;
    if (!task->zombie && !task->exiting)
        task_thread_cpu_time_ns(task, &user, &system);
    proc_put_task(task);
    proc_printf(buf, "%llu 0 0\n", (unsigned long long) (user + system));
    return 0;
}

// Linux's oom_badness, as proc_oom_score scales it: thousandths of the memory
// there is, moved by oom_score_adj, between 0 and 1333. One that is never to
// be killed is 0.
static int proc_pid_oom_score_show(struct proc_entry *entry, struct proc_data *buf) {
    struct task *task = proc_get_task(entry);
    if (task == NULL)
        return _ESRCH;
    int adj = task->oom_score_adj;
    struct mm *mm = proc_task_mm_retain(task);
    long score = 0;
    if (mm != NULL && adj != -1000) {
        struct proc_mem_usage usage = proc_mem_usage(&mm->mem);
        uint64_t total = get_mem_usage().total / PAGE_SIZE;
        long used = total != 0 ? (long) ((uint64_t) usage.rss * 1000 / total) : 0;
        score = (1000 + used + adj) * 2 / 3;
        if (score < 0)
            score = 0;
    }
    if (mm != NULL)
        mm_release(mm);
    proc_put_task(task);
    proc_printf(buf, "%ld\n", score);
    return 0;
}

// oom_score_adj as it was before 2.6.36, -17 to 15.
static int proc_pid_oom_adj_show(struct proc_entry *entry, struct proc_data *buf) {
    struct task *task = proc_get_task(entry);
    if (task == NULL)
        return _ESRCH;
    int adj = task->oom_score_adj;
    proc_put_task(task);
    proc_printf(buf, "%d\n", adj == 1000 ? 15 : adj * 17 / 1000);
    return 0;
}

static int proc_pid_parse_long(struct proc_data *data, long long *value) {
    char text[32], *end;
    size_t n = data->size;
    while (n > 0 && isspace((unsigned char) data->data[n - 1]))
        n--;
    if (n == 0 || n >= sizeof(text))
        return _EINVAL;
    memcpy(text, data->data, n);
    text[n] = '\0';
    errno = 0;
    *value = strtoll(text, &end, 0);
    return *end != '\0' || errno != 0 ? _EINVAL : 0;
}

static int proc_pid_oom_adj_update(struct proc_entry *entry, struct proc_data *data) {
    long long value;
    int err = proc_pid_parse_long(data, &value);
    if (err < 0)
        return err;
    if (value < -17 || value > 15)
        return _EINVAL;
    struct task *task = proc_get_task(entry);
    if (task == NULL)
        return _ESRCH;
    task->oom_score_adj = value == 15 ? 1000 : (int) value * 1000 / 17;
    proc_put_task(task);
    return 0;
}

// PR_SET_TIMERSLACK's, for a process with the right to change another's
// scheduling. Anybody may open it, and only then is told.
static int proc_pid_timerslack_show(struct proc_entry *entry, struct proc_data *buf) {
    struct task *task = proc_get_task(entry);
    if (task == NULL)
        return _ESRCH;
    int err = task == current || current_capable(CAP_SYS_NICE_) ? 0 : _EPERM;
    if (err == 0)
        proc_printf(buf, "%llu\n", (unsigned long long) task_timer_slack(task));
    proc_put_task(task);
    return err;
}
static int proc_pid_timerslack_update(struct proc_entry *entry, struct proc_data *data) {
    long long value;
    int err = proc_pid_parse_long(data, &value);
    if (err < 0)
        return err;
    if (value < 0)
        return _EINVAL;
    struct task *task = proc_get_task(entry);
    if (task == NULL)
        return _ESRCH;
    if (task != current && !current_capable(CAP_SYS_NICE_))
        err = _EPERM;
    else
        task_set_timer_slack(task, (uint64_t) value);
    proc_put_task(task);
    return err;
}

static int proc_pid_personality_show(struct proc_entry *entry, struct proc_data *buf) {
    struct task *task = proc_get_task(entry);
    if (task == NULL)
        return _ESRCH;
    proc_printf(buf, "%08x\n", task->group->personality);
    proc_put_task(task);
    return 0;
}

// The system call a task is waiting in: its number, its six arguments, and the
// stack and program counters. "running" for one that is not waiting, and for a
// native program, which makes none.
static int proc_pid_syscall_show(struct proc_entry *entry, struct proc_data *buf) {
    struct task *task = proc_get_task(entry);
    if (task == NULL)
        return _ESRCH;
    if (task->zombie || task->exiting) {
        proc_printf(buf, "-1 0x0 0x0\n");
    } else if (task->native_running != NULL || (task != current && !task->io_block)) {
        proc_printf(buf, "running\n");
    } else {
        qword_t args[6], ip, sp;
        qword_t nr = ptrace_syscall_now(task, args, &ip, &sp);
        proc_printf(buf, "%lld", (long long) nr);
        for (int i = 0; i < 6; i++)
            proc_printf(buf, " 0x%llx", (unsigned long long) args[i]);
        proc_printf(buf, " 0x%llx 0x%llx\n", (unsigned long long) sp, (unsigned long long) ip);
    }
    proc_put_task(task);
    return 0;
}

// The kernel function a task sleeps in, by name. AOK has none to name, and "0"
// is what Linux says of one that is not asleep or not the reader's to ask of.
static int proc_pid_wchan_show(struct proc_entry *UNUSED(entry), struct proc_data *buf) {
    proc_printf(buf, "0");
    return 0;
}
