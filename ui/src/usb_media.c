/* SPDX-License-Identifier: MPL-2.0 */
/* Use the Linux statx layout. The target musl GNU extension has no
 * stx_mnt_id field in this toolchain. */
#undef _GNU_SOURCE
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "usb_media.h"
#include "diagnostics_export.h"

#if defined(BACKEND_COMM_STUB) && !defined(DENEB_USB_FIXTURE)
int usb_identity_child(void) { return 1; }
usb_lookup_t usb_media_lookup(unsigned long long *drive) { *drive = 0; return USB_LOOKUP_READY; }
void usb_media_lookup_fresh(void) {}
void usb_media_lookup_end(void) {}
unsigned long long usb_media_id(int fd) { (void)fd; return 0; }
bool usb_media_on_mount(int fd) { (void)fd; return false; }
int usb_media_hidden(int fd) { (void)fd; return 0; }
unsigned long long usb_media_root(const char *drive, char *path, size_t size)
{
    (void)drive; (void)path; (void)size;
    return 0;
}
#ifndef DENEB_RAM_PREVIEW
int usb_media_export(const char *summary) { (void)summary; return DENEB_EXPORT_NO_USB; }
int usb_export_child(const char *summary) { (void)summary; return 1; }
#endif
int usb_media_import_root(void) { return USB_MEDIA_ABSENT; }
void usb_media_import_done(int root) { (void)root; }
bool usb_media_publish(const atomic_bool *cancel, usb_print_mount_t *receipt)
{
    (void)cancel;
    *receipt = (usb_print_mount_t){0};
    return true;
}
bool usb_media_print_current(const usb_print_mount_t *receipt, int fd)
{
    (void)receipt; (void)fd;
    return false;
}
int usb_publish_child(void) { return 1; }
void usb_media_unpublish(void) {}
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
#include <linux/msdos_fs.h>
#include <linux/stat.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define LAST_DISK 'p' /* major number 8 has 16 disks with 16 numbers each */
#define FIRST_PARTITION(letter) (((letter) - 'a') * 16 + 1)
static bool device_stat(char letter, struct stat *st)
{
    char device[16];
    snprintf(device, sizeof(device), "/dev/sd%c1", letter);
    return !lstat(device, st);
}

/* Only the first partition on a USB disk. Never probe the internal
 * flash, the card, or a filesystem selected by a filename on the medium. */
