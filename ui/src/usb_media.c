/* SPDX-License-Identifier: MPL-2.0 */
/* Use the Linux statx layout. The target musl GNU extension has no
 * stx_mnt_id field in this toolchain. */
#undef _GNU_SOURCE
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "usb_media.h"

#if defined(BACKEND_COMM_STUB) && !defined(DENEB_USB_FIXTURE)
int usb_identity_child(void) { return 1; }
bool usb_media_lookup(unsigned long long *drive) { *drive = 0; return true; }
unsigned long long usb_media_id(int fd) { (void)fd; return 0; }
bool usb_media_on_mount(int fd) { (void)fd; return false; }
unsigned long long usb_media_root(const char *drive, char *path, size_t size)
{
    (void)drive; (void)path; (void)size;
    return 0;
}
#else
#include "print_job_file.h"
#include "usb_child.h"
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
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
#ifndef STATX_MNT_ID_UNIQUE
#define STATX_MNT_ID_UNIQUE 0x00004000U
#endif
#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif

/* Only the identity worker and scan child may walk sysfs. */
static unsigned long long disk_sequence(void)
{
    if (!usb_partition())
        return 0;
    FILE *file = fopen("/sys/block/sda/diskseq", "re");
    if (!file)
        return 0;
    char line[32], *end;
    unsigned long long sequence = 0;
    if (fgets(line, sizeof(line), file) && line[0] >= '1' && line[0] <= '9') {
        errno = 0;
        sequence = strtoull(line, &end, 10);
        if (errno || strcmp(end, "\n") || fgetc(file) != EOF || ferror(file))
            sequence = 0;
    }
    fclose(file);
    return sequence;
}

/* Reuse one helper across refresh ticks. It never opens the block device
 * or mounts a volume. Closing the UI's socket ends its request loop. */
int usb_identity_child(void)
{
    char request;
    while (recv(STDIN_FILENO, &request, 1, 0) == 1) {
        alarm(2);
        unsigned long long sequence = disk_sequence();
        alarm(0);
        if (send(STDIN_FILENO, &sequence, sizeof(sequence), MSG_NOSIGNAL) != sizeof(sequence))
            return 1;
    }
    return 0;
}

static int identity_fd = -1;
static pid_t identity_pid, retired_identity;
static bool late_reply;

static bool start_identity(void)
{
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair))
        return false;
    char *const args[] = {"deneb-ui", "--usb-identity", NULL};
    char *const env[] = {NULL};
    posix_spawn_file_actions_t actions;
    pid_t pid;
    bool ok = false;
    if (!posix_spawn_file_actions_init(&actions)) {
        ok = !posix_spawn_file_actions_adddup2(&actions, pair[1], STDIN_FILENO) &&
            !posix_spawn(&pid, "/proc/self/exe", &actions, NULL, args, env);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(pair[1]);
    if (!ok) {
        close(pair[0]);
        return false;
    }
    identity_pid = pid;
    identity_fd = pair[0];
    return true;
}

static void stop_identity(void)
{
    close(identity_fd);
    identity_fd = -1;
    late_reply = false;
    usb_child_finished(&identity_pid);
}

static bool receive_identity(unsigned long long *sequence)
{
    return recv(identity_fd, sequence, sizeof(*sequence), MSG_DONTWAIT | MSG_TRUNC) == sizeof(*sequence);
}

bool usb_media_lookup(unsigned long long *drive)
{
    *drive = 0;
    usb_child_finished(&retired_identity);
    unsigned long long sequence;
    /* Never reuse a previous tick's answer. If it hasn't arrived by the
     * next request, abandon the socket and supervise a replacement. */
    if (late_reply) {
        late_reply = false;
        if (!receive_identity(&sequence))
            stop_identity();
    }
    if (identity_fd < 0) {
        /* A killed task may remain in kernel I/O. Reserve one spare slot
         * so a single such task cannot block detection of another stick. */
        if (!usb_child_finished(&identity_pid)) {
            if (retired_identity)
                return false;
            retired_identity = identity_pid;
            identity_pid = 0;
        }
        if (!start_identity())
            return false;
    }
    if (send(identity_fd, "?", 1, MSG_DONTWAIT | MSG_NOSIGNAL) != 1) {
        stop_identity();
        return false;
    }
    struct pollfd reply = {.fd = identity_fd, .events = POLLIN};
    if (poll(&reply, 1, 10) != 1) {
        late_reply = true;
        return false;
    }
    if (!receive_identity(&sequence)) {
        stop_identity();
        return false;
    }
    *drive = sequence;
    return true;
}

