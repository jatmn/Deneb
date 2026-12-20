/* SPDX-License-Identifier: MPL-2.0 */
/* Linux executor for the storage operations in sd_card_format.h. The
 * maintenance lock is held by the caller until both mounts are accepted.
 * Never open a disk name, partition number or command supplied by a user. */
#ifndef DENEB_SD_CARD_EXT4_H
#define DENEB_SD_CARD_EXT4_H

#include <linux/fs.h>
#include <sys/ioctl.h>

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

/* Only the exclusive maintenance owner can start or reap this worker.
 * A killed task in kernel I/O may outlive the timeout. It must keep the
 * inherited lock until it actually exits, even across a UI restart. */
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

static bool finish_format_io(pid_t child)
{
    if (child <= 0)
        return false;
    int fd = syscall(SYS_pidfd_open, child, 0);
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    bool exited = fd >= 0 && poll(&pfd, 1, DENEB_MKFS_TIMEOUT_MS) == 1 &&
                  (pfd.revents & POLLIN);
    if (!exited) {
        kill(child, SIGKILL);
        if (fd >= 0)
            (void)poll(&pfd, 1, 100);
    }
    if (fd >= 0)
        close(fd);
    int status;
    pid_t done = waitpid(child, &status, WNOHANG);
    if (!done || (done < 0 && errno != ECHILD))
        pending_format_io = child;
    return exited && done == child && WIFEXITED(status) && !WEXITSTATUS(status);
}

/* The write and its flush share one deadline. A stalled child keeps the
 * verified device description and maintenance lock, but no UI or API
 * sockets, pipes or unrelated locks. A zero length only flushes mke2fs. */
static bool commit_block(int fd, int lock, const void *data, size_t size, off_t offset)
{
    if (fd < 0 || lock < 0 || fd == lock)
        return false;
    pid_t child = fork();
    if (!child) {
        unsigned low = fd < lock ? fd : lock;
        unsigned high = fd < lock ? lock : fd;
        if ((low && syscall(SYS_close_range, 0U, low - 1, 0)) ||
            (low + 1 < high && syscall(SYS_close_range, low + 1, high - 1, 0)) ||
            syscall(SYS_close_range, high + 1, ~0U, 0))
            _exit(1);
        if (size && pwrite(fd, data, size, offset) != (ssize_t)size)
            _exit(1);
        _exit(fsync(fd) ? 1 : 0);
    }
    return finish_format_io(child);
}

/* Write the table with an unfinished marker. A new boot must not pick
 * an old filesystem at one of the new offsets as its writable volume. */
static bool write_layout(int fd, int lock, const deneb_sd_layout_t *layout)
{
    unsigned char mbr[512] = "DENEBSD!";
    partition_entry(mbr + 446, layout->log_start, layout->log_sectors);
    partition_entry(mbr + 462, layout->data_start, layout->data_sectors);
    mbr[510] = 0x55;
    mbr[511] = 0xaa;
    return commit_block(fd, lock, mbr, sizeof(mbr), 0);
}

static bool make_volume(const partition_t *part, uint64_t seq, uint64_t sectors, int lock)
{
    int block = open_partition(part);
    if (block < 0)
        return false;
    bool ok = false;
    if (verify_block(block, part->dev, seq, sectors)) {
        char path[48];
        snprintf(path, sizeof(path), "/proc/self/fd/%d", block);
        pid_t child = fork();
        if (!child) {
            /* Retain the card and lock if the parent goes away. One -F
             * skips the signature prompt, never the in-use protection. */
            if (fcntl(block, F_SETFD, 0) || fcntl(lock, F_SETFD, 0))
                _exit(126);
            char *const env[] = {"LC_ALL=C", NULL};
            char *const args[] = {SD_MKE2FS, "-q", "-F", "-t", "ext4", "-E", "nodiscard", "-L",
                                  part->number == 1 ? "deneb-logs" : "deneb-data", path, NULL};
            execve(SD_MKE2FS, args, env);
            _exit(127);
        }
        ok = finish_format_io(child) && verify_block(block, part->dev, seq, sectors) &&
             commit_block(block, lock, NULL, 0, 0);
    }
    close(block);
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
    if (!ok)
        return false;
    if (step == SD_CHECK_ZERO) {
        if (!ctx->first || !first_target(ctx))
            return false;
        ctx->exclusive = open(SD_DEVICE, O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_EXCL);
        return ctx->exclusive >= 0 && verify_block(ctx->exclusive, dev, seq, sectors) &&
               !ioctl(ctx->exclusive, BLKRRPART) && first_target(ctx) &&
               scan_bounded(dev, sectors, ctx->exclusive) == DENEB_SD_EMPTY;
    }
    if (step == SD_DETACH) {
        if (!format_io_idle())
            return false;
        ctx->pin = open(SD_DEVICE, SD_READ);
        return ctx->pin >= 0 && verify_block(ctx->pin, dev, seq, sectors) &&
               deneb_sd_format_supported() && (ctx->first ? first_target(ctx) : detach_card());
    }
    if (!verify_block(ctx->pin, dev, seq, sectors))
        return false;
    if (step == SD_PARTITION) {
        /* Fail before writing if any partition remains busy, including
         * mounts elsewhere. Re-read the new table before opening p1/p2. */
        /* First use must write through the same exclusive description
         * that was scanned. Check identity and absence of a receipt or
         * partitions again after the final kernel partition refresh. */
        int disk = ctx->first ? ctx->exclusive :
                   open(SD_DEVICE, O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_EXCL);
        if (disk < 0)
            return false;
        ok = verify_block(disk, dev, seq, sectors) && !ioctl(disk, BLKRRPART) &&
             (!ctx->first || (first_target(ctx) && verify_block(disk, dev, seq, sectors))) &&
             write_layout(disk, ctx->lock, layout) && !ioctl(disk, BLKRRPART);
        close(disk);
        ctx->exclusive = -1;
        return ok;
    }

    partition_t logs = {.number = 1}, data = {.number = 2};
    if (!layout_devices(layout, &logs.dev, &data.dev))
        return false;
    if (step == SD_LOG_FS)
        return make_volume(&logs, seq, layout->log_sectors, ctx->lock);
    if (step == SD_DATA_FS)
        return make_volume(&data, seq, layout->data_sectors, ctx->lock);
    if (step != SD_MOUNT_BOTH)
        return false;

    int disk = open(SD_DEVICE, O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_EXCL);
    if (disk < 0)
        return false;
    ok = verify_block(disk, dev, seq, sectors) &&
         commit_block(disk, ctx->lock, "1", 1, 7);
    close(disk);
    const format_card_t *card = ctx->first ? ctx->first : &proposed;
    const char *previous = card->saved[0] && strcmp(card->cid, card->saved) ?
                           card->saved : NULL;
    int target = open(SD_DATA, SD_READ | O_DIRECTORY);
    if (target < 0)
        return false;
    ok = ok && split_layout() == 1 &&
         select_split(target, card->cid, previous, &ctx->published);
    close(target);
    return ok;
}
#endif