static bool usb_partition(char letter)
{
    struct stat st;
    char number[32], name[32], path[PATH_MAX];
    snprintf(number, sizeof(number), "/sys/dev/block/8:%d", FIRST_PARTITION(letter));
    snprintf(name, sizeof(name), "/block/sd%c/sd%c1", letter, letter);
    if (!device_stat(letter, &st) || !S_ISBLK(st.st_mode) ||
        st.st_rdev != makedev(8, FIRST_PARTITION(letter)) || !realpath(number, path))
        return false;
    const char *disk = strstr(path, name);
    if (!disk || strcmp(disk, name))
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

/* Only workers and helper children may walk sysfs. */
static unsigned long long read_sequence(char letter)
{
    char path[32];
    if (!usb_partition(letter))
        return 0;
    snprintf(path, sizeof(path), "/sys/block/sd%c/diskseq", letter);
    FILE *file = fopen(path, "re");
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

/* A drive that is pulled out keeps its letter while a list or a print still
 * holds it, so the next one can be sdb or later. Take the first one. */
static unsigned long long disk_sequence(void)
{
    unsigned long long sequence = 0;
    for (char letter = 'a'; letter <= LAST_DISK && !sequence; ++letter)
        sequence = read_sequence(letter);
    return sequence;
}

/* The letter of this very disk, or 0 when it is gone. Another drive that is
 * plugged in next to it can get an earlier letter and changes nothing. */
static char find_disk(unsigned long long sequence)
{
    for (char letter = 'a'; sequence && letter <= LAST_DISK; ++letter)
        if (read_sequence(letter) == sequence)
            return letter;
    return 0;
}

/* Reuse one helper across refresh ticks. It never opens the block device
 * or mounts a volume. Each request names the drive in use, which stays the
 * answer while it is there. Closing the UI's socket ends the request loop. */
int usb_identity_child(void)
{
    unsigned long long sequence;
    while (recv(STDIN_FILENO, &sequence, sizeof(sequence), 0) == sizeof(sequence)) {
        alarm(2);
        if (!find_disk(sequence))
            sequence = disk_sequence();
        alarm(0);
        if (send(STDIN_FILENO, &sequence, sizeof(sequence), MSG_NOSIGNAL) != sizeof(sequence))
            return 1;
    }
    return 0;
}

static int identity_fd = -1;
static pid_t identity_pid, retired_identity;
static bool late_reply;
/* When the current wait for a late helper began, or -1, and the last lookup. */
static long long late_since = -1, last_lookup;
/* When the newest request was sent, or -1 once its answer is unwanted. */
static long long asked_at = -1;
/* The drive in the last answer that was used. */
static unsigned long long known_drive;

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

static usb_lookup_t stop_identity(void)
{
    close(identity_fd);
    identity_fd = -1;
    late_reply = false;
    late_since = -1;
    usb_child_finished(&identity_pid);
    return USB_LOOKUP_FAILED;
}

static bool ask_identity(long long now)
{
    asked_at = now;
    return send(identity_fd, &known_drive, sizeof(known_drive), MSG_DONTWAIT | MSG_NOSIGNAL) ==
           sizeof(known_drive);
}

void usb_media_lookup_fresh(void)
{
    asked_at = -1;
}

void usb_media_lookup_end(void)
{
    usb_media_lookup_fresh();
    late_since = -1;
}

/* One reply (1), none yet (0) or a helper that has gone (-1). */
static int receive_identity(unsigned long long *sequence)
{
    ssize_t size = recv(identity_fd, sequence, sizeof(*sequence), MSG_DONTWAIT | MSG_TRUNC);
    if (size == sizeof(*sequence))
        return 1;
    return size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
}

/* A helper that is only slow keeps its socket, so a cold start can finish.
 * The limit covers one whole wait, however many requests it takes. */
static usb_lookup_t wait_identity(long long now)
{
    if (late_since < 0)
        late_since = now;
    if (now < 0 || now < late_since || now - late_since >= DENEB_USB_TIMEOUT_MS)
        return stop_identity();
    late_reply = true;
    return USB_LOOKUP_PENDING;
}

static usb_lookup_t found_identity(unsigned long long *drive, unsigned long long sequence)
{
    late_since = -1;
    *drive = known_drive = sequence;
    return USB_LOOKUP_READY;
}

usb_lookup_t usb_media_lookup(unsigned long long *drive)
{
    *drive = 0;
    usb_child_finished(&retired_identity);
    long long now = usb_milliseconds();
    /* A wait that no screen has polled for the whole limit was abandoned.
     * Do not charge it to this caller. */
    if (now < last_lookup || now - last_lookup >= DENEB_USB_TIMEOUT_MS)
        late_since = -1;
    last_lookup = now;
    unsigned long long sequence;
    if (late_reply) {
        int reply = receive_identity(&sequence);
        if (reply < 0)
            return stop_identity();
        if (!reply)
            return wait_identity(now);
        late_reply = false;
        /* A helper that is late on every reply would never finish if each
         * late answer were discarded. Take one whose request is recent and
         * was sent neither before a tap nor for a screen that has closed.
         * Discard any other and ask again on the same socket. */
        if (asked_at >= 0 && now >= asked_at && now - asked_at <= USB_LOOKUP_FRESH_MS)
            return found_identity(drive, sequence);
    }
    if (identity_fd < 0 || !ask_identity(now)) {
        /* No helper yet, or an idle one has gone: start another now. */
        if (identity_fd >= 0)
            stop_identity();
        /* A killed task may remain in kernel I/O. Reserve one spare slot
         * so a single such task cannot block detection of another stick. */
        if (!usb_child_finished(&identity_pid)) {
            if (retired_identity)
                return USB_LOOKUP_FAILED;
            retired_identity = identity_pid;
            identity_pid = 0;
        }
        if (!start_identity())
            return USB_LOOKUP_FAILED;
        if (!ask_identity(now))
            return stop_identity();
    }
    struct pollfd reply = {.fd = identity_fd, .events = POLLIN};
    if (poll(&reply, 1, 10) != 1)
        return wait_identity(now);
    if (receive_identity(&sequence) <= 0)
        return stop_identity();
    return found_identity(drive, sequence);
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
    return usb_media_on_mount(fd) && find_disk(scan_disk) ? scan_disk : 0;
}

int usb_media_hidden(int fd)
{
    __u32 attrs;
    if (ioctl(fd, FAT_IOCTL_GET_ATTRIBUTES, &attrs))
        return -1;
    return attrs & ATTR_HIDDEN ? 1 : 0;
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
        if (!strncmp(fields[2], "8:", 2) || !strcmp(fields[4], DENEB_PRINT_JOB_USB_SCAN_DIR))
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

static bool create_filesystem(int fs, int block, bool writable)
{
    char path[48];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", block);
    if ((!writable && syscall(SYS_fsconfig, fs, FSCONFIG_SET_FLAG, "ro", NULL, 0)) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "source", path, 0) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "utf8", "1", 0) ||
        syscall(SYS_fsconfig, fs, FSCONFIG_SET_STRING, "umask", "077", 0))
        return false;
    return !syscall(SYS_fsconfig, fs, FSCONFIG_CMD_CREATE, NULL, NULL, 0);
}

/* Reopening the device node must give the same Linux disk sequence.
 * A hot swap can recycle the major/minor and the exact sysfs path. */
static int pin_partition(unsigned long long expected)
{
    unsigned long long sequence;
    char device[16], letter = find_disk(expected);
    if (!letter)
        return -1;
    snprintf(device, sizeof(device), "/dev/sd%c1", letter);
    int fd = open(device, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return -1;
    struct stat st;
    if (fstat(fd, &st) || !S_ISBLK(st.st_mode) || st.st_rdev != makedev(8, FIRST_PARTITION(letter)) ||
        ioctl(fd, BLKGETDISKSEQ, &sequence) || sequence != expected || !usb_partition(letter)) {
        close(fd);
        return -1;
    }
    return fd;
}

/* Return a detached FAT mount of the expected disk, never executable.
 * Only a writable export omits the read-only flags. */
static int attach(unsigned long long expected, bool writable)
{
    if (scan_mount || !partition_free())
        return -1;
    int block = pin_partition(expected);
    if (block < 0)
        return -1;
    int volume = -1;
    int fs = syscall(SYS_fsopen, "vfat", FSOPEN_CLOEXEC);
    if (fs >= 0) {
        if (create_filesystem(fs, block, writable))
            volume = syscall(SYS_fsmount, fs, FSMOUNT_CLOEXEC, (writable ? 0 : MOUNT_ATTR_RDONLY) |
                             MOUNT_ATTR_NODEV | MOUNT_ATTR_NOEXEC | MOUNT_ATTR_NOSUID);
        close(fs);
    }
    close(block);
    if (volume < 0)
        return -1;
    unsigned long long mount = mount_number(volume);
    if (!mount || !find_disk(expected) || !partition_free()) {
        close(volume);
        return -1;
    }
    scan_disk = expected;
    scan_mount = mount;
    return volume;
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
    if (errno || *end)
        return 0;
    int volume = attach(expected, false);
    if (volume < 0)
        return 0;
    /* The final dot lets the directory open retain O_NOFOLLOW. */
    int n = snprintf(path, size, "/proc/self/fd/%d/.", volume);
    if (n < 0 || (size_t)n >= size) {
        close(volume);
        scan_mount = scan_disk = 0;
        return 0;
    }
    return scan_disk;
}

#ifndef DENEB_RAM_PREVIEW
/* The only writable mount. It holds one new file: flush the file, the
 * directory and the volume, then drop the last mount reference. */
static int usb_media_write(const char *summary)
{
    static const char begins[] = "{\"schema\":2,";
    size_t length = strlen(summary);
    if (length >= DENEB_DIAGNOSTICS_SUMMARY_SIZE || strncmp(summary, begins, sizeof(begins) - 1) ||
        summary[length - 1] != '\n')
        return DENEB_EXPORT_FAILED;
    /* Plain text only, as the formatter writes it. */
    for (size_t i = 0; i < length; ++i)
        if ((summary[i] < ' ' && summary[i] != '\n') || summary[i] > '~' || strchr("\\/<>&", summary[i]))
            return DENEB_EXPORT_FAILED;
    unsigned long long expected = disk_sequence();
    int volume = attach(expected, true);
    if (volume < 0)
        return DENEB_EXPORT_NO_USB;
    int dir = openat(volume, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int result = dir < 0 || usb_media_id(dir) != expected ? DENEB_EXPORT_FAILED :
        deneb_diagnostics_write_at(dir, summary, (int)length);
    if (result == DENEB_EXPORT_SAVED && (syscall(SYS_syncfs, dir) || usb_media_id(dir) != expected))
        result = DENEB_EXPORT_FAILED;
    if (dir >= 0)
        close(dir);
    close(volume);
    scan_mount = scan_disk = 0;
    return result;
}

/* Imports read through a private read-only mount that only this child
 * holds. Releasing the root and the mount descriptor unmounts it. */
static int import_volume = -1;

int usb_media_import_root(void)
{
    unsigned long long expected = disk_sequence();
    if (!expected)
        return USB_MEDIA_ABSENT;
    if (!partition_free())
        return USB_MEDIA_BUSY;
    int volume = attach(expected, false);
    if (volume < 0)
        return USB_MEDIA_ABSENT;
    int root = openat(volume, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (root < 0 || usb_media_id(root) != expected) {
        if (root >= 0)
            close(root);
        close(volume);
        scan_mount = scan_disk = 0;
        return USB_MEDIA_ABSENT;
    }
    import_volume = volume;
    return root;
}

void usb_media_import_done(int root)
{
    if (root >= 0)
        close(root);
    if (import_volume >= 0)
        close(import_volume);
    import_volume = -1;
    scan_mount = scan_disk = 0;
}

int usb_export_child(const char *summary)
{
    int result = usb_media_write(summary);
    return send(STDOUT_FILENO, &result, sizeof(result), MSG_NOSIGNAL | MSG_DONTWAIT) != sizeof(result);
}

/* A killed writer may stay in kernel I/O. Never start a second one. */
static pid_t export_pending, publish_pending;

int usb_media_export(const char *summary)
{
    char *const args[] = {"deneb-ui", "--usb-export", (char *)summary, NULL};
    int fd = usb_child_scan(args, &export_pending, NULL), result;
    if (fd < 0)
        return DENEB_EXPORT_FAILED;
    if (recv(fd, &result, sizeof(result), MSG_DONTWAIT | MSG_TRUNC) != sizeof(result) ||
        result < DENEB_EXPORT_SAVED || result > DENEB_EXPORT_FAILED)
        result = DENEB_EXPORT_FAILED;
    close(fd);
    return result;
}

static int publish_mount(void)
{
    /* No partition is an empty listing only when the previous mount is
     * gone. A disk that is present but cannot be verified is a failure. */
    bool present = false;
    struct stat st;
    for (char letter = 'a'; letter <= LAST_DISK; ++letter)
        present |= device_stat(letter, &st) || errno != ENOENT;
    if (!present)
        return partition_free() ? 0 : 1;
    int volume = attach(disk_sequence(), false);
    if (volume < 0)
        return 1;
    int rc = syscall(SYS_move_mount, volume, "", AT_FDCWD, DENEB_PRINT_JOB_USB_SCAN_DIR,
                     MOVE_MOUNT_F_EMPTY_PATH);
    close(volume);
    return rc != 0;
}

int usb_publish_child(void)
{
    if (publish_mount())
        return 1;
    usb_print_mount_t receipt = { scan_disk, scan_mount };
    return send(STDOUT_FILENO, &receipt, sizeof(receipt), MSG_NOSIGNAL | MSG_DONTWAIT) != sizeof(receipt);
}

bool usb_media_print_current(const usb_print_mount_t *receipt, int fd)
{
    return receipt->disk && receipt->mount && fd >= 0 &&
           mount_number(fd) == receipt->mount && find_disk(receipt->disk);
}

void usb_media_unpublish(void)
{
    umount2(DENEB_PRINT_JOB_USB_SCAN_DIR, MNT_DETACH | UMOUNT_NOFOLLOW);
}

/* Replace any earlier mount, so a fresh listing always names the drive
 * that is present now. Without one the empty mount point lists nothing. */
bool usb_media_publish(const atomic_bool *cancel, usb_print_mount_t *receipt)
{
    usb_media_unpublish();
    char *const args[] = {"deneb-ui", "--usb-publish", NULL};
    int fd = usb_child_scan(args, &publish_pending, cancel);
    if (fd < 0)
        return false;
    bool ok = recv(fd, receipt, sizeof(*receipt), MSG_TRUNC | MSG_DONTWAIT) == sizeof(*receipt);
    close(fd);
    return ok;
}
#endif
#endif
