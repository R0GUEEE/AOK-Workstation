// A file's flags -- append-only, immutable, no-dump, what lsattr shows and
// chattr sets -- by ioctl (FS_IOC_GETFLAGS, FS_IOC_FSGETXATTR and their setters)
// and, since Linux 6.17, by file_getattr(2) and file_setattr(2).
//
// The four Linux's tmpfs has: immutable, append-only, no-dump and no-atime. The
// first two are kept to wherever a file or a directory is changed (file_flags in
// kernel/fs.h, and who asks it); the others are passed on by a directory to
// what is made in it, and on a tmpfs no-atime stops the time of the last read from
// being kept (elsewhere the host keeps it). Any other is
// EOPNOTSUPP, as from a Linux filesystem without it. They are an extended
// attribute of the file's own, so they go where its attributes do: into a saved
// session, an exported filesystem and an overlay's upper layer.
//
// The errors are tmpfs's, measured on Linux 6.18: tests/manual/file_flags.c and
// file_flags_kept.c.

#define FILE_FLAGS_KEPT (FILE_IMMUTABLE_ | FILE_APPEND_ | FILE_NODUMP_ | FILE_NOATIME_)

static _Atomic bool file_flags_seen, file_flags_paused;

void file_flags_note(void) {
    atomic_store_explicit(&file_flags_seen, true, memory_order_relaxed);
}
bool file_flags_in_use(void) {
    return atomic_load_explicit(&file_flags_seen, memory_order_relaxed);
}
void file_flags_pause(bool pause) {
    atomic_store_explicit(&file_flags_paused, pause, memory_order_relaxed);
}

dword_t file_flags_inherited(dword_t dir_flags) {
    if (atomic_load_explicit(&file_flags_paused, memory_order_relaxed))
        return 0; // a restore gives each file its own
    return dir_flags & (FILE_NODUMP_ | FILE_NOATIME_);
}

static bool file_flags_mount(struct mount *mount) {
    return mount != NULL && (mount->fs == &fakefs || mount->fs == &tmpfs || mount->fs == &devtmpfs ||
            mount->fs == &overlayfs);
}

static dword_t file_flags_read(struct mount *mount, const char *path, struct fd *fd) {
    dword_t flags = 0;
    if (fd != NULL && fd_is_opath_link(fd))
        return 0; // a symlink's, a FIFO's: they have none
    if (!file_flags_mount(mount) || xattr_ops_for_mount(mount)->get(mount, path, fd,
                XATTR_NAME_FILE_FLAGS_, &flags, sizeof(flags)) != sizeof(flags))
        return 0;
    return flags;
}

dword_t file_flags(struct mount *mount, const char *path, struct fd *fd) {
    if (!file_flags_in_use() || atomic_load_explicit(&file_flags_paused, memory_order_relaxed))
        return 0;
    return file_flags_read(mount, path, fd);
}

dword_t file_flags_at(struct fd *at, const char *path, bool follow) {
    // AT_EMPTY_PATH, as access_check_at takes it.
    if (path[0] == '\0') {
        if (at != AT_PWD)
            return file_flags(at->mount, NULL, at);
        path = ".";
    }
    struct fd *fd = NULL;
    struct mount *mount = NULL;
    char mount_path[MAX_PATH], guest_path[MAX_PATH];
    int mount_flags;
    struct statbuf stat;
    if (generic_xattr_lookup(at, path, follow, &fd, &mount, mount_path, &mount_flags, guest_path, &stat) < 0)
        return 0;
    dword_t flags = file_flags(fd != NULL ? fd->mount : mount, mount_path, fd);
    if (fd != NULL)
        fd_close(fd);
    else
        mount_release(mount);
    return flags;
}

// FS_IOC_FSGETXATTR and file_getattr number them another way.
static const struct { dword_t flag, xflag; } file_flag_numbers[] = {
    {FILE_IMMUTABLE_, 0x8}, {FILE_APPEND_, 0x10}, {FILE_NOATIME_, 0x40}, {FILE_NODUMP_, 0x80},
};
static dword_t file_flags_to_x(dword_t flags) {
    dword_t x = 0;
    for (unsigned i = 0; i < sizeof(file_flag_numbers) / sizeof(file_flag_numbers[0]); i++)
        if (flags & file_flag_numbers[i].flag)
            x |= file_flag_numbers[i].xflag;
    return x;
}

struct file_attr_ {
    qword_t xflags;
    dword_t extsize;
    dword_t nextents;
    dword_t projid;
    dword_t cowextsize;
};

// FS_IOC_FSGETXATTR's.
struct fsxattr_ {
    dword_t xflags;
    dword_t extsize;
    dword_t nextents;
    dword_t projid;
    dword_t cowextsize;
    byte_t pad[8];
};
static_assert(sizeof(struct fsxattr_) == 28, "struct fsxattr");

// Whether a file is on a filesystem that would keep flags for it.
static bool file_flags_kept(struct mount *mount, mode_t_ mode) {
    return file_flags_mount(mount) && (S_ISREG(mode) || S_ISDIR(mode));
}

