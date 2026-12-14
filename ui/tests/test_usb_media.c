/* SPDX-License-Identifier: MPL-2.0 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <semaphore.h>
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
#include "../src/usb_child.h"

#ifndef STATX_MNT_ID_UNIQUE
#define STATX_MNT_ID_UNIQUE 0x00004000U
#endif

#define ROOT "1 0 0:1 / / rw - rootfs rootfs rw\n"
#define MOUNTED ROOT "2 1 8:1 / /mnt/sda1 ro,nodev,noexec,nosuid - vfat /proc/self/fd/7 ro\n"

static const char *sys_path = "/sys/devices/platform/usb1/1-1/host0/target0/block/sda/sda1";
static const char *mount_table = ROOT;
static const char *sequence_text = "100\n";
static sem_t entered, resume;
static bool stall_identity;
static pthread_t ui_thread;

static void wait_signal(sem_t *signal)
{
    long long until = usb_milliseconds() + 5000;
    while (sem_trywait(signal)) {
        assert(errno == EAGAIN || errno == EINTR);
        assert(usb_milliseconds() < until);
        usleep(1000);
    }
}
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

static FILE *mock_info(const char *path, const char *mode)
{
    assert(!strcmp(mode, "re"));
    const char *data = sequence_text;
    if (!strcmp(path, "/proc/self/mountinfo"))
        data = mount_table;
    else {
        assert(!strcmp(path, "/sys/block/sda/diskseq"));
        if (stall_identity) {
            assert(!pthread_equal(ui_thread, pthread_self()));
            assert(!sem_post(&entered));
            wait_signal(&resume);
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
            assert(source_set && readonly && utf8_set && mask_set);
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
        assert(source_set && readonly && utf8_set && mask_set && fcntl(source_fd, F_GETFD) >= 0);
        assert(va_arg(args, int) >= 0 && va_arg(args, int) == FSMOUNT_CLOEXEC);
        assert(va_arg(args, int) == (MOUNT_ATTR_RDONLY | MOUNT_ATTR_NODEV |
                                     MOUNT_ATTR_NOSUID | MOUNT_ATTR_NOEXEC));
        if (swap_disk)
            sequence_text = "101\n";
        rc = fcntl(usb_file, F_DUPFD_CLOEXEC, 0);
    } else if (call == SYS_statx) {
        int fd = va_arg(args, int);
        assert(!*va_arg(args, const char *));
        assert(va_arg(args, int) == AT_EMPTY_PATH);
        assert(va_arg(args, unsigned) == STATX_MNT_ID_UNIQUE);
        *va_arg(args, struct statx *) = (struct statx){.stx_mask=STATX_MNT_ID_UNIQUE,
            .stx_mnt_id=on_usb(fd) ? unique_id : 999};
    } else {
        assert(0 && "The scanner must never attach or unmount a filesystem");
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
#include "../src/usb_media.c"
#undef open

static void check_identity_timeout(void)
{
    ui_thread = pthread_self();
    assert(!sem_init(&entered, 0, 0) && !sem_init(&resume, 0, 0));
    stall_identity = true;
    unsigned long long current = 100;
    assert(!usb_media_lookup(&current) && !current);
    wait_signal(&entered);
    current = 100;
    assert(atomic_load(&checking_disk) && !usb_media_lookup(&current) && !current);
    /* The worker already captured 100. Its delayed answer must not
     * identify a replacement disk, even if the socket number is reused. */
    sequence_text = "101\n";
    stall_identity = false;
    assert(!sem_post(&resume));
    long long until = usb_milliseconds() + 5000;
    while (!usb_media_lookup(&current)) {
        assert(usb_milliseconds() < until);
        usleep(1000);
    }
    assert(current == 101 && partition_fd == -1);
    sequence_text = NULL;
    while (!usb_media_lookup(&current)) {
        assert(usb_milliseconds() < until);
        usleep(1000);
    }
    assert(!current);
    assert(!sem_destroy(&entered) && !sem_destroy(&resume));
    sequence_text = "100\n";
}

int main(void)
{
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
    assert(!disk_sequence() && !usb_media_root(100, path, sizeof(path)));
    sys_path = good;
    const char *bad[] = {NULL, "0\n", "-1\n", "1\n2\n", "1x\n", "18446744073709551616\n"};
    for (size_t i = 0; i < sizeof(bad)/sizeof(bad[0]); ++i) {
        sequence_text = bad[i];
        assert(!disk_sequence());
    }
    sequence_text = "100\n";
    mount_table = MOUNTED;
    assert(!usb_media_root(100, path, sizeof(path)));
    mount_table = ROOT "3 1 8:1 / /other ro - vfat /dev/sda1 ro\n";
    assert(!usb_media_root(100, path, sizeof(path)));
    mount_table = ROOT;
    assert(!usb_media_root(101, path, sizeof(path)));
    substitute_fd = fileno(other);
    assert(!usb_media_root(100, path, sizeof(path)) && substitute_fd < 0);
    assert(source_fd == -1);
    sequence = 101;
    assert(!usb_media_root(100, path, sizeof(path)) && source_fd == -1);
    sequence = 100;
    fail_create = true;
    assert(!usb_media_root(100, path, sizeof(path)));
    fail_create = false;
    swap_disk = true;
    assert(!usb_media_root(100, path, sizeof(path)));
    swap_disk = false;
    sequence = 101;
    assert(disk_sequence() == 101);
    assert(!usb_media_root(101, path, 3));
    assert(usb_media_root(101, path, sizeof(path)));
    int fd = open(path, O_DIRECTORY | O_NOFOLLOW | O_RDONLY);
    assert(fd >= 0 && usb_media_id(fd) == 101 && !usb_media_id(fileno(other)));
    /* Model a second mount of the same root. Only statx distinguishes it. */
    alternate_mount = open(".", O_DIRECTORY | O_RDONLY);
    assert(alternate_mount >= 0 && same_object(alternate_mount, fd));
    assert(!usb_media_id(alternate_mount) && usb_media_id(fd) == 101);
    assert(!close(alternate_mount));
    assert(!usb_media_root(101, path, sizeof(path)));
    sequence_text = NULL;
    assert(!usb_media_id(fd) && !disk_sequence());
    sequence_text = "102\n";
    assert(!usb_media_id(fd) && disk_sequence() == 102);
    assert(!close(fd) && !close(usb_file) && !fclose(device) && !fclose(other));
}
