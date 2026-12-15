/* SPDX-License-Identifier: MPL-2.0 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <sys/sysmacros.h>
#include <string.h>
#include <errno.h>
#include <linux/fs.h>
#include <linux/mount.h>
#include <linux/stat.h>
#include <sys/syscall.h>
#include <sys/ioctl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <unistd.h>

static pid_t held_pid, second_pid;
static pid_t mock_waitpid(pid_t pid, int *status, int options)
{
    if (pid > 0 && (pid == held_pid || pid == second_pid) && options == WNOHANG)
        return 0;
    return waitpid(pid, status, options);
}
#define waitpid mock_waitpid
#include "../src/usb_child.h"
#undef waitpid

#ifndef STATX_MNT_ID_UNIQUE
#define STATX_MNT_ID_UNIQUE 0x00004000U
#endif

#define ROOT "1 0 0:1 / / rw - rootfs rootfs rw\n"
#define MOUNTED ROOT "2 1 8:1 / /mnt/sda1 ro,nodev,noexec,nosuid - vfat /proc/self/fd/7 ro\n"

static const char *sys_path = "/sys/devices/platform/usb1/1-1/host0/target0/block/sda/sda1";
static const char *mount_table = ROOT;
static const char *sequence_text = "100\n";
static bool identity_fixture;
static unsigned long long sequence = 100;
static int partition_fd = -1, source_fd = -1;
static int usb_file, partition_file, alternate_mount = -1;
static bool same_object(int fd, int reference)
{
    struct stat expected, actual;
    assert(!fstat(reference, &expected));
    return !fstat(fd, &actual) && actual.st_dev == expected.st_dev &&
           actual.st_ino == expected.st_ino;
}

static bool on_usb(int fd)
{
    return fd != alternate_mount && same_object(fd, usb_file);
}

static unsigned sequence_reads;
static FILE *mock_info(const char *path, const char *mode)
{
    assert(!strcmp(mode, "re"));
    const char *data = sequence_text;
    if (!strcmp(path, "/proc/self/mountinfo"))
        data = mount_table;
    else {
        assert(!strcmp(path, "/sys/block/sda/diskseq"));
        ++sequence_reads;
        if (identity_fixture) {
            if (!access("absent", F_OK))
                return NULL;
            if (!access("replacement", F_OK))
                data = "101\n";
            if (!access("stall", F_OK))
                assert(!raise(SIGSTOP));
        }
    }
    return data ? fmemopen((void *)data, strlen(data), "r") : NULL;
}
static char *mock_path(const char *path, char *out)
{
    assert(!strcmp(path, "/sys/dev/block/8:1"));
    assert(snprintf(out, PATH_MAX, "%s", sys_path) < PATH_MAX);
    return out;
}
static int mock_stat(const char *path, struct stat *st)
{
    assert(!strcmp(path, "/dev/sda1"));
    *st = (struct stat){.st_mode=S_IFBLK, .st_rdev=makedev(8, 1)};
    return 0;
}
static int source_set, readonly;
static bool utf8_set, mask_set, swap_disk, fail_create;
/* Export and print-mount fixtures. */
static bool writable, publishing, swap_at_sync, fail_move;
static int volume_fd = -1;
static unsigned syncs, moves, detaches;
static int mock_umount2(const char *target, int flags)
{
    assert(!strcmp(target, "/mnt/sda1") && flags == (MNT_DETACH | UMOUNT_NOFOLLOW));
    ++detaches;
    return 0;
}
static int mock_open(const char *path, int flags)
{
    assert(!strcmp(path, "/dev/sda1"));
    assert(flags == (O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW));
    return partition_fd = fcntl(partition_file, F_DUPFD_CLOEXEC, 0);
}
static int substitute_fd = -1;
static int mock_fstat(int fd, struct stat *st)
{
    assert(fd >= 0);
    if (!same_object(fd, partition_file))
        return fstat(fd, st);
    int rc = mock_stat("/dev/sda1", st);
    /* Reuse the validated descriptor number before BLKGETDISKSEQ. */
    if (substitute_fd >= 0) {
        assert(dup2(substitute_fd, fd) == fd);
        substitute_fd = -1;
    }
    return rc;
}
static unsigned long long unique_id = 101;
static int mock_ioctl(int fd, unsigned long request, unsigned long long *out)
{
    assert(request == BLKGETDISKSEQ);
    if (fd != partition_fd || !same_object(fd, partition_file)) {
        errno = ENOTTY;
        return -1;
    }
    *out = sequence;
    return 0;
}
static long mock_syscall(long call, ...)
{
    va_list args;
    va_start(args, call);
    int rc = 0;
    if (call == SYS_fsopen) {
        assert(!strcmp(va_arg(args, const char *), "vfat"));
        assert(va_arg(args, int) == FSOPEN_CLOEXEC);
        source_set = readonly = 0;
        utf8_set = mask_set = false;
        source_fd = partition_fd;
        assert(source_fd >= 0 && fcntl(source_fd, F_GETFD) >= 0);
        rc = open("/dev/null", O_RDONLY);
    } else if (call == SYS_fsconfig) {
        assert(va_arg(args, int) >= 0);
        int op = va_arg(args, int);
        if (op == FSCONFIG_CMD_CREATE) {
            assert(source_set && readonly == !writable && utf8_set && mask_set);
            if (fail_create)
                rc = -1;
        } else {
            const char *key = va_arg(args, const char *);
            if (op == FSCONFIG_SET_FLAG) {
                assert(!readonly && !strcmp(key, "ro"));
                readonly = 1;
            } else if (!strcmp(key, "source")) {
                assert(op == FSCONFIG_SET_STRING && !source_set);
                char expected[48];
                snprintf(expected, sizeof(expected), "/proc/self/fd/%d", source_fd);
                assert(!strcmp(va_arg(args, const char *), expected));
                source_set = 1;
            } else if (!strcmp(key, "utf8")) {
                assert(op == FSCONFIG_SET_STRING && !utf8_set);
                assert(!strcmp(va_arg(args, const char *), "1"));
                utf8_set = true;
            } else {
                assert(op == FSCONFIG_SET_STRING && !strcmp(key, "umask") && !mask_set);
                assert(!strcmp(va_arg(args, const char *), "077"));
                mask_set = true;
            }
        }
    } else if (call == SYS_fsmount) {
        assert(source_set && readonly == !writable && utf8_set && mask_set &&
               fcntl(source_fd, F_GETFD) >= 0);
        assert(va_arg(args, int) >= 0 && va_arg(args, int) == FSMOUNT_CLOEXEC);
        /* Never executable, set-ID or device files. Only the export writes. */
        assert(va_arg(args, int) == ((writable ? 0 : MOUNT_ATTR_RDONLY) | MOUNT_ATTR_NODEV |
                                     MOUNT_ATTR_NOSUID | MOUNT_ATTR_NOEXEC));
        if (swap_disk)
            sequence_text = "101\n";
        rc = volume_fd = fcntl(usb_file, F_DUPFD_CLOEXEC, 0);
    } else if (call == SYS_statx) {
        int fd = va_arg(args, int);
        assert(!*va_arg(args, const char *));
        assert(va_arg(args, int) == AT_EMPTY_PATH);
        assert(va_arg(args, unsigned) == STATX_MNT_ID_UNIQUE);
        *va_arg(args, struct statx *) = (struct statx){.stx_mask=STATX_MNT_ID_UNIQUE,
            .stx_mnt_id=on_usb(fd) ? unique_id : 999};
    } else if (call == SYS_syncfs) {
        /* Only the export flushes, through its directory on the live mount. */
        int fd = va_arg(args, int);
        assert(writable && on_usb(fd) && fcntl(volume_fd, F_GETFD) >= 0);
        ++syncs;
        if (swap_at_sync)
            sequence_text = "101\n";
    } else if (call == SYS_move_mount) {
        int fd = va_arg(args, int);
        assert(publishing && readonly && fd == volume_fd && on_usb(fd));
        assert(!*va_arg(args, const char *) && va_arg(args, int) == AT_FDCWD);
        assert(!strcmp(va_arg(args, const char *), "/mnt/sda1"));
        assert(va_arg(args, unsigned) == MOVE_MOUNT_F_EMPTY_PATH);
        ++moves;
        rc = fail_move ? -1 : 0;
    } else {
        assert(0 && "A scanner never attaches, flushes or unmounts a filesystem");
    }
    va_end(args);
    return rc;
}

