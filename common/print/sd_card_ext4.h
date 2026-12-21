/* SPDX-License-Identifier: MPL-2.0 */
/* Linux executor for the storage operations in sd_card_format.h. The
 * maintenance lock is held by the caller until both mounts are accepted.
 * Never open a disk name, partition number or command supplied by a user. */
#ifndef DENEB_SD_CARD_EXT4_H
#define DENEB_SD_CARD_EXT4_H

#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/prctl.h>

/* OpenWrt's musl declares statx without the mount ID field. Use the
 * kernel layout for the raw syscall without redefining libc's types. */
#ifndef STATX_MNT_ID
#define statx sd_kernel_statx
#define statx_timestamp sd_kernel_statx_timestamp
#include <linux/stat.h>
#undef statx_timestamp
#undef statx
typedef struct sd_kernel_statx format_statx_t;
#else
typedef struct statx format_statx_t;
#endif

#define SD_MKE2FS "/usr/sbin/mke2fs"
#ifndef DENEB_MKFS_TIMEOUT_MS
#define DENEB_MKFS_TIMEOUT_MS 120000
#endif

static bool verify_block(int fd, dev_t device, uint64_t seq, uint64_t sectors)
{
    struct stat st;
    uint64_t current, size;
    int sector_size, ro;
    return !fstat(fd, &st) && S_ISBLK(st.st_mode) && st.st_rdev == device &&
           !ioctl(fd, BLKGETDISKSEQ, &current) && current == seq &&
           !ioctl(fd, BLKGETSIZE64, &size) && size == sectors * 512 &&
           !ioctl(fd, BLKSSZGET, &sector_size) && sector_size == 512 &&
           !ioctl(fd, BLKROGET, &ro) && !ro;
}

#ifndef STATX_MNT_ID_UNIQUE
#define STATX_MNT_ID_UNIQUE 0x00004000U
#endif

/* A replacement mount of the same filesystem can reuse both dev and ino. */
static uint64_t format_mount_id(int fd)
{
    format_statx_t st;
    if (syscall(SYS_statx, fd, "", AT_EMPTY_PATH, STATX_MNT_ID_UNIQUE, &st) ||
        !(st.stx_mask & STATX_MNT_ID_UNIQUE))
        return 0;
    return st.stx_mnt_id;
}

/* Unmount required closing the data descriptor. Check that deneb-logs is
 * empty and still on the original mount. Mount writers must honor the
 * maintenance lock. A privileged writer bypassing it can mount over the
 * opened folder between openat and move_mount. */
static void restore_logs(int logs, uint64_t mount_id)
{
    int volume = open(SD_DATA, SD_READ | O_DIRECTORY);
    if (volume < 0)
        return;
    int folder = openat(volume, "deneb-logs", SD_READ | O_DIRECTORY);
    uint64_t seq;
    if (folder >= 0 && format_mount_id(volume) == mount_id &&
        format_mount_id(folder) == mount_id &&
        matches_layout(&proposed.info, &proposed.layout, volume, logs) &&
        empty_folder(folder) && same_volume(volume) &&
        read_sequence(&seq) && seq == proposed.diskseq)
        (void)syscall(SYS_move_mount, logs, "", folder, "",
                      MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH);
    if (folder >= 0)
        close(folder);
    close(volume);
}

/* Unmount only Deneb's approved sources. No lazy or forced detach. A
 * missing mount is eligible only if there is nothing to hide below it. */
static bool detach_card(void)
{
    int volume = open(SD_DATA, SD_READ | O_DIRECTORY);
    if (volume < 0)
        return false;
    bool empty = empty_target(volume);
    if (empty) {
        close(volume);
        return true;
    }
    int logs = openat(volume, "deneb-logs", SD_READ | O_DIRECTORY);
    bool absent = logs < 0 && errno == ENOENT;
    struct stat data_st, log_st;
    format_card_t now;
    bool ok = format_snapshot(&now) && same_card(&proposed, &now) &&
              now.info.data_partition && now.info.data_partition == proposed.info.data_partition &&
              same_volume(volume) && !fstat(volume, &data_st) &&
              (absent || (logs >= 0 && !fstat(logs, &log_st)));
    bool separate = ok && !absent && data_st.st_dev != log_st.st_dev;
    int backup = -1;
    uint64_t mount_id = 0;
    if (separate) {
        mount_id = format_mount_id(volume);
        if (mount_id && matches_layout(&proposed.info, &proposed.layout, volume, logs))
            backup = syscall(SYS_open_tree, logs, "", OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC | AT_EMPTY_PATH);
        ok = backup >= 0;
    }
    if (logs >= 0)
        close(logs);
    if (ok && separate)
        ok = !umount2(SD_DATA "/deneb-logs", UMOUNT_NOFOLLOW) && same_volume(volume);
    close(volume);
    if (ok && umount2(SD_DATA, UMOUNT_NOFOLLOW)) {
        if (separate)
            restore_logs(backup, mount_id);
        ok = false;
    }
    if (backup >= 0)
        close(backup);
    return ok;
}

