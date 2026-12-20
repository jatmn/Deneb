/* SPDX-License-Identifier: MPL-2.0 */
/* Private to the interactive image's sd_card.c. No mount syscalls are
 * compiled into the RAM monitor, inventory tool, Web API or job service. */
#ifndef DENEB_SD_CARD_MOUNT_H
#define DENEB_SD_CARD_MOUNT_H

static bool empty_folder(int fd)
{
    struct stat here, parent;
    if (fstat(fd, &here) || fstatat(fd, "..", &parent, AT_SYMLINK_NOFOLLOW) ||
        here.st_dev != parent.st_dev || here.st_uid != geteuid() ||
        (here.st_mode & 022))
        return false;
    int scan = openat(fd, ".", SD_READ | O_DIRECTORY);
    if (scan < 0)
        return false;
    DIR *dir = fdopendir(scan);
    if (!dir) {
        close(scan);
        return false;
    }
    errno = 0;
    struct dirent *e;
    while ((e = readdir(dir))) {
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
            break;
    }
    bool empty = !e && !errno;
    closedir(dir);
    return empty;
}

static bool empty_target(int fd)
{
    return same_volume(fd) && empty_folder(fd);
}

static int open_partition(const partition_t *part)
{
    char path[sizeof(SD_DEVICE) + 12];
    snprintf(path, sizeof(path), SD_DEVICE "p%u", part->number);
    int fd = open(path, SD_READ);
    struct stat st;
    if (fd >= 0 && (fstat(fd, &st) || !S_ISBLK(st.st_mode) || st.st_rdev != part->dev)) {
        close(fd);
        return -1;
    }
    return fd;
}

/* The filesystem stays detached until it passes validation. Closing its
 * descriptor discards a rejected mount without unmounting anyone else's. */
static int detached_volume(int block, const char *type)
{
    int fs = syscall(SYS_fsopen, type, FSOPEN_CLOEXEC);
    if (fs < 0)
        return -1;
    int volume = -1;
    char path[48];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", block);
    if (!syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "source", path, 0) &&
        /* FAT synthesizes permissions for both files and directories. */
        (strcmp(type, "vfat") ||
         (!syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "fmask", "0177", 0) &&
          !syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "dmask", "0077", 0))) &&
        !syscall(SYS_fsconfig, fs, FSCONFIG_CMD_CREATE, NULL, NULL, 0))
        volume = syscall(SYS_fsmount, fs, FSMOUNT_CLOEXEC, MOUNT_ATTR_NODEV |
                         MOUNT_ATTR_NOEXEC | MOUNT_ATTR_NOSUID | MOUNT_ATTR_NOSYMFOLLOW);
    close(fs);
    return volume;
}

static bool card_folder(int volume, const char *name, dev_t dev, bool create)
{
    if (create && mkdirat(volume, name, 0700) && errno != EEXIST)
        return false;
    int fd = openat(volume, name, SD_READ | O_DIRECTORY);
    if (fd < 0)
        return !create && errno == ENOENT;
    bool ok = writable_fd(fd, dev);
    close(fd);
    return ok;
}

static bool next_partition(const char *cid, const char *previous, partition_t *next)
{
    field_t current, saved;
    return inspect_next(NULL, false, current, previous ? saved : NULL, next) ==
               DENEB_SD_NO_VOLUME &&
           !strcmp(cid, current) && (!previous || !strcmp(previous, saved)) &&
           next->number;
}

static bool still_present(const char *cid, const char *previous, const partition_t *part)
{
    partition_t now = {.after = part->after};
    return next_partition(cid, previous, &now) &&
           now.number == part->number && now.dev == part->dev;
}

/* The first eight bytes of the reserved MBR boot area distinguish a
 * Deneb layout from an ordinary two-partition card. Never fall back to
 * using the log partition for data after an interrupted format. */
