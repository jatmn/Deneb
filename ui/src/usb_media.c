/* SPDX-License-Identifier: MPL-2.0 */
/* Use the Linux statx layout. The target musl GNU extension has no
 * stx_mnt_id field in this toolchain. */
#undef _GNU_SOURCE
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "usb_media.h"

#if defined(BACKEND_COMM_STUB) && !defined(DENEB_USB_FIXTURE)
enum usb_status usb_media_status(void) { return USB_UNAVAILABLE; }
unsigned long long usb_media_id(int fd) { (void)fd; return 0; }
bool usb_media_try_current(unsigned long long *id) { *id = 0; return true; }
bool usb_media_root(unsigned long long expected, char *path, size_t size)
{
    (void)expected; (void)path; (void)size;
    return false;
}
bool usb_media_set(bool open_drive) { (void)open_drive; return false; }
#else
#include "print_job_file.h"
#include "usb_child.h"
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <signal.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <linux/fs.h>
#include <linux/mount.h>
#include <linux/stat.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define DEVICE "/dev/sda1"
#define READ_PREFIX "/tmp/deneb-usb-read-"
#define READ_TEMPLATE READ_PREFIX "XXXXXX"
#define FLAGS (MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC)
#define PARK_PREFIX "/tmp/deneb-usb-eject-"
#define PARK_TEMPLATE PARK_PREFIX "XXXXXX"

/* Only the fixed first partition on a USB disk. Never probe the internal
 * flash, the card, or a filesystem selected by a filename on the medium. */
static bool usb_partition(void)
{
    struct stat st;
    char path[PATH_MAX];
    if (lstat(DEVICE, &st) || !S_ISBLK(st.st_mode) || st.st_rdev != makedev(8, 1) ||
        !realpath("/sys/dev/block/8:1", path))
        return false;
    const char *disk = strstr(path, "/block/sda/sda1");
    if (!disk || strcmp(disk, "/block/sda/sda1"))
        return false;
    for (const char *bus = path; (bus = strstr(bus, "/usb")); ) {
        bus += 4;
        if (*bus >= '1' && *bus <= '9' && bus[strspn(bus, "0123456789")] == '/')
            return true;
    }
    return false;
}

static bool protected_mount(char *options)
{
    unsigned flags = 0;
    char *save;
    for (char *s = strtok_r(options, ",", &save); s; s = strtok_r(NULL, ",", &save)) {
        if (!strcmp(s, "ro")) flags |= MS_RDONLY;
        if (!strcmp(s, "nosuid")) flags |= MS_NOSUID;
        if (!strcmp(s, "nodev")) flags |= MS_NODEV;
        if (!strcmp(s, "noexec")) flags |= MS_NOEXEC;
    }
    return flags == FLAGS;
}

/* Retain the identity of our mount and of the disk it came from. The
 * source text in mountinfo can be a device path or an fd path. */
static pid_t outstanding;
static char pending_eject[sizeof(PARK_TEMPLATE)];
static pthread_mutex_t media_lock = PTHREAD_MUTEX_INITIALIZER;
static bool current(unsigned long long expected);

/* OpenWrt keeps /var/run in RAM. Save the detached mount's identity
 * before publishing it, so restarting the UI cannot strand the stick.
 * The ordinary mountinfo ID can be recycled, the unique ID cannot. */
#ifndef DENEB_USB_RECEIPT
#define DENEB_USB_RECEIPT "/var/run/deneb-preview-usb"
#endif
#ifndef STATX_MNT_ID_UNIQUE
#define STATX_MNT_ID_UNIQUE 0x00004000U
#endif
#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif
#ifndef AT_NO_AUTOMOUNT
#define AT_NO_AUTOMOUNT 0x800
#endif
struct identity {
    unsigned long long id, unique, sequence;
};

struct attachment {
    struct identity saved;
    char root[sizeof(READ_TEMPLATE)];
    char parked[sizeof(PARK_TEMPLATE)];
};