// Linux's vfs_fileattr_set. `other` is anything asked for that is not kept.
static int file_flags_set(struct xattr_target *t, dword_t flags, bool other) {
    if (t->mount_flags & MS_READONLY_)
        return _EROFS;
    if (current->fsuid != t->stat.uid && !capable_wrt_inode(&t->stat, CAP_FOWNER_))
        return _EPERM;
    struct mount *mount = target_mount(t);
    dword_t was = file_flags_read(mount, target_path(t), t->fd);
    if (((flags ^ was) & (FILE_IMMUTABLE_ | FILE_APPEND_)) && !current_capable(CAP_LINUX_IMMUTABLE_))
        return _EPERM;
    if (other || (flags & ~FILE_FLAGS_KEPT))
        return _EOPNOTSUPP;
    if (flags == was)
        return 0;
    const struct xattr_ops *ops = xattr_ops_for_mount(mount);
    int err = flags == 0 ? ops->remove(mount, target_path(t), t->fd, XATTR_NAME_FILE_FLAGS_) :
        ops->set(mount, target_path(t), t->fd, XATTR_NAME_FILE_FLAGS_, &flags, sizeof(flags), 0);
    if (err < 0)
        return err;
    file_flags_note();
    xattr_changed(t);
    return 0;
}

// The same, by the other numbers.
static int file_flags_set_x(struct xattr_target *t, qword_t xflags, dword_t extsize, dword_t projid,
        dword_t cowextsize) {
    dword_t flags = 0;
    for (unsigned i = 0; i < sizeof(file_flag_numbers) / sizeof(file_flag_numbers[0]); i++) {
        if (xflags & file_flag_numbers[i].xflag)
            flags |= file_flag_numbers[i].flag;
        xflags &= ~(qword_t) file_flag_numbers[i].xflag;
    }
    return file_flags_set(t, flags, xflags != 0 || extsize != 0 || projid != 0 || cowextsize != 0);
}

bool file_flags_ioctl(struct fd *fd, dword_t cmd, guest_addr_t arg, int *res) {
    // The size in the number is that of a long, though the flags are an int.
    const bool is64 = guest_abi_is_64bit(current->abi);
    const dword_t getflags = is64 ? 0x80086601 : 0x80046601;
    const dword_t setflags = is64 ? 0x40086602 : 0x40046602;
    if (cmd != getflags && cmd != setflags && cmd != FS_IOC_FSGETXATTR_ && cmd != FS_IOC_FSSETXATTR_)
        return false;
    if (!file_flags_kept(fd->mount, fd->type)) {
        *res = _ENOTTY;
        return true;
    }
    dword_t flags = 0;
    struct fsxattr_ x = {};
    if (cmd == getflags) {
        flags = file_flags_read(fd->mount, NULL, fd);
        *res = user_put(arg, flags) ? _EFAULT : 0;
        return true;
    }
    if (cmd == FS_IOC_FSGETXATTR_) {
        x.xflags = file_flags_to_x(file_flags_read(fd->mount, NULL, fd));
        *res = user_put(arg, x) ? _EFAULT : 0;
        return true;
    }
    if (cmd == setflags ? user_get(arg, flags) : user_get(arg, x)) {
        *res = _EFAULT;
        return true;
    }
    struct xattr_target t;
    *res = target_from_fd(&t, fd);
    if (*res >= 0)
        *res = cmd == setflags ? file_flags_set(&t, flags, false) :
            file_flags_set_x(&t, x.xflags, x.extsize, x.projid, x.cowextsize);
    target_release(&t);
    return true;
}

dword_t sys_file_getattr_guest(fd_t dfd, guest_addr_t path_addr, guest_addr_t attr_addr,
        qword_t size, dword_t at_flags) {
    STRACE("file_getattr(%d, %#llx, %#llx, %llu, %#x)", dfd, (unsigned long long) path_addr,
            (unsigned long long) attr_addr, (unsigned long long) size, at_flags);
    if (at_flags & ~XATTR_AT_FLAGS)
        return _EINVAL;
    if (size > PAGE_SIZE)
        return _E2BIG;
    if (size < sizeof(struct file_attr_))
        return _EINVAL;
    struct xattr_target t;
    int err = target_from_at(&t, dfd, path_addr, at_flags);
    if (err >= 0 && !file_flags_kept(target_mount(&t), t.stat.mode))
        err = _EOPNOTSUPP;
    // A longer struct is a later version of it, whose rest is zero.
    char attr[PAGE_SIZE] = {};
    if (err >= 0)
        ((struct file_attr_ *) attr)->xflags =
            file_flags_to_x(file_flags_read(target_mount(&t), target_path(&t), t.fd));
    target_release(&t);
    if (err < 0)
        return err;
    return user_write(attr_addr, attr, (size_t) size) ? _EFAULT : 0;
}

dword_t sys_file_setattr_guest(fd_t dfd, guest_addr_t path_addr, guest_addr_t attr_addr,
        qword_t size, dword_t at_flags) {
    STRACE("file_setattr(%d, %#llx, %#llx, %llu, %#x)", dfd, (unsigned long long) path_addr,
            (unsigned long long) attr_addr, (unsigned long long) size, at_flags);
    if (at_flags & ~XATTR_AT_FLAGS)
        return _EINVAL;
    struct file_attr_ attr;
    int err = user_read_struct(attr_addr, &attr, sizeof(attr), sizeof(attr), size);
    if (err < 0)
        return err;
    struct xattr_target t;
    err = target_from_at(&t, dfd, path_addr, at_flags);
    if (err >= 0 && !file_flags_kept(target_mount(&t), t.stat.mode))
        err = _EOPNOTSUPP;
    if (err >= 0)
        err = file_flags_set_x(&t, attr.xflags, attr.extsize, attr.projid, attr.cowextsize);
    target_release(&t);
    return err;
}

dword_t sys_file_getattr(fd_t dfd, addr_t path, addr_t attr, dword_t size, dword_t at_flags) {
    return sys_file_getattr_guest(dfd, path, attr, size, at_flags);
}
dword_t sys_file_setattr(fd_t dfd, addr_t path, addr_t attr, dword_t size, dword_t at_flags) {
    return sys_file_setattr_guest(dfd, path, attr, size, at_flags);
}