static unsigned long long mount_number(int fd)
{
    struct statx st = {0};
    if (syscall(SYS_statx, fd, "", AT_EMPTY_PATH, STATX_MNT_ID_UNIQUE, &st) ||
        !(st.stx_mask & STATX_MNT_ID_UNIQUE))
        return 0;
    return st.stx_mnt_id;
}

/* Only the re-executed child has these values. Its directory and file
 * descriptors must belong to the detached mount it just created. */
static unsigned long long scan_mount, scan_disk;

bool usb_media_on_mount(int fd)
{
    return fd >= 0 && scan_mount && mount_number(fd) == scan_mount;
}

unsigned long long usb_media_id(int fd)
{
    return usb_media_on_mount(fd) && disk_sequence() == scan_disk ? scan_disk : 0;
}

static bool partition_free(void)
{
    FILE *file = fopen("/proc/self/mountinfo", "re");
    if (!file)
        return false;
    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;
    bool root = false;
    while ((length = getline(&line, &capacity, file)) >= 0) {
        if (!length || line[length - 1] != '\n' || memchr(line, '\0', length))
            break;
        char *save, *fields[6];
        for (int i = 0; i < 6; ++i) {
            fields[i] = strtok_r(i ? NULL : line, " ", &save);
            if (!fields[i])
                goto done;
        }
        if (!strcmp(fields[2], "8:1") || !strcmp(fields[4], DENEB_PRINT_JOB_USB_SCAN_DIR))
            break;
        if (!strcmp(fields[4], "/"))
            root = true;
    }
done:
    free(line);
    bool ok = length < 0 && root && feof(file) && !ferror(file);
    fclose(file);
    return ok;
}

static bool create_filesystem(int fs, int block)
{
    char path[48];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", block);
    if (syscall(SYS_fsconfig, fs, FSCONFIG_SET_FLAG, "ro", NULL, 0) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "source", path, 0) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "utf8", "1", 0) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "umask", "077", 0))
        return false;
    return !syscall(SYS_fsconfig, fs, FSCONFIG_CMD_CREATE, NULL, NULL, 0);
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

/* One child scans a directory or reviews one file. Keep the mount detached
 * throughout. Exiting the child drops its last reference, including on
 * cancellation, timeout or unplug. No mount is published to the system. */
unsigned long long usb_media_root(const char *drive, char *path, size_t size)
{
    if (!drive || *drive < '1' || *drive > '9' || scan_mount || !path || !size)
        return 0;
    char *end;
    errno = 0;
    unsigned long long expected = strtoull(drive, &end, 10);
    if (errno || *end || !expected ||
        disk_sequence() != expected || !partition_free())
        return 0;
    unsigned long long sequence;
    int block = pin_partition(&sequence);
    if (block < 0)
        return 0;
    int volume = -1;
    if (sequence == expected) {
        int fs = syscall(SYS_fsopen, "vfat", FSOPEN_CLOEXEC);
        if (fs >= 0) {
            if (create_filesystem(fs, block))
                volume = syscall(SYS_fsmount, fs, FSMOUNT_CLOEXEC, MOUNT_ATTR_RDONLY |
                                 MOUNT_ATTR_NODEV | MOUNT_ATTR_NOEXEC | MOUNT_ATTR_NOSUID);
            close(fs);
        }
    }
    close(block);
    if (volume < 0)
        return 0;
    unsigned long long mount = mount_number(volume);
    /* The final dot lets the directory open retain O_NOFOLLOW. */
    int n = snprintf(path, size, "/proc/self/fd/%d/.", volume);
    if (!mount || n < 0 || (size_t)n >= size || disk_sequence() != expected || !partition_free()) {
        close(volume);
        return 0;
    }
    scan_disk = sequence;
    scan_mount = mount;
    return scan_disk;
}
#endif