static void partition_entry(unsigned char *entry, uint64_t start, uint64_t count)
{
    entry[4] = 0x83;
    for (unsigned i = 0; i < 4; ++i) {
        entry[8 + i] = (unsigned char)(start >> (8 * i));
        entry[12 + i] = (unsigned char)(count >> (8 * i));
    }
}

/* Only the maintenance owner can start a guard. It may outlive a caller
 * timeout if a device operation has not yet returned from the kernel. */
static pid_t pending_format_io;

static bool format_io_idle(void)
{
    if (pending_format_io) {
        pid_t done = waitpid(pending_format_io, NULL, WNOHANG);
        if (!done || (done < 0 && errno != ECHILD))
            return false;
        pending_format_io = 0;
    }
    return true;
}

static bool reap_format_child(pid_t child)
{
    int status;
    pid_t done;
    do {
        done = waitpid(child, &status, 0);
    } while (done < 0 && errno == EINTR);
    return done == child && WIFEXITED(status) && !WEXITSTATUS(status);
}

/* This wait runs only in the isolated device process. Even a killed
 * mke2fs must finish releasing the partition before the guard can exit. */
static bool finish_mkfs(pid_t child)
{
    if (child <= 0)
        return false;
    int fd = syscall(SYS_pidfd_open, child, 0);
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    bool exited = fd >= 0 && poll(&pfd, 1, DENEB_MKFS_TIMEOUT_MS) == 1 &&
                  (pfd.revents & POLLIN);
    if (!exited)
        kill(child, SIGKILL);
    if (fd >= 0)
        close(fd);
    return reap_format_child(child) && exited;
}

/* Write the table with an unfinished marker. A new boot must not pick
 * an old filesystem at one of the new offsets as its writable volume. */
static bool write_layout(int fd, const deneb_sd_layout_t *layout)
{
    unsigned char mbr[512] = "DENEBSD!";
    partition_entry(mbr + 446, layout->log_start, layout->log_sectors);
    partition_entry(mbr + 462, layout->data_start, layout->data_sectors);
    mbr[510] = 0x55;
    mbr[511] = 0xaa;
    return pwrite(fd, mbr, sizeof(mbr), 0) == sizeof(mbr) && !fsync(fd);
}

static bool make_volume(int channel, bool logs, dev_t dev, uint64_t seq, uint64_t sectors)
{
    int block = open(logs ? SD_DEVICE "p1" : SD_DEVICE "p2", SD_READ);
    if (block < 0)
        return false;
    bool ok = false;
    if (verify_block(block, dev, seq, sectors) && caller_present(channel)) {
        pid_t child = _Fork();
        if (!child) {
            /* The utility only needs the verified partition. One -F skips
             * the signature prompt, never the in-use protection. */
            if (dup2(block, 3) < 0 || fcntl(3, F_SETFD, 0) ||
                syscall(SYS_close_range, 4U, ~0U, 0))
                _exit(126);
            int sink = open("/dev/null", O_RDWR);
            if (sink < 0 || dup2(sink, 0) < 0 || dup2(sink, 1) < 0 || dup2(sink, 2) < 0)
                _exit(126);
            char *const env[] = {"LC_ALL=C", NULL};
            char *const args[] = {SD_MKE2FS, "-q", "-F", "-t", "ext4", "-E", "nodiscard", "-L",
                                  logs ? "deneb-logs" : "deneb-data", "/proc/self/fd/3", NULL};
            execve(SD_MKE2FS, args, env);
            _exit(127);
        }
        ok = finish_mkfs(child) && verify_block(block, dev, seq, sectors) && !fsync(block);
    }
    return !close(block) && ok;
}

/* Only this process opens the formatter's block devices. Keep the first
 * exclusive description across the scan, refresh and write. Each request
 * needs a new decision by the caller, including after the last refresh. */
