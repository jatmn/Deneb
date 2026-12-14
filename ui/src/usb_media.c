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
bool usb_media_set(bool open_drive) { (void)open_drive; return false; }
#else
#include "print_job_file.h"
#include <dirent.h>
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
#define TARGET DENEB_PRINT_JOB_USB_SCAN_DIR
#define FLAGS (MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC)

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

static unsigned long long mount_number(int fd, unsigned mask)
{
    struct statx st = {0};
    const char *path = fd == AT_FDCWD ? TARGET : "";
    int flags = fd == AT_FDCWD ? AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT : AT_EMPTY_PATH;
    return !syscall(SYS_statx, fd, path, flags, mask, &st) && (st.stx_mask & mask)
           ? st.stx_mnt_id : 0;
}

static bool remember(int volume, unsigned long long sequence)
{
    struct identity saved = {mount_number(volume, STATX_MNT_ID),
                             mount_number(volume, STATX_MNT_ID_UNIQUE), sequence};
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

static bool recognized(const char *id, unsigned long long *sequence)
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
    if (!ok || !saved.unique || mount_number(AT_FDCWD, STATX_MNT_ID_UNIQUE) != saved.unique)
        return false;
    char text[32];
    snprintf(text, sizeof(text), "%llu", saved.id);
    *sequence = saved.sequence;
    return !strcmp(id, text);
}

/* Reject a different mount at the destination or this partition mounted
 * elsewhere. A busy drive stays mounted until normal unmount succeeds. */
static enum usb_status inspect(FILE *file, unsigned long long *sequence)
{
    enum usb_status found = USB_CLOSED;
    bool root = false;
    char line[4096];
    while (fgets(line, sizeof(line), file)) {
        if (!strchr(line, '\n'))
            return USB_UNAVAILABLE;
        char *save, *fields[6];
        for (int i = 0; i < 6; ++i) {
            fields[i] = strtok_r(i ? NULL : line, " ", &save);
            if (!fields[i])
                return USB_UNAVAILABLE;
        }
        bool disk = !strcmp(fields[2], "8:1");
        bool target = !strcmp(fields[4], TARGET);
        if (!strcmp(fields[4], "/"))
            root = true;
        if (!disk && !target)
            continue;
        const char *separator = strstr(save, "- ");
        if (found != USB_CLOSED || !disk || !target || strcmp(fields[3], "/") ||
            !protected_mount(fields[5]) || !separator || strncmp(separator, "- vfat ", 7) ||
            !recognized(fields[0], sequence))
            return USB_UNAVAILABLE;
        found = USB_OPEN;
    }
    return !root || ferror(file) ? USB_UNAVAILABLE : found;
}

static enum usb_status mounted_state(void)
{
    FILE *file = fopen("/proc/self/mountinfo", "re");
    if (!file)
        return USB_UNAVAILABLE;
    unsigned long long disk_sequence = 0;
    enum usb_status found = inspect(file, &disk_sequence);
    fclose(file);
    return found == USB_OPEN && !current(disk_sequence) ? USB_STALE : found;
}

/* The UI may open the file browser while the settings worker is still
 * checking the mount. Never expose it before the final device check. */
enum usb_status usb_media_status(void)
{
    if (pthread_mutex_trylock(&media_lock))
        return USB_UNAVAILABLE;
    enum usb_status status = mounted_state();
    pthread_mutex_unlock(&media_lock);
    return status;
}

static bool empty_target(void)
{
    struct stat st;
    if (lstat("/mnt", &st) || !S_ISDIR(st.st_mode) || st.st_uid || (st.st_mode & 0022))
        return false;
    if (mkdir(TARGET, 0700) && errno != EEXIST)
        return false;
    if (lstat(TARGET, &st) || !S_ISDIR(st.st_mode) || st.st_uid || (st.st_mode & 0022))
        return false;
    DIR *dir = opendir(TARGET);
    if (!dir)
        return false;
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(dir)))
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
            break;
    bool empty = !entry && !errno;
    closedir(dir);
    return empty;
}

/* Creating the VFAT superblock can block on a bad stick. The child can
 * only prepare a detached filesystem. It can never publish a late mount. */
#ifndef DENEB_USB_TIMEOUT_MS
#define DENEB_USB_TIMEOUT_MS 4000
#endif
static pid_t outstanding;

static long long milliseconds(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return -1;
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static bool create_filesystem(int fs, int block)
{
    if (outstanding) {
        pid_t child = waitpid(outstanding, NULL, WNOHANG);
        if (child != outstanding && !(child < 0 && errno == ECHILD))
            return false;
        outstanding = 0;
    }
    char path[48];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", block);
    if (syscall(SYS_fsconfig, fs, FSCONFIG_SET_FLAG, "ro", NULL, 0) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "source", path, 0) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "utf8", "1", 0) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "umask", "077", 0))
        return false;
    long long start = milliseconds();
    if (start < 0)
        return false;
    pid_t pid = fork();
    if (!pid)
        _exit(syscall(SYS_fsconfig, fs, FSCONFIG_CMD_CREATE, NULL, NULL, 0) ? 1 : 0);
    if (pid < 0)
        return false;
    for (;;) {
        int status;
        pid_t reaped = waitpid(pid, &status, WNOHANG);
        if (reaped == pid)
            return WIFEXITED(status) && !WEXITSTATUS(status);
        if (reaped < 0 && errno != EINTR)
            return false;
        long long now = milliseconds();
        if (now < start || now - start >= DENEB_USB_TIMEOUT_MS)
            break;
        usleep(10000);
    }
    kill(pid, SIGKILL);
    for (int i = 0; i < 10; ++i) {
        if (waitpid(pid, NULL, WNOHANG) == pid)
            return false;
        usleep(5000);
    }
    outstanding = pid;
    return false;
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
    if (current(sequence) && mounted_state() == USB_CLOSED && empty_target() &&
        remember(volume, sequence)) {
        if (syscall(SYS_move_mount, volume, "", AT_FDCWD, TARGET, MOVE_MOUNT_F_EMPTY_PATH)) {
            unlink(DENEB_USB_RECEIPT);
        } else if (mounted_state() == USB_OPEN) {
            ok = true;
        } else {
            /* This mount has never been offered to the operator. Undo
             * just our own attachment, even if the target was replaced. */
            char path[48];
            snprintf(path, sizeof(path), "/proc/self/fd/%d", volume);
            if (syscall(SYS_umount2, path, MNT_DETACH))
                fprintf(stderr, "deneb-ui: USB rollback failed\n");
            else
                unlink(DENEB_USB_RECEIPT);
        }
    }
    close(volume);
    return ok;
}

static bool change_mount(bool open_drive)
{
    enum usb_status before = mounted_state();
    if (!open_drive) {
        if ((before != USB_OPEN && before != USB_STALE) || umount2(TARGET, UMOUNT_NOFOLLOW))
            return false;
        unlink(DENEB_USB_RECEIPT);
        return mounted_state() == USB_CLOSED;
    }
    if (before != USB_CLOSED || !usb_partition() || !empty_target())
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