static unsigned long long mount_number(int fd, const char *path, unsigned mask)
{
    struct statx st = {0};
    int flags = fd == AT_FDCWD ? AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT : AT_EMPTY_PATH;
    return !syscall(SYS_statx, fd, path, flags, mask, &st) && (st.stx_mask & mask)
           ? st.stx_mnt_id : 0;
}

static bool remember(int volume, unsigned long long sequence)
{
    struct identity saved = {mount_number(volume, "", STATX_MNT_ID),
                             mount_number(volume, "", STATX_MNT_ID_UNIQUE), sequence};
    if (!saved.id || !saved.unique)
        return false;
    char tmp[] = DENEB_USB_RECEIPT ".XXXXXX";
    int fd = mkstemp(tmp);
    if (fd < 0)
        return false;
    bool ok = write(fd, &saved, sizeof(saved)) == sizeof(saved);
    if (close(fd) || !ok || rename(tmp, DENEB_USB_RECEIPT)) {
        unlink(tmp);
        return false;
    }
    return true;
}

static bool recognized(const char *id, const char *path, struct attachment *drive)
{
    int fd = openat(AT_FDCWD, DENEB_USB_RECEIPT, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return false;
    struct identity saved;
    struct stat st;
    bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
              !(st.st_mode & 077) && st.st_nlink == 1 && st.st_size == sizeof(saved) &&
              read(fd, &saved, sizeof(saved)) == sizeof(saved);
    close(fd);
    if (!ok || !saved.unique || mount_number(AT_FDCWD, path, STATX_MNT_ID_UNIQUE) != saved.unique)
        return false;
    char text[32];
    snprintf(text, sizeof(text), "%llu", saved.id);
    drive->saved = saved;
    return !strcmp(id, text);
}

static bool private_path(const char *path, const char *prefix)
{
    const char alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    size_t length = strlen(prefix);
    return !strncmp(path, prefix, length) && strlen(path) == length + 6 &&
           strspn(path + length, alphabet) == 6;
}

/* Reject a different mount at the destination or this partition mounted
 * elsewhere. A busy drive stays mounted until normal unmount succeeds. */
static enum usb_status inspect(FILE *file, struct attachment *drive)
{
    enum usb_status found = USB_CLOSED, result = USB_UNAVAILABLE;
    bool root = false, occupied = false;
    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;
    while ((length = getline(&line, &capacity, file)) >= 0) {
        if (!length || line[length - 1] != '\n' || memchr(line, '\0', length))
            goto done;
        char *save, *fields[6];
        for (int i = 0; i < 6; ++i) {
            fields[i] = strtok_r(i ? NULL : line, " ", &save);
            if (!fields[i])
                goto done;
        }
        bool disk = !strcmp(fields[2], "8:1");
        bool target = private_path(fields[4], READ_PREFIX);
        if (!strcmp(fields[4], DENEB_PRINT_JOB_USB_SCAN_DIR))
            occupied = true;
        if (!strcmp(fields[4], "/"))
            root = true;
        if (!disk && !target)
            continue;
        const char *separator = strstr(save, "- ");
        if (found != USB_CLOSED || !disk || (!target && !private_path(fields[4], PARK_PREFIX)) ||
            strcmp(fields[3], "/") ||
            !protected_mount(fields[5]) || !separator || strncmp(separator, "- vfat ", 7) ||
            !recognized(fields[0], fields[4], drive))
            goto done;
        if (target)
            memcpy(drive->root, fields[4], sizeof(drive->root));
        else
            memcpy(drive->parked, fields[4], sizeof(drive->parked));
        found = target ? USB_OPEN : USB_STALE;
    }
    if (root && feof(file) && !ferror(file) && (!occupied || found != USB_CLOSED))
        result = found;

done:
    free(line);
    return result;
}

static enum usb_status mounted_state(struct attachment *drive)
{
    struct attachment local;
    if (!drive)
        drive = &local;
    *drive = (struct attachment){0};
    FILE *file = fopen("/proc/self/mountinfo", "re");
    if (!file)
        return USB_UNAVAILABLE;
    enum usb_status found = inspect(file, drive);
    fclose(file);
    return found == USB_OPEN && !current(drive->saved.sequence) ? USB_STALE : found;
}

/* A timed-out unmount can finish in the kernel before the child exits.
 * Keep its receipt until a fresh mount table confirms the outcome. */
static enum usb_status operation_state(struct attachment *drive)
{
    if (!usb_child_finished(&outstanding))
        return USB_DRAINING;
    enum usb_status state = mounted_state(drive);
    if (pending_eject[0] && state == USB_CLOSED) {
        rmdir(pending_eject);
        unlink(DENEB_USB_RECEIPT);
        pending_eject[0] = '\0';
    }
    return state;
}

/* The UI may open the file browser while the settings worker is still
 * checking the mount. Never expose it before the final device check. */
enum usb_status usb_media_status(void)
{
    /* Only the settings worker waits for the lock. A simultaneous file
     * identity check must not leave its controls permanently disabled. */
    if (pthread_mutex_lock(&media_lock))
        return USB_UNAVAILABLE;
    enum usb_status status = operation_state(NULL);
    pthread_mutex_unlock(&media_lock);
    return status;
}

static bool try_id(int fd, unsigned long long *id)
{
    if (pthread_mutex_trylock(&media_lock))
        return false;
    struct attachment drive;
    *id = 0;
    if (!outstanding && mounted_state(&drive) == USB_OPEN &&
        (fd < 0 || mount_number(fd, "", STATX_MNT_ID_UNIQUE) == drive.saved.unique) &&
        mount_number(AT_FDCWD, drive.root, STATX_MNT_ID_UNIQUE) == drive.saved.unique)
        *id = drive.saved.unique;
    pthread_mutex_unlock(&media_lock);
    return true;
}

bool usb_media_try_current(unsigned long long *id)
{
    return try_id(-1, id);
}

unsigned long long usb_media_id(int fd)
{
    unsigned long long id;
    return try_id(fd, &id) ? id : 0;
}

/* Only the re-executed scanner resolves a path. It rechecks the actual
 * directory or file descriptor against this ID before reading. */
bool usb_media_root(unsigned long long expected, char *path, size_t size)
{
    struct attachment drive;
    if (!path || size < sizeof(drive.root) || mounted_state(&drive) != USB_OPEN ||
        drive.saved.unique != expected)
        return false;
    memcpy(path, drive.root, sizeof(drive.root));
    return true;
}

/* Creating the VFAT superblock can block on a bad stick. The child can
 * only prepare a detached filesystem. It can never publish a late mount. */
static bool create_filesystem(int fs, int block)
{
    if (!usb_child_finished(&outstanding))
        return false;
    char path[48];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", block);
    if (syscall(SYS_fsconfig, fs, FSCONFIG_SET_FLAG, "ro", NULL, 0) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "source", path, 0) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "utf8", "1", 0) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "umask", "077", 0))
        return false;
    pid_t pid = fork();
    if (!pid)
        _exit(syscall(SYS_fsconfig, fs, FSCONFIG_CMD_CREATE, NULL, NULL, 0) ? 1 : 0);
    return pid > 0 && usb_child_wait(pid, &outstanding, NULL);
}

