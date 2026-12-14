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
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/sysmacros.h>
#include <string.h>
#include <errno.h>
#include <linux/fs.h>
#include <linux/mount.h>
#include <linux/stat.h>
#include <sys/syscall.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <stdarg.h>
#include <stdbool.h>
#include <unistd.h>

#ifndef STATX_MNT_ID_UNIQUE
#define STATX_MNT_ID_UNIQUE 0x00004000U
#endif

#define ROOT "1 0 0:1 / / rw - rootfs rootfs rw\n"
#define MOUNTED ROOT "2 1 8:1 / /mnt/sda1 ro,nodev,noexec,nosuid - vfat /proc/self/fd/7 ro\n"

static const char *sys_path = "/sys/devices/platform/usb1/1-1/host0/target0/block/sda/sda1";
/* The forked eject worker and parent observe one mount namespace. */
static struct {
    const char *table;
    unsigned unmounts;
} *kernel;
static unsigned opened;
static int busy;
static bool stall_eject, stall_after_eject;
static int fail_move;
static unsigned parks;
static char parked[128], parked_mount[256];
static char active[128], active_mount[384];
static int partition_fd = -1, source_fd = -1, destination_fd = -1;
static int pinned = -1;
/* The mount, its eject pin and a file on the drive share one fixture inode.
 * Descriptor numbers can be reused, so compare the backing object. */
static int usb_file, partition_file;
static bool same_object(int fd, int reference)
{
    struct stat expected, actual;
    assert(!fstat(reference, &expected));
    return !fstat(fd, &actual) && actual.st_dev == expected.st_dev &&
           actual.st_ino == expected.st_ino;
}

static bool on_usb(int fd)
{
    return same_object(fd, usb_file);
}

