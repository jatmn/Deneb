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
#include <linux/msdos_fs.h>
#include <linux/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/ioctl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <time.h>
#include <unistd.h>

/* Move the clock forward to end a wait without sleeping through it. */
static long long clock_skew_ms;
static int mock_clock(clockid_t id, struct timespec *now)
{
    int rc = clock_gettime(id, now);
    now->tv_sec += clock_skew_ms / 1000;
    return rc;
}

static pid_t held_pid, second_pid;
static pid_t mock_waitpid(pid_t pid, int *status, int options)
{
    if (pid > 0 && (pid == held_pid || pid == second_pid) && options == WNOHANG)
        return 0;
    return waitpid(pid, status, options);
}
#define waitpid mock_waitpid
#define clock_gettime mock_clock
#include "../src/usb_child.h"
#undef clock_gettime
#undef waitpid

#ifndef STATX_MNT_ID_UNIQUE
#define STATX_MNT_ID_UNIQUE 0x00004000U
#endif

#define ROOT "1 0 0:1 / / rw - rootfs rootfs rw\n"
#define MOUNTED ROOT "2 1 8:1 / /mnt/sda1 ro,nodev,noexec,nosuid - vfat /proc/self/fd/7 ro\n"

/* The disk that is plugged in, one more or 0, and where sysfs shows them. */
static char disk = 'a', second_disk;
static const char *sys_path = "/sys/devices/platform/usb1/1-1/host0/target0";
static int first_partition(char letter) { return (letter - 'a') * 16 + 1; }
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