static int split_layout(void)
{
    int fd = open(SD_DEVICE, SD_READ);
    if (fd < 0)
        return -1;
    char tag[8];
    struct stat st;
    dev_t disk;
    int dir = open(SD_SYS, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    bool ok = dir >= 0 && read_dev(dir, &disk) && !fstat(fd, &st) &&
              S_ISBLK(st.st_mode) && st.st_rdev == disk &&
              read(fd, tag, sizeof(tag)) == sizeof(tag);
    if (dir >= 0)
        close(dir);
    close(fd);
    if (!ok || (!memcmp(tag, "DENEBSD", 7) && tag[7] != '1'))
        return -1;
    return !memcmp(tag, "DENEBSD1", 8);
}

static void finish_mount(int published, deneb_sd_state_t state);

static bool select_split(int target, const char *cid, const char *previous, int *published)
{
    deneb_sd_info_t info;
    deneb_sd_layout_t layout;
    field_t current, saved;
    partition_t logs = {.number = 1}, data = {.number = 2, .after = 1};
    if (inspect(&info, false, current, previous ? saved : NULL) != DENEB_SD_NO_VOLUME ||
        strcmp(current, cid) || (previous && strcmp(previous, saved)) ||
        info.partitions != 2 || !plan_layout(&info, &layout) ||
        !layout_devices(&layout, &logs.dev, &data.dev) || !empty_target(target))
        return false;

    int log_block = open_partition(&logs);
    int data_block = open_partition(&data);
    bool ok = log_block >= 0 && data_block >= 0 &&
              still_present(cid, previous, &logs) && still_present(cid, previous, &data);
    if (ok && published) {
        int volume = detached_volume(data_block, "ext4");
        int journal = volume >= 0 ? detached_volume(log_block, "ext4") : -1;
        unsigned flags = MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH;
        ok = journal >= 0 && writable_fd(volume, data.dev) && writable_fd(journal, logs.dev) &&
             still_present(cid, previous, &data) && still_present(cid, previous, &logs) &&
             card_folder(volume, DENEB_PRINT_JOB_SPOOL_NAME, data.dev, true) &&
             card_folder(volume, "deneb-logs", data.dev, true) && empty_target(target) &&
             !syscall(SYS_move_mount, volume, "", target, "", flags);
        if (ok) {
            int folder = openat(volume, "deneb-logs", SD_READ | O_DIRECTORY);
            ok = folder >= 0 && empty_folder(folder) && same_volume(volume) &&
                 !syscall(SYS_move_mount, journal, "", folder, "", flags);
            if (folder >= 0)
                close(folder);
            if (ok)
                *published = volume;
            else
                finish_mount(volume, DENEB_SD_UNKNOWN);
        } else if (volume >= 0)
            close(volume);
        if (journal >= 0)
            close(journal);
    }
    if (log_block >= 0)
        close(log_block);
    if (data_block >= 0)
        close(data_block);
    return ok;
}

#ifdef SD_INTERACTIVE
/* A null output requests a dry run that only checks the target, sysfs and device node. A replacement
 * must never be mounted, even privately, before its explicit acceptance.
 * The caller holds the exclusive maintenance lock for any actual mounts. */
static bool select_volume(const char *cid, const char *previous, int *published)
{
    int target = open(SD_DATA, SD_READ | O_DIRECTORY);
    if (target < 0)
        return false;
    int split = split_layout();
    if (split) {
        bool ok = split > 0 && select_split(target, cid, previous, published);
        close(target);
        return ok;
    }
    bool selected = false;
    partition_t part = {0};
    while (!selected && empty_target(target) && next_partition(cid, previous, &part)) {
        int block = open_partition(&part);
        if (block >= 0) {
            selected = !published;
            const char *types[] = {"ext4", "vfat"};
            for (size_t i = 0; !selected && i < sizeof(types) / sizeof(types[0]); i++) {
                if (!still_present(cid, previous, &part))
                    break;
                int volume = detached_volume(block, types[i]);
                if (volume < 0)
                    continue;
                if (writable_fd(volume, part.dev) && still_present(cid, previous, &part) &&
                    card_folder(volume, DENEB_PRINT_JOB_SPOOL_NAME, part.dev, false) &&
                    card_folder(volume, "deneb-logs", part.dev, false) &&
                    card_folder(volume, DENEB_PRINT_JOB_SPOOL_NAME, part.dev, true) &&
                    card_folder(volume, "deneb-logs", part.dev, true) &&
                    still_present(cid, previous, &part) && empty_target(target)) {
                    selected = !syscall(SYS_move_mount, volume, "", target, "",
                                        MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH);
                }
                if (selected)
                    *published = volume;
                else
                    close(volume);
                break;
            }
            close(block);
        }
        part = (partition_t){.after = part.number};
    }
    close(target);
    return selected;
}
#endif

/* Undo only the mount we attached while holding the maintenance lock.
 * Resolve the pinned mount reference, never a replacement at SD_DATA. */
static void finish_mount(int published, deneb_sd_state_t state)
{
    if (published < 0)
        return;
    if (state != DENEB_SD_READY) {
        char path[48];
        snprintf(path, sizeof(path), "/proc/self/fd/%d", published);
        (void)syscall(SYS_umount2, path, MNT_DETACH);
    }
    close(published);
}
#endif