static bool replaced_pin, replaced_park;
static FILE *mock_info(const char *path, const char *mode)
{
    assert(!strcmp(path, "/proc/self/mountinfo") && !strcmp(mode, "re"));
    return fmemopen((void *)kernel->table, strlen(kernel->table), "r");
}
static char *mock_path(const char *path, char *out)
{
    assert(!strcmp(path, "/sys/dev/block/8:1"));
    assert(snprintf(out, PATH_MAX, "%s", sys_path) < PATH_MAX);
    return out;
}
static int mock_stat(const char *path, struct stat *st)
{
    if (!strcmp(path, "/dev/sda1"))
        *st = (struct stat){.st_mode=S_IFBLK, .st_rdev=makedev(8, 1)};
    else {
        assert(!strcmp(path, "/mnt") || !strcmp(path, "/mnt/sda1"));
        *st = (struct stat){.st_mode=S_IFDIR | 0755};
    }
    return 0;
}
static unsigned long long sequence = 100;
static int replace_at, rollback, stall, source_set, readonly;
static bool utf8_set, mask_set;
static int mock_open(const char *path, int flags)
{
    if (!strncmp(path, "/tmp/deneb-usb-read-", sizeof("/tmp/deneb-usb-read-") - 1)) {
        assert(flags == (O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        assert(snprintf(active, sizeof(active), "%s", path) < (int)sizeof(active));
        struct stat st;
        assert(!stat(path, &st) && S_ISDIR(st.st_mode) && !(st.st_mode & 077));
        return destination_fd = open(path, flags);
    }
    if (!strncmp(path, "/tmp/deneb-usb-eject-", sizeof("/tmp/deneb-usb-eject-") - 1)) {
        assert(flags == (O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        assert(snprintf(parked, sizeof(parked), "%s", path) < (int)sizeof(parked));
        struct stat st;
        assert(!stat(path, &st) && S_ISDIR(st.st_mode) && !(st.st_mode & 077));
        return open(path, flags);
    }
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
            if (stall)
                sleep(20);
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
        if (replace_at == 1)
            ++sequence;
        rc = fcntl(usb_file, F_DUPFD_CLOEXEC, 0);
    } else if (call == SYS_open_tree) {
        assert(va_arg(args, int) == AT_FDCWD);
        assert(!strcmp(va_arg(args, const char *), active));
        assert(va_arg(args, int) == (OPEN_TREE_CLOEXEC | AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT));
        rc = pinned = fcntl(usb_file, F_DUPFD_CLOEXEC, 0);
    } else if (call == SYS_statx) {
        int fd = va_arg(args, int);
        const char *path = va_arg(args, const char *);
        int flags = va_arg(args, int);
        unsigned mask = va_arg(args, unsigned);
        assert(mask == STATX_MNT_ID || mask == STATX_MNT_ID_UNIQUE);
        if (fd == AT_FDCWD)
            assert((!strcmp(path, "/tmp") || !strcmp(path, active) || !strcmp(path, parked)) &&
                   flags == (AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT));
        else
            assert(fd >= 0 && !*path && flags == AT_EMPTY_PATH);
        if ((fd == AT_FDCWD && !strcmp(path, "/tmp")) ||
            (fd == destination_fd && fd >= 0 && !on_usb(fd))) {
            assert(mask == STATX_MNT_ID_UNIQUE);
            *va_arg(args, struct statx *) = (struct statx){.stx_mask=mask,
                .stx_mnt_id=500 + (replace_at == 5 && fd >= 0)};
            va_end(args);
            return 0;
        }
        bool replaced = (fd != AT_FDCWD && !on_usb(fd)) || (fd == pinned && replaced_pin) ||
                        (fd == AT_FDCWD && !strcmp(path, parked) && replaced_park);
        *va_arg(args, struct statx *) = (struct statx){.stx_mask=mask,
            .stx_mnt_id=(mask == STATX_MNT_ID ? 2 : unique_id) + replaced};
    } else if (call == SYS_move_mount) {
        int source = va_arg(args, int);
        assert(source >= 0 && !strcmp(va_arg(args, const char *), ""));
        int target = va_arg(args, int);
        assert(target >= 0);
        if (target != destination_fd) {
            assert(source == pinned && !replaced_pin && fcntl(source, F_GETFD) >= 0);
            struct stat opened_dir, named;
            assert(!fstat(target, &opened_dir) && !stat(parked, &named));
            assert(opened_dir.st_dev == named.st_dev && opened_dir.st_ino == named.st_ino);
            assert(!strcmp(va_arg(args, const char *), ""));
            assert(va_arg(args, int) == (MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH));
            va_end(args);
            if (fail_move)
                return -1;
            ++parks;
            int n = snprintf(parked_mount, sizeof(parked_mount),
                ROOT "2 1 8:1 / %s ro,nodev,noexec,nosuid - vfat /dev/sda1 ro\n", parked);
            assert(n > 0 && (size_t)n < sizeof(parked_mount));
            kernel->table = parked_mount;
            return 0;
        }
        struct stat opened_target, named_target;
        assert(on_usb(source) && !fstat(target, &opened_target) && !stat(active, &named_target));
        assert(opened_target.st_dev == named_target.st_dev && opened_target.st_ino == named_target.st_ino);
        assert(!strcmp(va_arg(args, const char *), ""));
        assert(va_arg(args, int) == (MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH));
        destination_fd = -1;
        if (fail_move) {
            va_end(args);
            errno = EBUSY;
            return -1;
        }
        if (replace_at == 2)
            ++sequence;
        int n = snprintf(active_mount, sizeof(active_mount),
            ROOT "%s2 1 8:1 / %s ro,nodev,noexec,nosuid - vfat %s ro\n",
            replace_at == 4 ? "3 1 8:2 / /mnt/sda1 rw - ext4 /dev/sda2 rw\n" : "",
            active, replace_at == 4 ? "/dev/sda1" : "/proc/self/fd/7");
        assert(n > 0 && (size_t)n < sizeof(active_mount));
        kernel->table = replace_at == 3 ? "bad" : active_mount;
        ++opened;
    } else {
        assert(call == SYS_umount2);
        assert(!strncmp(va_arg(args, const char *), "/proc/self/fd/", 14));
        assert(va_arg(args, int) == MNT_DETACH);
        kernel->table = ROOT;
        ++rollback;
    }
    va_end(args);
    return rc;
}
static int mock_unmount(const char *dst, int flags)
{
    assert(kernel->table == parked_mount && !replaced_park);
    assert(!strcmp(dst, parked) && flags == UMOUNT_NOFOLLOW);
    assert(fcntl(pinned, F_GETFD) < 0 && errno == EBADF);
    ++kernel->unmounts;
    if (stall_eject)
        pause();
    if (busy) {
        errno = EBUSY;
        return -1;
    }
    kernel->table = ROOT;
    if (stall_after_eject)
        pause();
    return 0;
}
/* Signal only after observing contention on the actual status lock. */
static pthread_mutex_t *watched;
static sem_t attempted;
static int observe_lock(pthread_mutex_t *mutex)
{
    if (mutex == watched) {
        assert(pthread_mutex_trylock(mutex) == EBUSY);
        assert(!sem_post(&attempted));
    }
    return pthread_mutex_lock(mutex);
}

#define pthread_mutex_lock observe_lock
#define DENEB_USB_FIXTURE
#define DENEB_USB_RECEIPT "usb-receipt"
#define fopen mock_info
#define realpath mock_path
#define lstat mock_stat
#define open mock_open
#define fstat mock_fstat
#define ioctl mock_ioctl
#define syscall mock_syscall
#define DENEB_USB_TIMEOUT_MS 100
#define umount2 mock_unmount
#include "../src/usb_media.c"
#undef pthread_mutex_lock

static atomic_bool finished;
static void *check_open(void *unused)
{
    (void)unused;
    assert(usb_media_status() == USB_OPEN);
    atomic_store(&finished, true);
    /* Wake the test even if the status path bypassed the lock. */
    assert(!sem_post(&attempted));
    return NULL;
}

/* Each caller has an alarm bounding the wait, including a stalled child
 * that takes longer to reap than the worker's cleanup budget. */
static enum usb_status refresh_after_exit(void)
{
    enum usb_status state;
    while ((state = usb_media_status()) == USB_DRAINING)
        usleep(1000);
    return state;
}

static void check_pending_operation(enum usb_status expected)
{
    assert(!outstanding);
    outstanding = fork();
    assert(outstanding >= 0);
    if (!outstanding) {
        pause();
        _exit(1);
    }
    assert(usb_media_status() == USB_DRAINING && !usb_media_set(true) && !usb_media_set(false));
    assert(!kill(outstanding, SIGKILL));
    assert(refresh_after_exit() == expected && !outstanding);
}

int main(void)
{
    char tmp[] = "media-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    kernel = mmap(NULL, sizeof(*kernel), PROT_READ | PROT_WRITE,
                  MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(kernel != MAP_FAILED);
    kernel->table = ROOT;
    FILE *job = tmpfile(), *other = tmpfile(), *device = tmpfile();
    assert(job && other && device);
    partition_file = fileno(device);
    usb_file = fileno(job);
    unsigned long long disk_sequence = 0;
    int partition = pin_partition(&disk_sequence);
    assert(partition >= 0 && partition == partition_fd && disk_sequence == sequence);
    assert(!close(partition));
    substitute_fd = fileno(other);
    disk_sequence = 0;
    assert(pin_partition(&disk_sequence) == -1 && substitute_fd == -1 && !disk_sequence);
    assert(fcntl(partition_fd, F_GETFD) == -1 && errno == EBADF);
    assert(!usb_media_set(false));
    const char *valid = sys_path;
    sys_path = "/sys/devices/platform/mmc/block/sda/sda1";
    assert(!usb_media_set(true));
    kernel->table = MOUNTED;
    assert(usb_media_status() == USB_UNAVAILABLE && !usb_media_set(false));
    kernel->table = ROOT;
    sys_path = valid;
    const char *conflicts[] = {
        ROOT "2 1 8:1 / /mnt/sda1 rw,nodev,noexec,nosuid - vfat /dev/sda1 rw\n",
        ROOT "2 1 8:1 / /mnt/sda1 ro,nodev,nosuid - vfat /proc/self/fd/7 ro\n",
        ROOT "2 1 8:1 / /other ro,nodev,noexec,nosuid - vfat /proc/self/fd/7 ro\n",
        ROOT "2 1 8:2 / /mnt/sda1 ro,nodev,noexec,nosuid - vfat /dev/sda2 ro\n",
        MOUNTED MOUNTED, "incomplete", ROOT "2 1 8:1 / /mnt/sda1 ro,nodev,noexec,nosuid - vfat /proc/self/fd/7 ro"
    };
    for (size_t i = 0; i < sizeof(conflicts)/sizeof(*conflicts); ++i) {
        kernel->table = conflicts[i];
        assert(usb_media_status() == USB_UNAVAILABLE);
        assert(!usb_media_set(false) && !usb_media_set(true));
    }
    assert(!opened && !kernel->unmounts);
    kernel->table = ROOT;
    stall = 1;
    alarm(3);
    assert(!usb_media_set(true) && !opened && refresh_after_exit() == USB_CLOSED);
    assert(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
    check_pending_operation(USB_CLOSED);
    alarm(0);
    stall = 0;
    fail_move = 1;
    assert(!usb_media_set(true) && !opened && !rollback);
    assert(access(DENEB_USB_RECEIPT, F_OK) < 0 && errno == ENOENT);
    fail_move = 0;
    replace_at = 5;
    assert(!usb_media_set(true) && !opened && !rollback && access(active, F_OK));
    replace_at = 1;
    assert(!usb_media_set(true) && !opened && !rollback);
    replace_at = 2;
    assert(!usb_media_set(true) && opened == 1 && rollback == 1);
    replace_at = 3;
    assert(!usb_media_set(true) && opened == 2 && rollback == 2);
    replace_at = 0;
    assert(usb_media_set(true) && usb_media_status() == USB_OPEN);
    char table[9000];
    int n = snprintf(table, sizeof(table), "3 1 0:2 / /other rw - overlay overlay rw,lowerdir=/%08000d\n%s",
                     1, active_mount);
    assert(n > 4096 && (size_t)n < sizeof(table));
    kernel->table = table;
    assert(usb_media_status() == USB_OPEN && usb_media_id(-1) == unique_id);
    const char conflict[] = "4 1 8:1 / /other ro - vfat /dev/sda1 ro\n";
    assert(sizeof(conflict) <= sizeof(table) - n);
    memcpy(table + n, conflict, sizeof(conflict));
    assert(usb_media_status() == USB_UNAVAILABLE);
    kernel->table = active_mount;
    char root[128];
    assert(usb_media_root(unique_id, root, sizeof(root)) && !strcmp(root, active));
    assert(!usb_media_root(unique_id + 1, root, sizeof(root)));
    assert(usb_media_id(-1) == unique_id && usb_media_id(usb_file) == unique_id);
    assert(!usb_media_id(fileno(other)));
    int alias = dup(usb_file);
    assert(alias >= 0 && usb_media_id(alias) == unique_id);
    assert(dup2(fileno(other), alias) == alias && !usb_media_id(alias));
    assert(!close(alias));
    assert(!pthread_mutex_lock(&media_lock));
    unsigned long long current = unique_id;
    assert(!usb_media_try_current(&current) && current == unique_id);
    assert(!usb_media_id(usb_file));
    pthread_t checker;
    assert(!sem_init(&attempted, 0, 0));
    watched = &media_lock;
    assert(!pthread_create(&checker, NULL, check_open, NULL));
    assert(!sem_wait(&attempted));
    assert(!atomic_load(&finished));
    assert(!pthread_mutex_unlock(&media_lock));
    assert(usb_media_try_current(&current) && current == unique_id);
    assert(!pthread_join(checker, NULL));
    watched = NULL;
    assert(!sem_destroy(&attempted));
    assert(atomic_load(&finished));
    assert(!usb_media_set(true));
    replaced_pin = true;
    assert(!usb_media_set(false) && usb_media_status() == USB_OPEN);
    assert(!parks && !kernel->unmounts);
    replaced_pin = false;
    fail_move = 1;
    assert(!usb_media_set(false) && usb_media_status() == USB_OPEN);
    assert(!parks && !kernel->unmounts && access(parked, F_OK) && errno == ENOENT);
    fail_move = 0;
    busy = 1;
    assert(!usb_media_set(false) && usb_media_status() == USB_STALE);
    assert(!usb_media_id(-1) && !usb_media_id(usb_file));
    assert(parks == 1 && kernel->unmounts == 1 && !usb_media_set(true));
    busy = 0;
    assert(usb_media_set(false) && usb_media_status() == USB_CLOSED);
    assert(opened == 3 && kernel->unmounts == 2 && parks == 1 && access(parked, F_OK));
    assert(!usb_media_id(-1));
    assert(usb_media_set(true));
    replaced_park = true;
    assert(!usb_media_set(false) && usb_media_status() == USB_UNAVAILABLE);
    assert(parks == 2 && kernel->unmounts == 2 && !usb_media_set(false));
    replaced_park = false;
    assert(usb_media_status() == USB_STALE && usb_media_set(false));
    assert(parks == 2 && kernel->unmounts == 3);
    replace_at = 4;
    assert(usb_media_set(true) && usb_media_status() == USB_OPEN);
    /* Another actor claimed /mnt/sda1 at publish time. Neither the
     * preview nor its subsequent eject can use the shared path. */
    assert(strstr(kernel->table, " /mnt/sda1 rw ") && usb_media_root(unique_id, root, sizeof(root)));
    assert(!strcmp(root, active) && strcmp(root, "/mnt/sda1"));
    ++unique_id;
    assert(usb_media_status() == USB_UNAVAILABLE && !usb_media_set(false) && !usb_media_id(usb_file));
    --unique_id;
    assert(!rename(DENEB_USB_RECEIPT, "saved"));
    assert(usb_media_status() == USB_UNAVAILABLE);
    assert(!rename("saved", DENEB_USB_RECEIPT) && usb_media_status() == USB_OPEN);
    ++sequence;
    assert(usb_media_status() == USB_STALE && !usb_media_set(true) && !usb_media_id(-1));
    assert(usb_media_set(false) && usb_media_status() == USB_CLOSED);
    /* A stuck eject keeps its parked identity and retries without
     * moving the drive again. A late success needs no second eject. */
    alarm(4);
    assert(usb_media_set(true));
    unsigned prior = parks, attempts = kernel->unmounts;
    stall_eject = true;
    assert(!usb_media_set(false) && kernel->unmounts == attempts + 1);
    assert(refresh_after_exit() == USB_STALE && !access(DENEB_USB_RECEIPT, F_OK));
    assert(!usb_media_set(true) && !usb_media_id(-1));
    stall_eject = false;
    check_pending_operation(USB_STALE);
    assert(usb_media_set(false) && parks == prior + 1 && kernel->unmounts == attempts + 2);
    assert(usb_media_status() == USB_CLOSED && access(parked, F_OK));
    assert(usb_media_set(true));
    stall_after_eject = true;
    assert(!usb_media_set(false) && kernel->unmounts == attempts + 3);
    assert(refresh_after_exit() == USB_CLOSED && access(parked, F_OK));
    assert(access(DENEB_USB_RECEIPT, F_OK) && errno == ENOENT);
    assert(!usb_media_set(false) && kernel->unmounts == attempts + 3);
    stall_after_eject = false;
    alarm(0);
    assert(usb_media_set(true));
    sys_path = "";
    assert(usb_media_status() == USB_STALE);
    kernel->table = ROOT "3 1 8:1 / /mnt/sda1 ro,nodev,noexec,nosuid - vfat /dev/sda1 ro\n";
    assert(usb_media_status() == USB_UNAVAILABLE && !usb_media_set(false));
    kernel->table = active_mount;
    assert(usb_media_set(false) && usb_media_status() == USB_CLOSED);
    assert(!fclose(job) && !fclose(other) && !fclose(device));
    assert(!munmap(kernel, sizeof(*kernel)));
    assert(!chdir("..") && !rmdir(tmp));
}