/* Imports open files below the root. Model them on the same mount. */
static bool import_tree;
static ino_t foreign_ino;
static bool on_usb(int fd)
{
    struct stat root, file;
    if (import_tree && fd != alternate_mount && !fstat(usb_file, &root) && !fstat(fd, &file))
        return root.st_dev == file.st_dev && file.st_ino != foreign_ino;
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
        char letter;
        assert(sscanf(path, "/sys/block/sd%c/diskseq", &letter) == 1 && strstr(path, "/diskseq"));
        if (letter != disk) {
            assert(letter == second_disk);
            return fmemopen("7\n", 2, "r");
        }
        ++sequence_reads;
        if (identity_fixture) {
            if (!access("absent", F_OK))
                return NULL;
            if (!access("replacement", F_OK))
                data = "101\n";
            if (!access("stall", F_OK))
                assert(!raise(SIGSTOP));
            /* Take this many milliseconds over every reading. */
            FILE *slow = fopen("reply-delay", "r");
            unsigned delay;
            if (slow) {
                assert(fscanf(slow, "%u", &delay) == 1 && !fclose(slow));
                usleep(delay * 1000);
            }
        }
    }
    return data ? fmemopen((void *)data, strlen(data), "r") : NULL;
}
static char *mock_path(const char *path, char *out)
{
    int number;
    assert(sscanf(path, "/sys/dev/block/8:%d", &number) == 1 && number % 16 == 1);
    char letter = 'a' + number / 16;
    assert(letter == disk || letter == second_disk);
    assert(snprintf(out, PATH_MAX, "%s/block/sd%c/sd%c1", sys_path, letter, letter) < PATH_MAX);
    return out;
}
static bool no_partition;
static int mock_stat(const char *path, struct stat *st)
{
    char letter, end;
    assert(sscanf(path, "/dev/sd%c1%c", &letter, &end) == 1 && letter >= 'a' && letter <= 'p');
    if (identity_fixture)
        second_disk = access("earlier", F_OK) ? 0 : 'a';
    if (no_partition || (letter != disk && letter != second_disk)) {
        errno = ENOENT;
        return -1;
    }
    *st = (struct stat){.st_mode=S_IFBLK, .st_rdev=makedev(8, first_partition(letter))};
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
    char expected[] = "/dev/sda1";
    expected[strlen("/dev/sd")] = disk;
    assert(!strcmp(path, expected));
    assert(flags == (O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW));
    return partition_fd = fcntl(partition_file, F_DUPFD_CLOEXEC, 0);
}
static int substitute_fd = -1;
static int mock_fstat(int fd, struct stat *st)
{
    assert(fd >= 0);
    if (!same_object(fd, partition_file))
        return fstat(fd, st);
    char path[] = "/dev/sda1";
    path[strlen("/dev/sd")] = disk;
    int rc = mock_stat(path, st);
    /* Reuse the validated descriptor number before BLKGETDISKSEQ. */
    if (substitute_fd >= 0) {
        assert(dup2(substitute_fd, fd) == fd);
        substitute_fd = -1;
    }
    return rc;
}
static unsigned long long unique_id = 101;
/* The FAT attributes of the entry being read, or a read that fails. */
static unsigned fat_attributes;
static bool fail_attributes;
static int mock_ioctl(int fd, unsigned long request, void *out)
{
    if (request == FAT_IOCTL_GET_ATTRIBUTES) {
        if (fail_attributes || !on_usb(fd)) {
            errno = fail_attributes ? EIO : ENOTTY;
            return -1;
        }
        *(__u32 *)out = fat_attributes;
        return 0;
    }
    assert(request == BLKGETDISKSEQ);
    if (fd != partition_fd || !same_object(fd, partition_file)) {
        errno = ENOTTY;
        return -1;
    }
    *(unsigned long long *)out = sequence;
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
/* Model a drive replaced after an import has read its files. */
static bool swap_after_read;
static void import_hook(void)
{
    if (swap_after_read)
        sequence_text = "101\n";
}
#define DENEB_USB_IMPORT_TEST_HOOK import_hook
#include "../src/usb_media.c"
/* Lose the drive just after the last root check. The detached mount can
 * still serve cached data, but sysfs no longer names this disk. */
static bool unplug_after_open;
static int mock_import_root(void)
{
    int root = usb_media_import_root();
    if (root >= 0 && unplug_after_open)
        sequence_text = NULL;
    return root;
}
/* Change a name between its check and its open, once. */
static void (*before_open)(void);
static int mock_openat(int dir, const char *name, int flags)
{
    void (*change)(void) = before_open;
    before_open = NULL;
    if (change)
        change();
    return openat(dir, name, flags);
}
#define openat mock_openat
#define usb_media_import_root mock_import_root
#include "../src/usb_import.c"
#undef usb_media_import_root
#undef openat
#undef open
#undef fopen
#undef lstat

/* A helper that is still starting or reading is late, never failed. */
static void expect_identity_with(unsigned long long in_use, unsigned long long expected)
{
    unsigned long long current = in_use;
    long long until = usb_milliseconds() + 5000;
    usb_lookup_t lookup;
    while ((lookup = usb_media_lookup(&current)) != USB_LOOKUP_READY) {
        assert(lookup == USB_LOOKUP_PENDING && !current && usb_milliseconds() < until);
        usleep(10000);
        current = in_use;
    }
    assert(current == expected);
}
static void expect_identity(unsigned long long expected) { expect_identity_with(0, expected); }

static pid_t pause_lookup(void)
{
    assert(!close(open("stall", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    unsigned long long current = 100;
    assert(usb_media_lookup(&current) == USB_LOOKUP_PENDING && !current && late_reply && identity_pid > 0);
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

/* The answer to a late request has arrived, or its helper has gone. */
static void await_reply(short events)
{
    struct pollfd reply = {.fd = identity_fd, .events = POLLIN};
    assert(poll(&reply, 1, 5000) == 1 && (reply.revents & events));
}

static void set_replacement(bool replaced)
{
    if (replaced)
        assert(!close(open("replacement", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    else
        assert(!unlink("replacement"));
}

/* Make the helper take this long over every reply, or stop that. */
static void set_reply_delay(unsigned delay_ms)
{
    if (!delay_ms) {
        assert(!unlink("reply-delay"));
        return;
    }
    FILE *slow = fopen("reply-delay", "wx");
    assert(slow && fprintf(slow, "%u\n", delay_ms) > 0 && !fclose(slow));
}

/* A helper that takes this long over every reply still answers a screen
 * that polls at this period: each request is left to finish, and its
 * answer is taken on a later tick. No lookup fails, the helper is never
 * replaced, and each scan ends long before the limit. Every answer is to a
 * request made after the drive last changed. */
static void check_slow_replies(unsigned delay_ms, unsigned period_ms)
{
    set_reply_delay(delay_ms);
    pid_t pid = identity_pid;
    for (int round = 0; round < 2; ++round) {
        set_replacement(round % 2 == 0);
        long long start = usb_milliseconds();
        unsigned long long current = 0;
        usb_lookup_t lookup = usb_media_lookup(&current);
        /* The first lookup of a scan cannot have an answer yet. */
        assert(lookup == USB_LOOKUP_PENDING);
        while (lookup != USB_LOOKUP_READY) {
            assert(lookup == USB_LOOKUP_PENDING && !current && identity_pid == pid);
            usleep(period_ms * 1000);
            lookup = usb_media_lookup(&current);
        }
        assert(current == (round % 2 ? 100 : 101) && late_since < 0 && !late_reply);
        assert(usb_milliseconds() - start < DENEB_USB_TIMEOUT_MS / 2);
    }
    assert(identity_pid == pid && !retired_identity);
    set_reply_delay(0);
}

static void check_identity_timeout(void)
{
    alarm(30);
    char dir[] = "./identity-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));

    /* The first helper after boot starts slowly. Thirty lookups over more
     * than 300 ms all wait for that one helper: none replaces it, and none
     * reports a failure that a scan would show as incomplete. */
    assert(!close(open("cold-start", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    unsigned long long current = 100;
    assert(usb_media_lookup(&current) == USB_LOOKUP_PENDING && !current && identity_pid > 0);
    pid_t pid = identity_pid;
    for (int i = 0; i < 30; ++i) {
        usleep(10000);
        current = 100;
        assert(usb_media_lookup(&current) == USB_LOOKUP_PENDING && !current);
        assert(identity_pid == pid && !retired_identity && identity_fd >= 0);
    }
    assert(!waitpid(pid, NULL, WNOHANG) && !unlink("cold-start"));
    expect_identity(100);
    assert(identity_pid == pid && late_since < 0);

    /* Late by 30 ms, and by almost one tick of the firmware page. */
    check_slow_replies(30, 50);
    check_slow_replies(240, 250);

    /* The slowest screen polls once a second. With the same slow helper,
     * the answer to one tick's request is still taken on the next. */
    set_reply_delay(30);
    current = 100;
    assert(usb_media_lookup(&current) == USB_LOOKUP_PENDING && !current);
    await_reply(POLLIN);
    clock_skew_ms += 1000;
    assert(usb_media_lookup(&current) == USB_LOOKUP_READY && current == 100 && !late_reply);
    assert(identity_pid == pid);
    set_reply_delay(0);

    /* An answer that waited longer than the limit is stale: the stick was
     * replaced meanwhile. The next lookup must discard that packet and ask
     * for a fresh sequence on the same socket. */
    pause_lookup();
    set_replacement(true);
    assert(!kill(pid, SIGCONT));
    await_reply(POLLIN);
    clock_skew_ms += USB_LOOKUP_FRESH_MS + 1000;
    expect_identity(101);
    assert(identity_pid == pid);

    /* So is an answer to a screen that has closed, however recent. */
    pause_lookup();
    set_replacement(false);
    assert(!kill(pid, SIGCONT));
    await_reply(POLLIN);
    usb_media_lookup_end();
    expect_identity(100);
    assert(identity_pid == pid);
    /* The same holds when that answer arrives after the next screen has
     * started to poll. */
    pause_lookup();
    set_replacement(true);
    usb_media_lookup_end();
    current = 100;
    assert(usb_media_lookup(&current) == USB_LOOKUP_PENDING && !current);
    assert(!kill(pid, SIGCONT));
    await_reply(POLLIN);
    expect_identity(101);
    assert(identity_pid == pid);

    /* A closed screen's wait is not charged to the next one either. */
    pause_lookup();
    clock_skew_ms += DENEB_USB_TIMEOUT_MS - 1000;
    assert(usb_media_lookup(&current) == USB_LOOKUP_PENDING);
    usb_media_lookup_end();
    clock_skew_ms += DENEB_USB_TIMEOUT_MS - 1000;
    assert(usb_media_lookup(&current) == USB_LOOKUP_PENDING && identity_pid == pid);
    assert(!kill(pid, SIGCONT));
    await_reply(POLLIN);
    expect_identity(101);
    assert(identity_pid == pid);

    /* A tap wants a reading of its own. With a slow helper a refresh has
     * left a request open. The stick is replaced after its answer arrived,
     * then the operator taps. That answer is recent, yet the scan must not
     * get it. The scan still finishes, on the answer to a new request. */
    set_reply_delay(30);
    current = 100;
    assert(usb_media_lookup(&current) == USB_LOOKUP_PENDING && !current);
    await_reply(POLLIN);
    set_replacement(false);
    usb_media_lookup_fresh();
    expect_identity(100);
    assert(identity_pid == pid);
    set_reply_delay(0);
    /* The same holds when the tap comes before that answer. */
    pause_lookup();
    set_replacement(true);
    usb_media_lookup_fresh();
    current = 100;
    assert(usb_media_lookup(&current) == USB_LOOKUP_PENDING && !current);
    assert(!kill(pid, SIGCONT));
    await_reply(POLLIN);
    expect_identity(101);
    assert(identity_pid == pid);

    /* A wait that no screen polled to its end was abandoned. When the
     * next request is late too, it starts a new wait on the same helper. */
    pause_lookup();
    assert(!kill(pid, SIGCONT));
    await_reply(POLLIN);
    clock_skew_ms += DENEB_USB_TIMEOUT_MS;
    pause_lookup();
    assert(identity_pid == pid && !kill(pid, SIGCONT));
    await_reply(POLLIN);
    expect_identity(101);
    assert(identity_pid == pid);

    /* A helper that exits while a request is open fails that lookup at
     * once. An idle one that has gone is replaced within the next lookup. */
    pause_lookup();
    siginfo_t info = {0};
    assert(!kill(pid, SIGKILL) && !waitid(P_PID, pid, &info, WEXITED | WNOWAIT));
    await_reply(POLLHUP);
    current = 100;
    assert(usb_media_lookup(&current) == USB_LOOKUP_FAILED && !current && identity_fd < 0);
    assert(!identity_pid && !retired_identity);
    expect_identity(101);
    pid = identity_pid;
    assert(pid > 0 && !kill(pid, SIGKILL) && !waitid(P_PID, pid, &info, WEXITED | WNOWAIT));
    expect_identity(101);
    assert(identity_pid > 0 && identity_pid != pid && !retired_identity);

    /* A second stall never resumes. The lookup stays late until the limit,
     * then fails and kills the helper. A tap meanwhile does not restart
     * the limit, so repeated taps cannot keep a hung helper. Keep its PID
     * pending to model a killed task in kernel I/O while the new helper
     * detects a new disk. */
    held_pid = pause_lookup();
    assert(!unlink("replacement"));
    clock_skew_ms += DENEB_USB_TIMEOUT_MS / 2;
    assert(usb_media_lookup(&current) == USB_LOOKUP_PENDING && identity_pid == held_pid);
    usb_media_lookup_fresh();
    clock_skew_ms += DENEB_USB_TIMEOUT_MS / 2;
    current = 100;
    assert(usb_media_lookup(&current) == USB_LOOKUP_FAILED && !current && identity_fd < 0);
    assert(!waitid(P_PID, held_pid, &info, WEXITED | WNOWAIT));
    assert(info.si_code == CLD_KILLED && info.si_status == SIGKILL);
    expect_identity(100);
    assert(identity_pid != held_pid && retired_identity == held_pid);
    /* With both slots occupied, never spawn a third helper. Freeing
     * either slot must allow a new lookup while the other stays held. */
    second_pid = pause_lookup();
    clock_skew_ms += DENEB_USB_TIMEOUT_MS / 2;
    assert(usb_media_lookup(&current) == USB_LOOKUP_PENDING && identity_pid == second_pid);
    clock_skew_ms += DENEB_USB_TIMEOUT_MS / 2;
    for (int i = 0; i < 2; ++i) {
        current = 100;
        assert(usb_media_lookup(&current) == USB_LOOKUP_FAILED && !current && identity_fd < 0);
    }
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

    /* A second drive under an earlier letter is no change for a screen that
     * uses the first one, not with a new helper either. A new search finds
     * it, and so does that screen once its own drive has gone. */
    expect_identity(100);
    assert(!close(open("earlier", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    expect_identity_with(100, 100);
    stop_identity();
    expect_identity_with(100, 100);
    expect_identity(7);
    expect_identity_with(100, 100);
    assert(!close(open("absent", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    expect_identity_with(100, 7);
    assert(!unlink("absent"));
    expect_identity_with(7, 7);
    assert(!unlink("earlier"));
    expect_identity_with(7, 100);
    assert(!close(identity_fd));
    int status;
    assert(waitpid(identity_pid, &status, 0) == identity_pid);
    assert(WIFEXITED(status) && !WEXITSTATUS(status));
    assert(!chdir("..") && !rmdir(dir));
    alarm(0);
}

/* Only the hidden bit hides an entry, alone or with others. A read that
 * fails, or a descriptor that is not on the FAT volume, gives no verdict. */
static void check_hidden(int other)
{
    static const struct { unsigned attributes; int hidden; } entries[] = {
        {ATTR_DIR | ATTR_HIDDEN | ATTR_SYS, 1}, /* System Volume Information */
        {ATTR_HIDDEN, 1}, {ATTR_ARCH | ATTR_HIDDEN, 1}, {ATTR_DIR | ATTR_HIDDEN, 1},
        {ATTR_NONE, 0}, {ATTR_DIR, 0}, {ATTR_ARCH, 0}, {ATTR_ARCH | ATTR_SYS | ATTR_RO, 0},
    };
    for (size_t i = 0; i < sizeof(entries) / sizeof(*entries); ++i) {
        fat_attributes = entries[i].attributes;
        assert(usb_media_hidden(usb_file) == entries[i].hidden);
    }
    fat_attributes = ATTR_HIDDEN;
    assert(usb_media_hidden(other) == -1 && usb_media_hidden(-1) == -1);
    fail_attributes = true;
    assert(usb_media_hidden(usb_file) == -1);
    fail_attributes = false;
    fat_attributes = 0;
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

static const char summary[] = "{\"schema\":2,\"deneb\":\"v1.2\",\"connected\":0,\n\"last_fault\":null,\n"
                              "\"log\":[\n\"2026-12-24T07:26:21+0000 status native.phase=error\"\n]}\n";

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
    static char longest[DENEB_DIAGNOSTICS_SUMMARY_SIZE + 1];
    memset(longest, 'a', sizeof(longest) - 1);
    memcpy(longest, "{\"schema\":2,", 12);
    longest[sizeof(longest) - 2] = '\n';
    const char *bad[] = {"", "{}", "{\"schema\":2,", "{\"ip\":\"192.0.2.1\"}\n", "/x\n",
                         "{\"schema\":2,\"file\":\"/home/3D/part\"}\n", "{\"schema\":2,\"text\":\"\\\"\"}\n",
                         "{\"schema\":2,\"text\":\"\xc3\xa9\"}\n", longest};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i) {
        fresh_child(ROOT);
        assert(usb_media_write(bad[i]) == DENEB_EXPORT_FAILED && volume_fd == -1);
    }
    /* The largest one that the formatter can return is written. */
    longest[sizeof(longest) - 3] = '\n';
    longest[sizeof(longest) - 2] = '\0';
    fresh_child(ROOT);
    assert(usb_media_write(longest) == DENEB_EXPORT_SAVED && !unlink(name));
    expect_released();

    /* The UI side reports only what the exited child sent. */
    assert(!chdir(dir));
    assert(usb_media_export(summary) == DENEB_EXPORT_SAVED && !export_pending);
    expect_summary(DENEB_DIAGNOSTICS_FILENAME);
    assert(!close(open(DENEB_DIAGNOSTICS_FILENAME, O_CREAT | O_EXCL | O_WRONLY, 0600)));
    assert(usb_media_export(summary) == DENEB_EXPORT_EXISTS && !export_pending);
    assert(!unlink(DENEB_DIAGNOSTICS_FILENAME));
    assert(usb_media_export(longest) == DENEB_EXPORT_SAVED && !export_pending);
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
    assert(!publish_mount() && moves == 1);
    expect_released();
    fresh_child(ROOT);
    fail_move = true;
    assert(publish_mount() && moves == 1);
    expect_released();
    /* A replaced, non-FAT, absent or busy drive is never named. */
    for (int i = 0; i < 4; ++i) {
        fresh_child(i == 3 ? MOUNTED : ROOT);
        swap_disk = i == 0;
        fail_create = i == 1;
        if (i == 2)
            sequence_text = NULL;
        assert(publish_mount() && !moves);
        assert(i ? volume_fd == -1 : (expect_released(), true));
    }
    assert(open_fds() == fds);
    publishing = false;

    /* With no device, an empty mount point permits local jobs. A stale
     * mount at the same path must never count as an empty mount point. */
    no_partition = true;
    fresh_child(ROOT);
    assert(!publish_mount() && !moves);
    fresh_child(MOUNTED);
    assert(publish_mount() && !moves);
    no_partition = false;

    /* A drive that was pulled out while it was listed kept its letter. The next
     * one is found under any other, but not while the old one has the name. */
    publishing = true;
    const char *path = sys_path;
    for (disk = 'b'; disk <= 'p'; ++disk) {
        fresh_child(MOUNTED);
        assert(publish_mount() && !moves);
        fresh_child(ROOT);
        assert(!publish_mount() && moves == 1 && scan_disk == 100);
        expect_released();
        /* This one is not on the USB bus, so it is no empty list either. */
        sys_path = "/sys/devices/platform/host0/target0";
        fresh_child(ROOT);
        assert(publish_mount() && !moves);
        sys_path = path;
        /* A second drive under an earlier letter changes nothing for the first. */
        fresh_child(ROOT);
        assert(!publish_mount());
        usb_print_mount_t listed = {scan_disk, scan_mount};
        second_disk = 'a';
        assert(disk_sequence() == 7 && usb_media_id(usb_file) == 100);
        assert(usb_media_print_current(&listed, usb_file));
        scan_mount = scan_disk = 0;
        assert(attach(100, false) >= 0 && scan_disk == 100 && !close(volume_fd));
        sequence_text = "101\n";
        assert(!usb_media_id(usb_file) && !usb_media_print_current(&listed, usb_file));
        second_disk = 0;
    }
    fresh_child(ROOT);
    disk = 'a';
    publishing = false;

    /* Detaching never waits for the drive and always replaces the old name. */
    detaches = 0;
    usb_media_unpublish();
    assert(detaches == 1);
    atomic_bool cancel = false;
    usb_print_mount_t receipt;
    assert(usb_media_publish(&cancel, &receipt));
    assert(usb_media_print_current(&receipt, usb_file));
    ++receipt.disk;
    assert(!usb_media_print_current(&receipt, usb_file));
    --receipt.disk;
    ++receipt.mount;
    assert(!usb_media_print_current(&receipt, usb_file));
    assert(detaches == 2 && !publish_pending && open_fds() == fds);
    char dir[] = "./publish-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    assert(!close(open("stale-mount", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    assert(!usb_media_publish(&cancel, &receipt));
    assert(detaches == 3 && !publish_pending && open_fds() == fds);
    assert(!unlink("stale-mount") && !chdir("..") && !rmdir(dir));
    assert(!close(usb_file));
}

/* Imports: a temporary directory stands in for the drive's root. */
static void put(const char *name, const char *data, size_t size)
{
    int fd = open(name, O_CREAT | O_EXCL | O_WRONLY, 0600);
    assert(fd >= 0 && write(fd, data, size) == (ssize_t)size && !close(fd));
}

static void put_text(const char *name, const char *text) { put(name, text, strlen(text)); }

/* wifi.txt moves to held.txt. A link to it, or a copy, takes its name. */
static void swap_link(void)
{
    assert(!rename("wifi.txt", "held.txt") && !symlink("held.txt", "wifi.txt"));
}

static void swap_file(void)
{
    char data[USB_IMPORT_TEXT_MAX];
    int fd = open("wifi.txt", O_RDONLY);
    ssize_t n = fd >= 0 ? read(fd, data, sizeof(data)) : -1;
    assert(n > 0 && !close(fd) && !rename("wifi.txt", "held.txt"));
    put("wifi.txt", data, (size_t)n);
}

/* Every failed or refused import leaves nothing mounted and no descriptor. */
static void expect_unmounted(unsigned fds, bool mounted)
{
    if (mounted)
        expect_released();
    else
        assert(volume_fd == -1);
    assert(!scan_mount && !scan_disk && import_volume == -1 && open_fds() == fds);
}

/* Absent, not FAT, replaced while mounting and already mounted. */
static void fail_mount(int i)
{
    fresh_child(i == 3 ? MOUNTED : ROOT);
    swap_disk = i == 0;
    fail_create = i == 1;
    if (i == 2)
        sequence_text = NULL;
}

static const int mount_failures[] = {
    USB_IMPORT_NO_DRIVE, USB_IMPORT_NO_DRIVE, USB_IMPORT_NO_DRIVE, USB_IMPORT_BUSY
};

static void check_text_import(void)
{
    char dir[] = "./text-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    usb_file = open(".", O_RDONLY | O_DIRECTORY);
    assert(usb_file >= 0);
    import_tree = true;
    unsigned fds = open_fds();
    struct text_reply reply;
    static const char wifi[] = "ssid=Fixture\npassword=fixture key\n";
    put_text("wifi.txt", wifi);
    put_text("eth.txt", "ip=192.0.2.80\n");

    /* Both network files, read whole through a read-only mount. */
    fresh_child(ROOT);
    assert(read_text("wifi.txt", &reply) == USB_IMPORT_OK && reply.length == sizeof(wifi) - 1);
    assert(!memcmp(reply.data, wifi, reply.length));
    expect_unmounted(fds, true);
    fresh_child(ROOT);
    assert(read_text("eth.txt", &reply) == USB_IMPORT_OK && reply.length == 14);
    expect_unmounted(fds, true);

    fresh_child(ROOT);
    unplug_after_open = true;
    assert(read_text("wifi.txt", &reply) == USB_IMPORT_FAILED && !reply.length);
    unplug_after_open = false;
    for (size_t i = 0; i < sizeof(reply.data); ++i)
        assert(!reply.data[i]);
    expect_unmounted(fds, true);

    for (int i = 0; i < 4; ++i) {
        fail_mount(i);
        assert(read_text("wifi.txt", &reply) == mount_failures[i] && !reply.length);
        expect_unmounted(fds, !i);
    }

    /* A drive replaced during the read never passes on its bytes. */
    fresh_child(ROOT);
    swap_after_read = true;
    assert(read_text("wifi.txt", &reply) == USB_IMPORT_FAILED && !reply.length);
    swap_after_read = false;
    for (size_t i = 0; i < sizeof(reply.data); ++i)
        assert(!reply.data[i]);
    expect_unmounted(fds, true);

    /* Exactly the limit, then one byte more. */
    char big[USB_IMPORT_TEXT_MAX + 1];
    memset(big, '#', sizeof(big));
    put("limit.txt", big, USB_IMPORT_TEXT_MAX);
    put("large.txt", big, sizeof(big));
    fresh_child(ROOT);
    assert(read_text("limit.txt", &reply) == USB_IMPORT_OK && reply.length == USB_IMPORT_TEXT_MAX);
    expect_unmounted(fds, true);
    fresh_child(ROOT);
    assert(read_text("large.txt", &reply) == USB_IMPORT_INVALID && !reply.length);
    expect_unmounted(fds, true);

    /* Never a link, even to a file on the drive, nor a FIFO or folder. */
    char secret[PATH_MAX];
    assert(getcwd(secret, sizeof(secret)) && strlen(secret) + 12 < sizeof(secret));
    strcat(secret, "/../secret");
    put_text("../secret", "ssid=outside\n");
    assert(!symlink(secret, "outside.txt") && !symlink("wifi.txt", "inside.txt"));
    assert(!mkfifo("fifo.txt", 0600) && !mkdir("folder.txt", 0700));
    const char *refused[] = {"outside.txt", "inside.txt", "fifo.txt", "folder.txt"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i) {
        fresh_child(ROOT);
        assert(read_text(refused[i], &reply) == USB_IMPORT_INVALID && !reply.length);
        expect_unmounted(fds, true);
    }
    fresh_child(ROOT);
    assert(read_text("absent.txt", &reply) == USB_IMPORT_NO_FILE && !reply.length);
    expect_unmounted(fds, true);

    /* A socket is refused before any open. */
    int unix_socket = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un address = {.sun_family = AF_UNIX, .sun_path = "socket.txt"};
    assert(unix_socket >= 0 && !bind(unix_socket, (struct sockaddr *)&address, sizeof(address)) &&
           !close(unix_socket));
    fresh_child(ROOT);
    assert(read_text("socket.txt", &reply) == USB_IMPORT_INVALID && !reply.length);
    expect_unmounted(fds, true);
    assert(!unlink("socket.txt"));

    /* A name changed after its check: to a link to the same file, or to
     * another file of the same size. Both are refused. */
    for (int i = 0; i < 2; ++i) {
        before_open = i ? swap_file : swap_link;
        fresh_child(ROOT);
        assert(read_text("wifi.txt", &reply) == USB_IMPORT_INVALID && !reply.length);
        assert(!before_open);
        expect_unmounted(fds, true);
        assert(!unlink("wifi.txt") && !rename("held.txt", "wifi.txt"));
    }

    /* A file the mount check places elsewhere is refused. */
    struct stat held;
    assert(!stat("eth.txt", &held));
    foreign_ino = held.st_ino;
    fresh_child(ROOT);
    assert(read_text("eth.txt", &reply) == USB_IMPORT_INVALID && !reply.length);
    expect_unmounted(fds, true);
    foreign_ino = 0;

    /* Only plain names in the root. These never mount anything. */
    const char *names[] = {NULL, "", ".wifi.txt", "../secret", "sub/wifi.txt",
                           "0123456789012345678901234567890123456789012345678901234567890123"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        fresh_child(ROOT);
        assert(read_text(names[i], &reply) == USB_IMPORT_INVALID);
        expect_unmounted(fds, false);
    }

    /* The touchscreen side: one real child each, nothing left running. */
    char text[USB_IMPORT_TEXT_MAX + 1];
    size_t length;
    assert(usb_import_text("wifi.txt", text, sizeof(text), &length) == USB_IMPORT_OK);
    assert(length == sizeof(wifi) - 1 && !strcmp(text, wifi) && !text_pending);
    assert(usb_import_text("inside.txt", text, sizeof(text), &length) == USB_IMPORT_INVALID &&
           !length && !text[0] && !text_pending);
    assert(usb_import_text("absent.txt", text, sizeof(text), &length) == USB_IMPORT_NO_FILE &&
           !text_pending);
    assert(usb_import_text("../secret", text, sizeof(text), &length) == USB_IMPORT_INVALID);
    assert(usb_import_text("wifi.txt", text, USB_IMPORT_TEXT_MAX, &length) == USB_IMPORT_FAILED);
    assert(open_fds() == fds);

    const char *files[] = {"wifi.txt", "eth.txt", "limit.txt", "large.txt", "../secret",
                           "outside.txt", "inside.txt", "fifo.txt"};
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); ++i)
        assert(!unlink(files[i]));
    assert(!rmdir("folder.txt") && !close(usb_file) && !chdir("..") && !rmdir(dir));
    import_tree = false;
}

#define GUID_A "506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9"
#define GUID_B "0e01be8c-e425-4fb1-b4a3-b79f255f1db9"
#define GUID_C "44a029e6-e31b-4c9e-a12f-9282e29a92ff"

static void put_profile(const char *name, const char *guid, int version, const char *labels)
{
    char xml[512];
    int n = snprintf(xml, sizeof(xml), "<fdmmaterial><metadata><GUID>%s</GUID><version>%d</version>"
                     "%s</metadata></fdmmaterial>", guid, version, labels);
    assert(n > 0 && (size_t)n < sizeof(xml));
    put(name, xml, (size_t)n);
}

static const deneb_material_record_t *find_record(const usb_material_import_t *reply, const char *guid)
{
    for (unsigned i = 0; i < reply->count; ++i)
        if (!strcasecmp(reply->records[i].guid, guid))
            return &reply->records[i];
    return NULL;
}

static void check_material_import(void)
{
    char dir[] = "./materials-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    usb_file = open(".", O_RDONLY | O_DIRECTORY);
    assert(usb_file >= 0);
    import_tree = true;
    unsigned fds = open_fds();
    static usb_material_import_t reply;

    /* Labels, aliases by GUID case, the depth limit and ignored names. */
    put_profile("a.xml.fdm_material", GUID_A, 1,
                "<name><brand>Acme</brand><material>PLA</material><color>Red</color></name>");
    assert(!mkdir("sub", 0700) && !mkdir("d1", 0700) && !mkdir("d1/d2", 0700) &&
           !mkdir("d1/d2/d3", 0700) && !mkdir("d1/d2/d3/d4", 0700) && !mkdir("d1/d2/d3/d4/d5", 0700));
    put_profile("sub/upper.fdm_material", "506C9F0D-E3AA-4BD4-B2D2-23E2425B1AA9", 3, "");
    put_profile("sub/b.material", GUID_B, 2,
                "<name><brand>Acme</brand><material>ABS</material><color>Red</color></name><properties>"
                "<diameter>2.85</diameter></properties><settings>"
                "<setting key=\"print temperature\">240</setting></settings>");
    /* The same material for printers with thinner filament */
    put_profile("sub/thin.xml", "33333333-2222-3333-4444-555555555555", 1,
                "<name><brand>Acme</brand><material>ABS</material><color>Red</color></name>"
                "<properties><diameter>1.75</diameter></properties>");
    put_profile("d1/d2/d3/d4/deep.xml", GUID_C, 1, "");
    put_profile("d1/d2/d3/d4/d5/deeper.xml", "11111111-2222-3333-4444-555555555555", 1, "");
    put_profile(".hidden.xml", "22222222-2222-3333-4444-555555555555", 1, "");
    put_text("notes.txt", "not a profile");
    put_text("bad.xml", "<fdmmaterial><GUID>../bad</GUID><version>1</version></fdmmaterial>");
    /* A GUID beyond the importer's 128 KiB read window is refused. */
    static char late[132 * 1024];
    memset(late, ' ', sizeof(late));
    memcpy(late + 129 * 1024, "<GUID>" GUID_C "</GUID><version>9</version>", 69);
    put("late.xml", late, sizeof(late));
    char target[PATH_MAX];
    assert(getcwd(target, sizeof(target)) && strlen(target) + 32 < sizeof(target));
    strcat(target, "/a.xml.fdm_material");
    assert(!symlink(target, "link.xml") && !symlink("sub", "folder.xml") && !mkfifo("fifo.xml", 0600));

    fresh_child(ROOT);
    read_materials(&reply);
    assert(reply.status == USB_IMPORT_OK && reply.count == 3);
    /* bad, late, thin, the file link, the folder link and the FIFO. */
    assert(reply.refused == 6);
    const deneb_material_record_t *a = find_record(&reply, GUID_A);
    assert(a && a->version == 3 && !a->brand[0]);
    assert(find_record(&reply, GUID_B)->version == 2 && find_record(&reply, GUID_C)->version == 1);
    expect_unmounted(fds, true);

    fresh_child(ROOT);
    unplug_after_open = true;
    read_materials(&reply);
    unplug_after_open = false;
    assert(reply.status == USB_IMPORT_FAILED && !reply.count && !reply.refused);
    expect_unmounted(fds, true);

    for (int i = 0; i < 4; ++i) {
        fail_mount(i);
        read_materials(&reply);
        assert(reply.status == mount_failures[i] && !reply.count && !reply.refused);
        expect_unmounted(fds, !i);
    }
    fresh_child(ROOT);
    swap_after_read = true;
    read_materials(&reply);
    swap_after_read = false;
    assert(reply.status == USB_IMPORT_FAILED && !reply.count && !reply.refused);
    expect_unmounted(fds, true);

    /* Through a real child, then saved by the caller with the drive gone. */
    assert(!unlink("link.xml") && !unlink("folder.xml") && !unlink("fifo.xml") &&
           !unlink("bad.xml") && !unlink("late.xml") && !unlink("sub/thin.xml"));
    assert(usb_import_materials(&reply) == USB_IMPORT_OK && reply.count == 3 && !reply.refused);
    assert(!material_pending && open_fds() == fds);
    for (unsigned i = 0; i < reply.count; ++i)
        assert(!deneb_material_catalog_store_record(&reply.records[i], "../catalog"));
    deneb_material_record_t record;
    int catalog = open("../catalog", O_RDONLY | O_DIRECTORY);
    assert(catalog >= 0);
    /* The newer alias wins, with its own spelling. */
    assert(!deneb_material_catalog_read(catalog, "506C9F0D-E3AA-4BD4-B2D2-23E2425B1AA9.json", &record) &&
           record.version == 3);
    assert(!deneb_material_catalog_read(catalog, GUID_B ".json", &record) && record.version == 2);
    assert(!strcmp(record.type, "ABS") && record.print_temp_c == 240);
    assert(!deneb_material_catalog_read(catalog, GUID_C ".json", &record) && !close(catalog));

    /* The store checks each field again. */
    record = reply.records[0];
    record.version = -1;
    assert(deneb_material_catalog_store_record(&record, "../catalog") < 0);
    record = reply.records[0];
    memset(record.guid, 'a', sizeof(record.guid));
    assert(deneb_material_catalog_store_record(&record, "../catalog") < 0);
    record = reply.records[0];
    strcpy(record.guid, "../../escape-0000-0000-0000-000000000000");
    assert(deneb_material_catalog_store_record(&record, "../catalog") < 0);
    record = reply.records[0];
    memset(record.color, 'c', sizeof(record.color));
    assert(deneb_material_catalog_store_record(&record, "../catalog") < 0);
    record = reply.records[0];
    strcpy(record.brand, "Bad\"label");
    strcpy(record.type, "PLA");
    strcpy(record.color, "Red");
    assert(!deneb_material_catalog_store_record(&record, "../catalog"));

    /* The catalog limit, through one reply of the full size. */
    assert(!system("rm -rf -- a.xml.fdm_material sub d1 .hidden.xml notes.txt"));
    assert(!mkdir("many", 0700));
    for (int i = 0; i <= USB_IMPORT_MATERIAL_LIMIT; ++i) {
        char name[48], guid[40];
        snprintf(name, sizeof(name), "many/%03d.xml", i);
        snprintf(guid, sizeof(guid), "%08x-0000-4000-8000-000000000000", i + 1);
        put_profile(name, guid, 1, "");
    }
    assert(usb_import_materials(&reply) == USB_IMPORT_OK);
    assert(reply.count == USB_IMPORT_MATERIAL_LIMIT && reply.refused == 1 && !material_pending);

    /* The entry limit stops the walk and reports it. */
    assert(!mkdir("crowd", 0700));
    for (int i = 0; i < USB_IMPORT_MATERIAL_ENTRIES; ++i) {
        char name[48];
        snprintf(name, sizeof(name), "crowd/%05d", i);
        put_text(name, "");
    }
    fresh_child(ROOT);
    read_materials(&reply);
    assert(reply.status == USB_IMPORT_OK && reply.refused >= 1);
    expect_unmounted(fds, true);
    import_tree = false;
    assert(!close(usb_file) && !chdir(".."));
    char command[160];
    snprintf(command, sizeof(command), "rm -rf -- '%s' catalog", dir + 2);
    assert(!system(command));
}

#define GUID_NEW "50361850-7d30-404d-943e-a3166dc11be2"
#define GUID_JOB "9d9527bf-7087-4f67-9fac-c79bb5816795"

/* The parts are in a hidden folder, which the import skips. */
static void zip(const char *archive, const char *members)
{
    char command[1024];
    int n = snprintf(command, sizeof(command), "cd .parts && \"" DENEB_TEST_CMAKE
                     "\" -E tar cf ../%s --format=zip %s", archive, members);
    assert(n > 0 && (size_t)n < sizeof(command) && !system(command));
}

static void count_member(void *context, const unsigned char *data, size_t size)
{
    assert(data && size);
    ++*(unsigned *)context;
}

static void check_material_archives(void)
{
    char dir[] = "./archives-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    usb_file = open(".", O_RDONLY | O_DIRECTORY);
    assert(usb_file >= 0 && !mkdir(".parts", 0700) && !mkdir(".parts/Materials", 0700) &&
           !mkdir(".parts/3D", 0700));
    import_tree = true;
    unsigned fds = open_fds();
    static usb_material_import_t reply;

    /* All materials of Cura: a new one, two for thinner filament, one of them
     * with a GUID that is not valid, and two that are built in, one of them in a
     * newer version. */
    const deneb_print_profile_material_choice_t *a = deneb_print_profile_builtin_from_guid(GUID_A);
    const deneb_print_profile_material_choice_t *b = deneb_print_profile_builtin_from_guid(GUID_B);
    assert(a && b && !deneb_print_profile_builtin_from_guid(GUID_NEW) &&
           !deneb_print_profile_builtin_from_guid(GUID_JOB));
    put_profile(".parts/new.xml.fdm_material", GUID_NEW, 2,
                "<name><brand>Generic</brand><material>ASA</material><color>Generic</color></name>"
                "<properties><diameter>2.85</diameter></properties>");
    put_profile(".parts/thin.xml.fdm_material", GUID_C, 999,
                "<name><brand>Acme</brand><material>ABS</material><color>Red</color></name>"
                "<properties><diameter>1.75</diameter></properties>");
    put_profile(".parts/typo.xml.fdm_material", "17668dfb-eb1c-46a5-a513-bdb7c06959p3", 5,
                "<properties><diameter>1.75</diameter></properties>");
    put_profile(".parts/same.xml.fdm_material", GUID_A, a->version, "");
    put_profile(".parts/newer.xml.fdm_material", GUID_B, b->version + 1, "");
    put_text(".parts/readme.txt", "not a profile");
    zip("materials.umm", "new.xml.fdm_material thin.xml.fdm_material typo.xml.fdm_material "
        "same.xml.fdm_material newer.xml.fdm_material readme.txt");
    fresh_child(ROOT);
    read_materials(&reply);
    assert(reply.status == USB_IMPORT_OK && reply.count == 2 && !reply.refused);
    const deneb_material_record_t *found = find_record(&reply, GUID_NEW);
    assert(found && found->version == 2 && !strcmp(found->type, "ASA"));
    assert(find_record(&reply, GUID_B)->version == b->version + 1);
    expect_unmounted(fds, true);

    /* A print job has its materials in a folder, where the path can be longer
     * than the reader keeps. Its other parts are no profiles, and FAT names can
     * be in capitals. */
    char path[300], members_of_job[400];
    int length = snprintf(path, sizeof(path), ".parts/Materials/%0238d.fdm_material", 0);
    assert(length > 0 && (size_t)length < sizeof(path));
    put_profile(path, GUID_JOB, 3, "");
    put_text(".parts/3D/model.gcode", "G28\n");
    put_text(".parts/Materials/list.xml", "<list/>");
    snprintf(members_of_job, sizeof(members_of_job), "3D/model.gcode Materials/list.xml %s",
             path + sizeof(".parts/") - 1);
    zip("JOB.UFP", members_of_job);
    assert(usb_import_materials(&reply) == USB_IMPORT_OK && reply.count == 3 && !reply.refused);
    assert(find_record(&reply, GUID_JOB)->version == 3 && !material_pending && open_fds() == fds);

    /* Five failures: a member that is no profile, one that is too large, one that
     * does not match its checksum, a link and a file that is no archive. */
    static char large[DENEB_MATERIAL_PROFILE_MAX + 1];
    memset(large, ' ', sizeof(large));
    memcpy(large, "<GUID>" GUID_C "</GUID><version>9</version>", 69);
    put(".parts/large.fdm_material", large, sizeof(large));
    put_text(".parts/bad.fdm_material", "<GUID>../bad</GUID><version>1</version>");
    zip("bad.umm", "bad.fdm_material large.fdm_material new.xml.fdm_material");
    put_text("text.umm", "This is not an archive, but it is long enough for one.");
    assert(!symlink("materials.umm", "link.umm"));
    static unsigned char bytes[8192];
    zip("damaged.umm", "same.xml.fdm_material");
    int fd = open("damaged.umm", O_RDWR | O_CLOEXEC);
    ssize_t held = read(fd, bytes, sizeof(bytes));
    ssize_t entry = 0;
    while (entry < held - 46 && memcmp(bytes + entry, "PK\1\2", 4))
        ++entry;
    bytes[entry + 16] ^= 1;
    assert(entry < held - 46 && pwrite(fd, bytes + entry + 16, 1, entry + 16) == 1 && !close(fd));
    fresh_child(ROOT);
    read_materials(&reply);
    assert(reply.status == USB_IMPORT_OK && reply.count == 3 && reply.refused == 5);
    expect_unmounted(fds, true);

    /* A directory that is cut off keeps what came before it. The limit counts
     * every entry, also those that are no profile. */
    fd = open("materials.umm", O_RDWR | O_CLOEXEC);
    struct stat st;
    assert(fd >= 0 && !fstat(fd, &st));
    unsigned entries = 5, members = 0;
    assert(deneb_print_job_file_read_archive(fd, ".fdm_material", DENEB_MATERIAL_PROFILE_MAX,
                                             &entries, count_member, &members) == -1);
    assert(!entries && members == 5);
    entries = 6;
    members = 0;
    assert(!deneb_print_job_file_read_archive(fd, ".fdm_material", DENEB_MATERIAL_PROFILE_MAX,
                                              &entries, count_member, &members));
    assert(!entries && members == 5);
    assert(st.st_size < (off_t)sizeof(bytes) && pread(fd, bytes, sizeof(bytes), 0) == st.st_size);
    off_t last = st.st_size;
    while (last-- && memcmp(bytes + last, "PK\1\2", 4))
        ;
    assert(last > 0 && pwrite(fd, "XX", 2, last) == 2);
    entries = 7;
    members = 0;
    assert(deneb_print_job_file_read_archive(fd, ".fdm_material", DENEB_MATERIAL_PROFILE_MAX,
                                             &entries, count_member, &members) == -1);
    assert(members == 5 && !close(fd));

    import_tree = false;
    assert(!close(usb_file) && !chdir(".."));
    char command[160];
    snprintf(command, sizeof(command), "rm -rf -- '%s'", dir + 2);
    assert(!system(command));
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--usb-identity")) {
        identity_fixture = true;
        disk = 'b';
        /* A cold start: the program is not ready to answer yet. */
        while (!access("cold-start", F_OK))
            usleep(1000);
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
        if (publishing && !access("stale-mount", F_OK))
            mount_table = MOUNTED;
        return writable ? usb_export_child(argv[2]) : usb_publish_child();
    }
    if ((argc == 3 && !strcmp(argv[1], "--usb-read")) ||
        (argc == 2 && !strcmp(argv[1], "--usb-materials"))) {
        FILE *device = tmpfile();
        assert(device);
        partition_file = fileno(device);
        usb_file = open(".", O_RDONLY | O_DIRECTORY);
        import_tree = true;
        return argc == 3 ? usb_text_child(argv[2]) : usb_materials_child();
    }
    check_identity_timeout();
    char path[128];
    FILE *device = tmpfile(), *other = tmpfile();
    assert(device && other);
    partition_file = fileno(device);
    usb_file = open(".", O_RDONLY | O_DIRECTORY);
    assert(usb_file >= 0);
    assert(disk_sequence() == 100 && !usb_media_id(-1) && !usb_media_id(usb_file));
    check_hidden(fileno(other));
    assert(partition_fd == -1);
    const char *good = sys_path;
    sys_path = "/sys/devices/platform/host0/target0";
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
    mount_table = ROOT "3 1 8:17 / /other ro - vfat /dev/sdb1 ro\n";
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
    check_text_import();
    check_material_import();
    check_material_archives();
    assert(!fclose(device));
}