#define DENEB_USB_FIXTURE
#define fopen mock_info
#define realpath mock_path
#define lstat mock_stat
#define open mock_open
#define fstat mock_fstat
#define ioctl mock_ioctl
#define syscall mock_syscall
#define umount2 mock_umount2
#include "../src/usb_media.c"
#undef open

static void expect_identity(unsigned long long expected)
{
    unsigned long long current;
    long long until = usb_milliseconds() + 5000;
    while (!usb_media_lookup(&current)) {
        assert(!current && usb_milliseconds() < until);
        usleep(10000);
    }
    assert(current == expected);
}

static pid_t pause_lookup(void)
{
    assert(!close(open("stall", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    unsigned long long current = 100;
    assert(!usb_media_lookup(&current) && !current && late_reply && identity_pid > 0);
    long long until = usb_milliseconds() + 5000;
    int status;
    pid_t pid;
    while (!(pid = waitpid(identity_pid, &status, WNOHANG | WUNTRACED))) {
        assert(usb_milliseconds() < until);
        usleep(1000);
    }
    assert(pid == identity_pid && WIFSTOPPED(status));
    assert(!unlink("stall"));
    return pid;
}

static void check_identity_timeout(void)
{
    alarm(30);
    char dir[] = "./identity-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    expect_identity(100);

    /* Release a stale answer after replacement. The next lookup must
     * discard that packet and ask for a fresh sequence on the same socket. */
    pid_t pid = pause_lookup();
    assert(!close(open("replacement", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    assert(!kill(pid, SIGCONT));
    struct pollfd reply = {.fd = identity_fd, .events = POLLIN};
    assert(poll(&reply, 1, 5000) == 1 && (reply.revents & POLLIN));
    expect_identity(101);
    assert(identity_pid == pid);

    /* A second stall never resumes. Keep its PID pending to model a
     * killed task in kernel I/O while the new helper detects a new disk. */
    held_pid = pause_lookup();
    assert(!unlink("replacement"));
    expect_identity(100);
    assert(identity_pid != held_pid && retired_identity == held_pid);
    siginfo_t info = {0};
    assert(!waitid(P_PID, held_pid, &info, WEXITED | WNOWAIT));
    assert(info.si_code == CLD_KILLED && info.si_status == SIGKILL);
    /* With both slots occupied, never spawn a third helper. Freeing
     * either slot must allow a new lookup while the other stays held. */
    second_pid = pause_lookup();
    unsigned long long current = 100;
    assert(!usb_media_lookup(&current) && !current && identity_fd < 0);
    assert(identity_pid == second_pid && retired_identity == held_pid);
    assert(!waitid(P_PID, second_pid, &info, WEXITED | WNOWAIT));
    assert(info.si_code == CLD_KILLED && info.si_status == SIGKILL);
    held_pid = 0;
    expect_identity(100);
    assert(retired_identity == second_pid && identity_pid != second_pid);
    second_pid = 0;
    assert(!close(open("absent", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    expect_identity(0);
    assert(!retired_identity && !unlink("absent"));
    assert(!close(identity_fd));
    int status;
    assert(waitpid(identity_pid, &status, 0) == identity_pid);
    assert(WIFEXITED(status) && !WEXITSTATUS(status));
    assert(!chdir("..") && !rmdir(dir));
    alarm(0);
}

static unsigned open_fds(void)
{
    DIR *dir = opendir("/proc/self/fd");
    assert(dir);
    unsigned count = 0;
    while (readdir(dir))
        ++count;
    assert(!closedir(dir));
    return count;
}

/* Each export or publish runs in a fresh child with the drive present. */
static void fresh_child(const char *table)
{
    scan_mount = scan_disk = 0;
    mount_table = table;
    sequence_text = "100\n";
    sequence = 100;
    volume_fd = -1;
    syncs = moves = 0;
    swap_disk = swap_at_sync = fail_create = fail_move = false;
}

/* The child kept no descriptor for the volume, so nothing holds it mounted. */
static void expect_released(void)
{
    errno = 0;
    assert(volume_fd >= 0 && fcntl(volume_fd, F_GETFD) == -1 && errno == EBADF);
}

static const char summary[] = "{\"schema\":1,\"connected\":0}\n";

static void expect_summary(const char *name)
{
    char text[sizeof(summary) + 1];
    int fd = open(name, O_RDONLY | O_NOFOLLOW);
    assert(fd >= 0 && read(fd, text, sizeof(text)) == sizeof(summary) - 1 && !close(fd));
    assert(!memcmp(text, summary, sizeof(summary) - 1) && !unlink(name));
}

static void check_export(void)
{
    char dir[] = "./export-XXXXXX", name[64];
    assert(mkdtemp(dir));
    snprintf(name, sizeof(name), "%s/" DENEB_DIAGNOSTICS_FILENAME, dir);
    alternate_mount = -1;
    usb_file = open(dir, O_RDONLY | O_DIRECTORY);
    assert(usb_file >= 0);
    writable = true;
    unsigned fds = open_fds();

    /* Writable, flushed while mounted, unmounted before the result. */
    fresh_child(ROOT);
    assert(usb_media_write(summary) == DENEB_EXPORT_SAVED);
    expect_released();
    assert(syncs == 1 && !scan_mount && open_fds() == fds);
    expect_summary(name);

    /* Never replace a file. The failed export still unmounts. */
    assert(!close(open(name, O_CREAT | O_EXCL | O_WRONLY, 0600)));
    fresh_child(ROOT);
    assert(usb_media_write(summary) == DENEB_EXPORT_EXISTS);
    expect_released();
    assert(!syncs && !scan_mount && open_fds() == fds && !unlink(name));

    /* A drive replaced during the flush is a failure, never a success. */
    fresh_child(ROOT);
    swap_at_sync = true;
    assert(usb_media_write(summary) == DENEB_EXPORT_FAILED);
    expect_released();
    assert(syncs == 1 && !scan_mount && open_fds() == fds && !unlink(name));

    /* Replaced while mounting, not FAT, absent or already mounted: no
     * file is created and nothing stays mounted. */
    for (int i = 0; i < 4; ++i) {
        fresh_child(i == 3 ? MOUNTED : ROOT);
        swap_disk = i == 0;
        fail_create = i == 1;
        if (i == 2)
            sequence_text = NULL;
        assert(usb_media_write(summary) == DENEB_EXPORT_NO_USB);
        assert(i ? volume_fd == -1 : (expect_released(), true));
        assert(!syncs && !scan_mount && open_fds() == fds && access(name, F_OK) && errno == ENOENT);
    }

    /* Only the redacted summary shape is written. It is never mounted. */
    char long_summary[DENEB_DIAGNOSTICS_SUMMARY_SIZE + 1];
    memset(long_summary, 'a', sizeof(long_summary) - 2);
    long_summary[sizeof(long_summary) - 2] = '\n';
    long_summary[sizeof(long_summary) - 1] = '\0';
    const char *bad[] = {"", "{}", "{\"ip\":\"192.0.2.1\"}\n", "/x\n", long_summary};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i) {
        fresh_child(ROOT);
        assert(usb_media_write(bad[i]) == DENEB_EXPORT_FAILED && volume_fd == -1);
    }

    /* The UI side reports only what the exited child sent. */
    assert(!chdir(dir));
    assert(usb_media_export(summary) == DENEB_EXPORT_SAVED && !export_pending);
    expect_summary(DENEB_DIAGNOSTICS_FILENAME);
    assert(!close(open(DENEB_DIAGNOSTICS_FILENAME, O_CREAT | O_EXCL | O_WRONLY, 0600)));
    assert(usb_media_export(summary) == DENEB_EXPORT_EXISTS && !export_pending);
    assert(!unlink(DENEB_DIAGNOSTICS_FILENAME));
    assert(usb_media_export("{}") == DENEB_EXPORT_FAILED && !export_pending);
    assert(!chdir("..") && !close(usb_file) && !rmdir(dir));
    writable = false;
}

static void check_publish(void)
{
    usb_file = open(".", O_RDONLY | O_DIRECTORY);
    assert(usb_file >= 0);
    publishing = true;
    unsigned fds = open_fds();
    /* Read-only and never executable at the print path. The child keeps
     * no descriptor: the named mount is the only reference left. */
    fresh_child(ROOT);
    assert(!usb_publish_child() && moves == 1);
    expect_released();
    fresh_child(ROOT);
    fail_move = true;
    assert(usb_publish_child() && moves == 1);
    expect_released();
    /* A replaced, non-FAT, absent or busy drive is never named. */
    for (int i = 0; i < 4; ++i) {
        fresh_child(i == 3 ? MOUNTED : ROOT);
        swap_disk = i == 0;
        fail_create = i == 1;
        if (i == 2)
            sequence_text = NULL;
        assert(usb_publish_child() && !moves);
        assert(i ? volume_fd == -1 : (expect_released(), true));
    }
    assert(open_fds() == fds);
    publishing = false;

    /* Detaching never waits for the drive and always replaces the old name. */
    detaches = 0;
    usb_media_unpublish();
    assert(detaches == 1);
    atomic_bool cancel = false;
    usb_media_publish(&cancel);
    assert(detaches == 2 && !publish_pending && open_fds() == fds);
    assert(!close(usb_file));
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--usb-identity")) {
        identity_fixture = true;
        return usb_identity_child();
    }
    /* Children start from the fixture's defaults in the caller's directory. */
    if ((argc == 3 && !strcmp(argv[1], "--usb-export")) ||
        (argc == 2 && !strcmp(argv[1], "--usb-publish"))) {
        FILE *device = tmpfile();
        assert(device);
        partition_file = fileno(device);
        usb_file = open(".", O_RDONLY | O_DIRECTORY);
        writable = argc == 3;
        publishing = !writable;
        return writable ? usb_export_child(argv[2]) : usb_publish_child();
    }
    check_identity_timeout();
    char path[128];
    FILE *device = tmpfile(), *other = tmpfile();
    assert(device && other);
    partition_file = fileno(device);
    usb_file = open(".", O_RDONLY | O_DIRECTORY);
    assert(usb_file >= 0);
    assert(disk_sequence() == 100 && !usb_media_id(-1) && !usb_media_id(usb_file));
    assert(partition_fd == -1);
    const char *good = sys_path;
    sys_path = "/sys/devices/platform/host0/target0/block/sda/sda1";
    assert(!disk_sequence() && !usb_media_root("100", path, sizeof(path)));
    sys_path = good;
    const char *bad[] = {NULL, "0\n", "-1\n", "1\n2\n", "1x\n", "18446744073709551616\n"};
    for (size_t i = 0; i < sizeof(bad)/sizeof(bad[0]); ++i) {
        sequence_text = bad[i];
        assert(!disk_sequence());
    }
    sequence_text = "100\n";
    const char *bad_drive[] = {NULL, "", "0", "0100", "+100", "-100", " 100", "100\n",
                               "100x", "18446744073709551616"};
    unsigned reads = sequence_reads;
    for (size_t i = 0; i < sizeof(bad_drive) / sizeof(*bad_drive); ++i)
        assert(!usb_media_root(bad_drive[i], path, sizeof(path)));
    assert(sequence_reads == reads);
    mount_table = MOUNTED;
    assert(!usb_media_root("100", path, sizeof(path)));
    mount_table = ROOT "3 1 8:1 / /other ro - vfat /dev/sda1 ro\n";
    assert(!usb_media_root("100", path, sizeof(path)));
    mount_table = ROOT;
    assert(!usb_media_root("101", path, sizeof(path)));
    substitute_fd = fileno(other);
    assert(!usb_media_root("100", path, sizeof(path)) && substitute_fd < 0);
    assert(source_fd == -1);
    sequence = 101;
    assert(!usb_media_root("100", path, sizeof(path)) && source_fd == -1);
    sequence = 100;
    fail_create = true;
    assert(!usb_media_root("100", path, sizeof(path)));
    fail_create = false;
    swap_disk = true;
    assert(!usb_media_root("100", path, sizeof(path)));
    swap_disk = false;
    sequence = 101;
    assert(disk_sequence() == 101);
    assert(!usb_media_root("101", path, 3));
    assert(usb_media_root("101", path, sizeof(path)) == 101);
    int fd = open(path, O_DIRECTORY | O_NOFOLLOW | O_RDONLY);
    assert(fd >= 0 && usb_media_id(fd) == 101 && !usb_media_id(fileno(other)));
    /* Model a second mount of the same root. Only statx distinguishes it. */
    alternate_mount = open(".", O_DIRECTORY | O_RDONLY);
    assert(alternate_mount >= 0 && same_object(alternate_mount, fd));
    reads = sequence_reads;
    assert(usb_media_on_mount(fd) && !usb_media_on_mount(alternate_mount));
    assert(sequence_reads == reads);
    assert(!usb_media_id(alternate_mount) && usb_media_id(fd) == 101);
    assert(!close(alternate_mount));
    assert(!usb_media_root("101", path, sizeof(path)));
    sequence_text = NULL;
    assert(!usb_media_id(fd) && !disk_sequence());
    sequence_text = "102\n";
    assert(!usb_media_id(fd) && disk_sequence() == 102);
    assert(!close(fd) && !close(usb_file) && !fclose(other));
    check_export();
    check_publish();
    assert(!fclose(device));
}