enum format_op { IO_CLAIM, IO_SCAN, IO_PIN, IO_REFRESH, IO_TABLE, IO_LOGS, IO_DATA, IO_MARK };
struct format_request {
    enum format_op op;
    dev_t dev;
};

static bool device_worker(int channel, dev_t dev, uint64_t seq, const deneb_sd_layout_t *layout)
{
    uint64_t sectors = layout->data_start + layout->data_sectors;
    int pin = -1, disk = -1;
    struct format_request req;
    for (;;) {
        ssize_t n = recv(channel, &req, sizeof(req), 0);
        if (!n)
            return (disk < 0 || !close(disk)) && (pin < 0 || !close(pin));
        if (n != sizeof(req) || (pin >= 0 && !verify_block(pin, dev, seq, sectors)))
            return false;
        switch (req.op) {
        case IO_CLAIM:
        case IO_REFRESH:
            if (disk < 0)
                disk = open(SD_DEVICE, O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_EXCL);
            if (disk < 0 || !verify_block(disk, dev, seq, sectors) || ioctl(disk, BLKRRPART))
                return false;
            break;
        case IO_SCAN:
            if (disk < 0 || inspect_bytes(disk, sectors * 512, channel) != DENEB_SD_EMPTY)
                return false;
            break;
        case IO_PIN:
            pin = open(SD_DEVICE, SD_READ);
            if (pin < 0 || !verify_block(pin, dev, seq, sectors))
                return false;
            break;
        case IO_TABLE:
            if (disk < 0 || !verify_block(disk, dev, seq, sectors) ||
                !caller_present(channel) || !write_layout(disk, layout) ||
                ioctl(disk, BLKRRPART) || close(disk))
                return false;
            disk = -1;
            break;
        case IO_LOGS:
        case IO_DATA:
            if (!make_volume(channel, req.op == IO_LOGS, req.dev, seq,
                             req.op == IO_LOGS ? layout->log_sectors : layout->data_sectors))
                return false;
            break;
        case IO_MARK:
            /* Reread the marker before the last close drops the cached
             * table. Mounting must never reopen the card for it. */
            disk = open(SD_DEVICE, O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_EXCL);
            if (disk < 0 || !verify_block(disk, dev, seq, sectors) ||
                !caller_present(channel) || pwrite(disk, "1", 1, 7) != 1 ||
                fsync(disk) || layout_tag(disk, dev) != 1 || close(disk))
                return false;
            disk = -1;
            break;
        default:
            return false;
        }
        if (send(channel, "1", 1, MSG_NOSIGNAL) != 1)
            return false;
    }
}

/* The guard keeps the lock but never opens the device. Reaping the device
 * owner covers even delayed final release during exit, in either fd order. */
static bool start_format_io(struct format_context *ctx, dev_t dev, uint64_t seq,
                            const deneb_sd_layout_t *layout)
{
    int pair[2];
    if (ctx->lock < 0 || !format_io_idle() ||
        socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair))
        return false;
    pid_t guard = fork();
    if (!guard) {
        unsigned low = pair[1] < ctx->lock ? pair[1] : ctx->lock;
        unsigned high = pair[1] < ctx->lock ? ctx->lock : pair[1];
        if ((low && syscall(SYS_close_range, 0U, low - 1, 0)) ||
            (low + 1 < high && syscall(SYS_close_range, low + 1, high - 1, 0)) ||
            syscall(SYS_close_range, high + 1, ~0U, 0) ||
            prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0))
            _exit(1);
        pid_t worker = _Fork();
        if (!worker) {
            close(ctx->lock);
            _exit(device_worker(pair[1], dev, seq, layout) ? 0 : 1);
        }
        close(pair[1]);
        bool ok = worker > 0 && reap_format_child(worker);
        /* If the worker died during mke2fs, its child is now ours. */
        while (waitpid(-1, NULL, 0) > 0 || errno == EINTR)
            ok = false;
        _exit(ok ? 0 : 1);
    }
    close(pair[1]);
    if (guard < 0) {
        close(pair[0]);
        return false;
    }
    ctx->device = dev;
    ctx->guard = guard;
    ctx->channel = pair[0];
    return true;
}