/* Reopening the device node must give the same Linux disk sequence.
 * A hot swap can recycle the major/minor and the exact sysfs path. */
static int pin_partition(unsigned long long *sequence)
{
    int fd = open(DEVICE, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return -1;
    struct stat st;
    if (fstat(fd, &st) || !S_ISBLK(st.st_mode) || st.st_rdev != makedev(8, 1) ||
        ioctl(fd, BLKGETDISKSEQ, sequence) || !usb_partition()) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool current(unsigned long long expected)
{
    unsigned long long actual;
    int fd = pin_partition(&actual);
    if (fd < 0)
        return false;
    close(fd);
    return actual == expected;
}

static bool attach(int block, unsigned long long sequence)
{
    int fs = syscall(SYS_fsopen, "vfat", FSOPEN_CLOEXEC);
    if (fs < 0)
        return false;
    int volume = -1;
    if (create_filesystem(fs, block))
        volume = syscall(SYS_fsmount, fs, FSMOUNT_CLOEXEC, MOUNT_ATTR_RDONLY |
                         MOUNT_ATTR_NODEV | MOUNT_ATTR_NOEXEC | MOUNT_ATTR_NOSUID);
    close(fs);
    if (volume < 0)
        return false;
    bool ok = false;
    /* Never stack a mount on the shared automount path. Create a private
     * destination and publish through its descriptor, as for eject. */
    char path[] = READ_TEMPLATE;
    if (!mkdtemp(path)) {
        close(volume);
        return false;
    }
    int destination = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (destination >= 0 && current(sequence) && remember(volume, sequence)) {
        unsigned long long parent = mount_number(AT_FDCWD, "/tmp", STATX_MNT_ID_UNIQUE);
        if (!parent || mount_number(destination, "", STATX_MNT_ID_UNIQUE) != parent ||
            mounted_state(NULL) != USB_CLOSED ||
            syscall(SYS_move_mount, volume, "", destination, "",
                    MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH)) {
            unlink(DENEB_USB_RECEIPT);
        } else if (mounted_state(NULL) == USB_OPEN) {
            ok = true;
        } else {
            /* This mount has never been offered to the operator. Undo
             * just our own attachment, even if the target was replaced. */
            char pin[48];
            snprintf(pin, sizeof(pin), "/proc/self/fd/%d", volume);
            if (syscall(SYS_umount2, pin, MNT_DETACH))
                fprintf(stderr, "deneb-ui: USB rollback failed\n");
            else
                unlink(DENEB_USB_RECEIPT);
        }
    }
    if (destination >= 0)
        close(destination);
    if (!ok)
        rmdir(path);
    close(volume);
    return ok;
}

/* A normal umount by /proc/self/fd would see our own pin as a busy
 * reference. Move only that pinned mount, never the public pathname, to
 * a fresh private directory. Close the pin before testing for real users.
 * mountinfo and the receipt allow retry after EBUSY or a UI restart. */
static bool park_drive(struct attachment *drive)
{
    int volume = syscall(SYS_open_tree, AT_FDCWD, drive->root,
                         OPEN_TREE_CLOEXEC | AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT);
    if (volume < 0)
        return false;
    bool moved = false;
    memcpy(drive->parked, PARK_TEMPLATE, sizeof(drive->parked));
    if (mount_number(volume, "", STATX_MNT_ID_UNIQUE) == drive->saved.unique &&
        mkdtemp(drive->parked)) {
        int destination = open(drive->parked, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (destination >= 0) {
            moved = !syscall(SYS_move_mount, volume, "", destination, "",
                             MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH);
            close(destination);
        }
        if (!moved)
            rmdir(drive->parked);
        else
            rmdir(drive->root);
    }
    close(volume);
    return moved;
}

static bool change_mount(bool open_drive)
{
    struct attachment drive;
    enum usb_status before = operation_state(&drive);
    if (!open_drive) {
        if ((before != USB_OPEN && before != USB_STALE) ||
            (!drive.parked[0] && !park_drive(&drive)))
            return false;
        /* Normal unmount can wait on device I/O. Check the parked
         * mount's unique ID in the child immediately before unmount. */
        pid_t pid = fork();
        if (!pid)
            _exit(mount_number(AT_FDCWD, drive.parked, STATX_MNT_ID_UNIQUE) != drive.saved.unique ||
                  umount2(drive.parked, UMOUNT_NOFOLLOW) ? 1 : 0);
        if (pid < 0)
            return false;
        memcpy(pending_eject, drive.parked, sizeof(pending_eject));
        if (!usb_child_wait(pid, &outstanding, NULL))
            return false;
        return operation_state(NULL) == USB_CLOSED;
    }
    if (before != USB_CLOSED || !usb_partition())
        return false;
    unsigned long long sequence;
    int fd = pin_partition(&sequence);
    if (fd < 0)
        return false;
    bool ok = attach(fd, sequence);
    close(fd);
    return ok;
}

bool usb_media_set(bool open_drive)
{
    if (pthread_mutex_lock(&media_lock))
        return false;
    bool ok = change_mount(open_drive);
    pthread_mutex_unlock(&media_lock);
    return ok;
}
#endif