static bool request_io(struct format_context *ctx, enum format_op op, dev_t dev, int timeout)
{
    struct format_request req = {.op = op, .dev = dev};
    struct pollfd pfd = {.fd = ctx->channel, .events = POLLIN};
    char reply;
    if (ctx->guard > 0 && send(pfd.fd, &req, sizeof(req), MSG_DONTWAIT | MSG_NOSIGNAL) == sizeof(req) &&
        poll(&pfd, 1, timeout) == 1 && (pfd.revents & POLLIN) &&
        recv(pfd.fd, &reply, 1, MSG_DONTWAIT) == 1 && reply == '1')
        return true;
    ctx->failed = true;
    return false;
}

/* Never kill the guard or wait twice on a timed-out request. Shutdown
 * prevents any further commands, even if a fork inherited this endpoint. */
static bool stop_format_io(struct format_context *ctx)
{
    if (!ctx->guard)
        return true;
    shutdown(ctx->channel, SHUT_RDWR);
    close(ctx->channel);
    int fd = syscall(SYS_pidfd_open, ctx->guard, 0);
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    bool exited = fd >= 0 && poll(&pfd, 1, ctx->failed ? 100 : DENEB_MKFS_TIMEOUT_MS) == 1 &&
                  (pfd.revents & POLLIN);
    if (fd >= 0)
        close(fd);
    int status;
    pid_t done = waitpid(ctx->guard, &status, WNOHANG);
    if (!done || (done < 0 && errno != ECHILD))
        pending_format_io = ctx->guard;
    bool ok = !ctx->failed && exited && done == ctx->guard &&
              WIFEXITED(status) && !WEXITSTATUS(status);
    ctx->guard = 0;
    return ok;
}

static bool format_ext4(void *context, format_step_t step, uint64_t seq,
                        const deneb_sd_layout_t *layout)
{
    struct format_context *ctx = context;
    uint64_t sectors = layout->data_start + layout->data_sectors;
    dev_t dev;
    int dir = open(SD_SYS, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    if (dir < 0)
        return false;
    bool ok = read_dev(dir, &dev);
    close(dir);
    if (!ok || ((ctx->guard || step == SD_MOUNT_BOTH) && ctx->device != dev))
        return false;
    if (step == SD_CHECK_ZERO) {
        return ctx->first && first_target(ctx) && start_format_io(ctx, dev, seq, layout) &&
               request_io(ctx, IO_CLAIM, dev, DENEB_MKFS_TIMEOUT_MS) && first_target(ctx) &&
               request_io(ctx, IO_SCAN, dev, scan_timeout(sectors));
    }
    if (step == SD_DETACH) {
        return (ctx->first || start_format_io(ctx, dev, seq, layout)) &&
               request_io(ctx, IO_PIN, dev, DENEB_MKFS_TIMEOUT_MS) &&
               deneb_sd_format_supported() && (ctx->first ? first_target(ctx) : detach_card());
    }
    if (step == SD_PARTITION) {
        return request_io(ctx, IO_REFRESH, dev, DENEB_MKFS_TIMEOUT_MS) &&
               (!ctx->first || first_target(ctx)) &&
               request_io(ctx, IO_TABLE, dev, DENEB_MKFS_TIMEOUT_MS);
    }
    dev_t logs, data;
    if (!layout_devices(layout, &logs, &data))
        return false;
    if (step == SD_LOG_FS)
        return request_io(ctx, IO_LOGS, logs, DENEB_MKFS_TIMEOUT_MS);
    if (step == SD_DATA_FS)
        return request_io(ctx, IO_DATA, data, DENEB_MKFS_TIMEOUT_MS);
    /* Finish even the final device close before attaching either mount.
     * The caller retains maintenance and rechecks the card before mounting.
     * The device process already confirmed the marker. Neither mounting
     * nor acceptance reads it again; the caller clears the confirmation. */
    if (step == SD_FINISH_IO) {
        bool marked = request_io(ctx, IO_MARK, dev, DENEB_MKFS_TIMEOUT_MS) &&
                      stop_format_io(ctx);
        confirmed = marked ? (struct format_marker){dev, seq} : (struct format_marker){0};
        return marked;
    }
    if (step != SD_MOUNT_BOTH || ctx->guard || confirmed.disk != dev || confirmed.seq != seq)
        return false;

    const format_card_t *card = ctx->first ? ctx->first : &proposed;
    const char *previous = card->saved[0] && strcmp(card->cid, card->saved) ?
                           card->saved : NULL;
    int target = open(SD_DATA, SD_READ | O_DIRECTORY);
    if (target < 0)
        return false;
    ok = select_split(target, card->cid, previous, &ctx->published);
    close(target);
    return ok;
}
#endif
