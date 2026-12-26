/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include "job_control.h"

/* No privileges, mounts or real devices. Simulate the kernel's st_dev only
 * for the fixture data directory. Keep all production validation in place. */
static int fixture_stat(int fd, struct stat *st);
static int fixture_sync(int fd);
static int fixture_current(int fd, const char *name, struct stat *st, int flags);
static int fixture_link(int from, const char *name, int to, const char *target, int flags);
static ssize_t fixture_read(int fd, void *buf, size_t size);
static int fixture_SYS_pidfd_open(pid_t pid, unsigned flags)
{
    return syscall(SYS_pidfd_open, pid, flags);
}
static int fixture_SYS_close_range(unsigned from, unsigned to, unsigned flags)
{
    return syscall(SYS_close_range, from, to, flags);
}
static int fixture_SYS_umount2(const char *path, int flags);
static int fixture_SYS_open_tree(int fd, const char *path, unsigned flags);
static int fixture_SYS_statx(int fd, const char *path, int flags, unsigned mask, void *result);
static int fixture_unmount(const char *path, int flags);
static int fixture_SYS_fsopen(const char *type, unsigned flags);
static int fixture_SYS_fsconfig(int fd, int cmd, const char *key, const char *value, int aux);
static int fixture_SYS_fsmount(int fd, unsigned flags, unsigned attr);
static int fixture_SYS_move_mount(int from, const char *src, int to, const char *dst, unsigned flags);
#define syscall(name, ...) fixture_##name(__VA_ARGS__)
#define DENEB_IMAGE_BOOT
#define DENEB_SD_FORMAT_FIXTURE
#define DENEB_SD_FORMAT_BACKEND confirmed_backend
/* A loaded host can run a reader or the device process late. These limits
 * are long enough for that, and short enough to test their ends. */
#define MARKER_CHECK_MS 250
#define DENEB_SD_SCAN_TIMEOUT_MS 300
#define DENEB_SD_ROOT "."
#define read fixture_read
#define fstat fixture_stat
#define fstatat fixture_current
#define fsync fixture_sync
#define linkat fixture_link
#include "../../common/print/sd_card.c"
#define umount2 fixture_unmount
#undef read
#undef linkat
#undef fsync
#undef fstatat

/* The formatter owns its device descriptions in a separate process. */
static struct {
    atomic_int refreshes, reads, formatted;
    atomic_bool hold_scan, scanning, stalled, release;
} *io_test;
static enum {
    NO_STALL, SCAN, BEFORE_TABLE, VERIFY_TABLE, WRITE_TABLE, FLUSH_TABLE, AFTER_TABLE, CLOSE_DISK,
    CLOSE_PIN, NO_FREE_FDS, FLUSH_VOLUME, WRITE_MARK, FLUSH_MARK
} stall;

static void stall_device(void)
{
    alarm(5);
    atomic_store(&io_test->stalled, true);
    while (!atomic_load(&io_test->release))
        usleep(1000);
    alarm(0);
}

/* Set in the device process by its latest write to the whole disk. */
static bool marking;

static ssize_t format_pwrite(int fd, const void *buf, size_t size, off_t offset)
{
    marking = offset == 7;
    if ((stall == WRITE_TABLE && !offset) || (stall == WRITE_MARK && marking))
        stall_device();
    return pwrite(fd, buf, size, offset);
}

/* Stand in for mke2fs in its child. Record which verified partition it
 * was given on fd 3, so a flush can prove it follows filesystem creation. */
static int format_mkfs(const char *path, char *const argv[], char *const envp[])
{
    (void)path;
    (void)argv;
    (void)envp;
    struct stat st;
    if (fixture_stat(3, &st) || !S_ISBLK(st.st_mode) ||
        (minor(st.st_rdev) != 1 && minor(st.st_rdev) != 2))
        _exit(1);
    atomic_fetch_or(&io_test->formatted, 1 << minor(st.st_rdev));
    _exit(0);
}

static int format_sync(int fd)
{
    struct stat st;
    bool partition = !fixture_stat(fd, &st) && S_ISBLK(st.st_mode) && minor(st.st_rdev);
    assert(!partition || (atomic_load(&io_test->formatted) & (1 << minor(st.st_rdev))));
    if (stall == FLUSH_TABLE || (stall == FLUSH_MARK && marking) ||
        (stall == FLUSH_VOLUME && partition))
        stall_device();
    /* Only a stall chosen by the test may outlast a request. A flush of
     * the host filesystem can take longer than DENEB_MKFS_TIMEOUT_MS and
     * would end setup at an earlier step, before the stall under test.
     * The fixture files are only read back, so check the descriptor. */
    return fcntl(fd, F_GETFL) < 0 ? -1 : 0;
}

static int format_close(int fd)
{
    struct stat st;
    if (stall >= CLOSE_DISK && stall <= NO_FREE_FDS &&
        !fixture_stat(fd, &st) && S_ISBLK(st.st_mode) && !minor(st.st_rdev) &&
        (fcntl(fd, F_GETFL) & O_ACCMODE) == (stall >= CLOSE_PIN ? O_RDONLY : O_RDWR))
        stall_device();
    return close(fd);
}

#define DENEB_MKFS_TIMEOUT_MS 300
/* Exercise the Linux claim, scan, table writer and filesystem requests on
 * regular files, with a stand-in for mke2fs. Mounts use the in-process model. */
static int block_ioctl(int fd, unsigned long request, ...);
static deneb_sd_state_t short_scan(int fd, uint64_t bytes, int channel);
#define ioctl block_ioctl
#define fstat fixture_stat
#define fsync format_sync
#define pwrite format_pwrite
#define execve format_mkfs
#define close format_close
#define inspect_bytes short_scan
#define scan_timeout(sectors) ((void)(sectors), DENEB_SD_SCAN_TIMEOUT_MS)
#include "../../common/print/sd_card_ext4.h"
#undef scan_timeout
#undef inspect_bytes
#undef close
#undef execve
#undef pwrite
#undef fsync
#undef fstat
#undef ioctl

#define P1 SD_SYS "/mmcblk0p1"
#define P2 SD_SYS "/mmcblk0p2"
#define CID SD_SYS "/device/cid"

#undef syscall
#undef umount2
#undef fstat

static int swap_during_write;
static int competing_writer;
static dev_t mounted;
static int fake_disk;
static int stalled_read = -1;
static bool broken_read;
static _Thread_local int disk_fd = -1;
/* Each reader reaching the simulated card records its PID. A nonzero
 * gate stalls every such reader until the simulated card recovers. */
static atomic_int *marker_gate, *marker_reads;
/* Start a hold at this read of the disk sequence, counted down to 0. */
static int hold_at_sequence;
static deneb_sd_lease_t late_hold = DENEB_SD_LEASE_INIT;
static unsigned candidate;
static unsigned tried[2];
static int swap_on_mount, wrong_device;
static dev_t logs;
static const char *volume_path[] = {NULL, "./volume1", "./volume2"};

static void put(const char *path, const char *text);
static void start_late_hold(int fd)
{
    struct stat opened, sequence;
    if (fstat(fd, &opened) || stat(SD_SYS "/diskseq", &sequence) ||
        opened.st_ino != sequence.st_ino || --hold_at_sequence)
        return;
    put(SD_DEVICE, "ordinary");
    while (deneb_sd_acquire_ready(&late_hold))
        usleep(1000);
}

static ssize_t fixture_read(int fd, void *buf, size_t size)
{
    if (hold_at_sequence && size == sizeof(field_t))
        start_late_hold(fd);
    if (fd == disk_fd && size == 8)
        atomic_fetch_add(marker_reads, 1);
    if (fd == disk_fd && size == 8 && atomic_load(marker_gate)) {
        atomic_store(marker_gate, getpid());
        alarm(4);
        while (atomic_load(marker_gate))
            usleep(1000);
        alarm(0);
        memcpy(buf, "ordinary", 8);
        return 8;
    }
    if (fd == disk_fd && size == 8 && broken_read) {
        errno = EIO;
        return -1;
    }
    if (fd == disk_fd && stalled_read >= 0)
        return read(stalled_read, buf, size);
    if (fd == disk_fd && stall == SCAN && size == 16384) {
        if (++io_test->reads == 1)
            stall_device();
        memset(buf, 0, size);
        return size;
    }
    return read(fd, buf, size);
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}

static void identity(const char *path, char digit)
{
    char text[34];
    memset(text, digit, 32);
    text[32] = '\n';
    text[33] = '\0';
    put(path, text);
}

static int fixture_stat(int fd, struct stat *st)
{
    int result = fstat(fd, st);
    struct stat data;
    if (!result && fake_disk && S_ISREG(st->st_mode) &&
        !stat(SD_DEVICE, &data) && st->st_ino == data.st_ino) {
        st->st_mode = S_IFBLK | 0600;
        st->st_rdev = makedev(179, 0);
        disk_fd = fd;
    }
    if (!result && mounted && S_ISDIR(st->st_mode) &&
        !stat(SD_DATA, &data) && st->st_ino == data.st_ino)
        st->st_dev = mounted;
    const char *devices[] = {NULL, SD_DEVICE "p1", SD_DEVICE "p2"};
    const char *folders[] = {"", "/deneb-uploads", "/deneb-logs"};
    for (unsigned i = 1; !result && i <= 2; ++i) {
        if (S_ISREG(st->st_mode) && !stat(devices[i], &data) && st->st_ino == data.st_ino) {
            st->st_mode = S_IFBLK | 0600;
            st->st_rdev = makedev(179, wrong_device ? 9 : i);
        }
        if (S_ISDIR(st->st_mode) && !access(devices[i], F_OK)) {
            const char *root = mounted == makedev(179, i) ? SD_DATA : volume_path[i];
            for (unsigned j = 0; j < 3; ++j) {
                char path[128];
                snprintf(path, sizeof(path), "%s%s", root, folders[j]);
                if (!lstat(path, &data) && st->st_ino == data.st_ino)
                    st->st_dev = makedev(179, i);
            }
        }
    }
    if (!result && logs && !lstat(SD_DATA "/deneb-logs", &data) && data.st_ino == st->st_ino)
        st->st_dev = logs;
    return result;
}

/* Every mount syscall is substituted at compile time. Moving the fixture
 * tree into an empty directory simulates publication of a detached mount. */
static bool fat_only, fat, masked, dirs_masked;
static int fixture_SYS_fsopen(const char *type, unsigned flags)
{
    assert(flags == FSOPEN_CLOEXEC && deneb_background_action_running(SD_LOCK));
    assert(!strcmp(type, "ext4") || !strcmp(type, "vfat"));
    fat = !strcmp(type, "vfat");
    masked = dirs_masked = false;
    if (fat_only && !fat)
        return -1;
    return open(".", O_DIRECTORY | O_RDONLY);
}

static int fixture_SYS_fsconfig(int fd, int cmd, const char *key, const char *value, int aux)
{
    assert(fd >= 0 && aux == 0);
    if (cmd == FSCONFIG_CMD_CREATE) {
        assert(!key && !value && masked == fat && dirs_masked == fat);
        return 0;
    }
    if (cmd == FSCONFIG_SET_STRING && !strcmp(key, "fmask")) {
        assert(fat && !masked && !strcmp(value, "0177"));
        masked = true;
        return 0;
    }
    if (cmd == FSCONFIG_SET_STRING && !strcmp(key, "dmask")) {
        assert(fat && !dirs_masked && !strcmp(value, "0077"));
        dirs_masked = true;
        return 0;
    }
    assert(cmd == FSCONFIG_SET_STRING && !strcmp(key, "source"));
    int block;
    struct stat st;
    assert(sscanf(value, "/proc/self/fd/%d", &block) == 1);
    assert(!fixture_stat(block, &st) && S_ISBLK(st.st_mode));
    candidate = minor(st.st_rdev);
    assert(candidate == 1 || candidate == 2);
    tried[candidate - 1]++;
    return 0;
}

static int fixture_SYS_fsmount(int fd, unsigned flags, unsigned attr)
{
    assert(fd >= 0 && flags == FSMOUNT_CLOEXEC);
    assert(attr == (MOUNT_ATTR_NODEV | MOUNT_ATTR_NOEXEC |
                    MOUNT_ATTR_NOSUID | MOUNT_ATTR_NOSYMFOLLOW));
    if (swap_on_mount)
        identity(CID, 'c');
    return open(volume_path[candidate], O_DIRECTORY | O_PATH);
}

static int fixture_SYS_move_mount(int from, const char *src, int to, const char *dst, unsigned flags)
{
    assert(from >= 0 && to >= 0 && !*src && !*dst);
    assert(flags == (MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH));
    struct stat st, target;
    assert(!fstat(from, &st) && !fstat(to, &target));
    unsigned part = 0;
    for (unsigned i = 1; i <= 2; ++i) {
        struct stat volume;
        if (!stat(volume_path[i], &volume) && st.st_ino == volume.st_ino)
            part = i;
    }
    assert(part);
    if (mounted) {
        assert(mounted == makedev(179, 2) && part == 1 && !logs);
        assert(!stat(SD_DATA "/deneb-logs", &st) && st.st_ino == target.st_ino);
        assert(!rename(volume_path[1], SD_DATA "/deneb-logs"));
        logs = makedev(179, 1);
    } else {
        assert(!stat(SD_DATA, &st) && st.st_ino == target.st_ino);
        assert(!rename(volume_path[part], SD_DATA));
        mounted = makedev(179, part);
    }
    return 0;
}

static int fixture_SYS_umount2(const char *path, int flags)
{
    struct stat pinned, current;
    assert(flags == MNT_DETACH && mounted);
    assert(!stat(path, &pinned) && !stat(SD_DATA, &current));
    assert(pinned.st_ino == current.st_ino && pinned.st_dev == current.st_dev);
    if (logs) {
        assert(!rename(SD_DATA "/deneb-logs", volume_path[1]));
        assert(!mkdir(SD_DATA "/deneb-logs", 0700));
        logs = 0;
    }
    assert(!rename(SD_DATA, volume_path[minor(mounted) % 8]) && !mkdir(SD_DATA, 0700));
    mounted = 0;
    return 0;
}

static int fixture_current(int fd, const char *name, struct stat *st, int flags)
{
    int result = fstatat(fd, name, st, flags);
    struct stat root;
    if (!result && mounted && !stat(SD_DATA, &root) && root.st_ino == st->st_ino)
        st->st_dev = mounted;
    return result;
}

static int fixture_sync(int fd)
{
    if (swap_during_write) {
        swap_during_write = 0;
        identity(CID, 'b');
    }
    return fsync(fd);
}

static int fixture_link(int from, const char *name, int to, const char *target, int flags)
{
    if (competing_writer) {
        competing_writer = 0;
        identity(SD_RECEIPT, 'b');
    }
    return linkat(from, name, to, target, flags);
}

/* A reader records its PID when it reaches the simulated card. Its caller
 * stops waiting on its own clock, and the host may run the reader late.
 * Wait until it has arrived; the caller's alarm bounds the wait. */
static pid_t await_marker_reader(void)
{
    pid_t reader;
    while ((reader = atomic_load(marker_gate)) < 0)
        usleep(1000);
    return reader;
}

/* The same for a caller of its own that gave up. A late worker drops such a
 * request without a reader, so ask again until one has arrived. */
static pid_t hold_marker_reader(void)
{
    pid_t reader;
    while ((reader = atomic_load(marker_gate)) < 0) {
        assert(layout_marker(makedev(179, 0)) == MARKER_UNKNOWN);
        usleep(1000);
    }
    return reader;
}

static void check_marker_exit(void)
{
    /* Reap the probe ourselves after its caller exits. It must not keep
     * the caller's output pipe open while waiting for the card. */
    assert(!prctl(PR_SET_CHILD_SUBREAPER, 1));
    int output[2], status;
    assert(!pipe2(output, O_NONBLOCK));
    atomic_store(marker_gate, -1);
    alarm(20);
    pid_t caller = fork();
    assert(caller >= 0);
    if (!caller) {
        assert(layout_marker(makedev(179, 0)) == MARKER_UNKNOWN);
        assert(hold_marker_reader() > 0);
        _exit(0);
    }
    assert(!close(output[1]));
    assert(waitpid(caller, &status, 0) == caller && WIFEXITED(status) && !WEXITSTATUS(status));
    pid_t reader = await_marker_reader();
    assert(reader > 0 && waitpid(reader, NULL, WNOHANG) == 0);
    char byte;
    assert(read(output[0], &byte, 1) == 0 && !close(output[0]));
    /* A fresh status command has no in-process record of the orphan.
     * It must fail closed without starting another read on the same card. */
    pid_t retry = fork();
    assert(retry >= 0);
    if (!retry)
        _exit(layout_marker(makedev(179, 0)) == MARKER_UNKNOWN ? 0 : 1);
    assert(waitpid(retry, &status, 0) == retry && WIFEXITED(status) && !WEXITSTATUS(status));
    pid_t last = atomic_exchange(marker_gate, 0);
    assert(waitpid(reader, &status, 0) == reader && WIFEXITED(status));
    if (last != reader)
        waitpid(last, NULL, 0);
    assert(last == reader);
    assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);

    /* Once the original child exits, the next command reads the card. */
    pid_t recovered = fork();
    assert(recovered >= 0);
    if (!recovered)
        _exit(layout_marker(makedev(179, 0)) == 0 ? 0 : 1);
    assert(waitpid(recovered, &status, 0) == recovered && WIFEXITED(status) && !WEXITSTATUS(status));
    alarm(0);
    assert(!prctl(PR_SET_CHILD_SUBREAPER, 0));
}

static void check_scan(void)
{
    int fd = open(SD_DEVICE, O_CREAT | O_RDWR, 0600);
    assert(fd >= 0 && !ftruncate(fd, 32769));
    assert(inspect_bytes(fd, 32769, -1) == DENEB_SD_EMPTY);
    assert(!lseek(fd, 0, SEEK_SET));
    assert(inspect_bytes(fd, 32770, -1) == DENEB_SD_UNKNOWN);
    assert(pwrite(fd, "x", 1, 32768) == 1);
    assert(!lseek(fd, 0, SEEK_SET));
    assert(inspect_bytes(fd, 32769, -1) == DENEB_SD_NO_VOLUME);
    /* Use a single synthetic sector. No actual block device is opened. */
    assert(!ftruncate(fd, 512) && !close(fd));
    assert(!mkdir("./scan", 0700));
    put("./scan/dev", "179:0");
    int dir = open("./scan", O_DIRECTORY | O_RDONLY);
    assert(dir >= 0);
    fake_disk = 1;
    check_marker_exit();
    deneb_sd_state_t state = check_blank(dir, 1);
    assert(state == DENEB_SD_EMPTY);
    deneb_sd_layout_t layout;
    deneb_sd_info_t info = {.sectors = 7812500};
    assert(deneb_sd_preview(state, &info, &layout));
    assert(layout.log_start == 2048 && layout.log_sectors * 512 == 1073741824);
    assert(layout.data_start == layout.log_start + layout.log_sectors);
    assert(layout.data_start + layout.data_sectors == info.sectors);
    info.sectors = 31250001;
    assert(deneb_sd_preview(state, &info, &layout));
    assert(layout.data_start + layout.data_sectors == info.sectors);
    assert(!deneb_sd_preview(DENEB_SD_UNKNOWN, &info, &layout));
    assert(!layout.log_start && !layout.data_sectors);
    assert(!deneb_sd_preview(DENEB_SD_NO_VOLUME, &info, &layout));
    assert(!deneb_sd_preview(DENEB_SD_CHANGED, &info, &layout));
    info.partitions = 1;
    assert(!deneb_sd_preview(state, &info, &layout));
    info.partitions = 0;
    info.sectors = 7812499;
    assert(!deneb_sd_preview(state, &info, &layout));
    info.sectors = UINT64_C(1) << 32;
    assert(!deneb_sd_preview(state, &info, &layout));
    int stall[2];
    assert(!pipe(stall));
    stalled_read = stall[0];
    struct timespec start, end;
    assert(!clock_gettime(CLOCK_MONOTONIC, &start));
    alarm(5);
    assert(check_blank(dir, 1) == DENEB_SD_UNKNOWN);
    alarm(0);
    assert(!clock_gettime(CLOCK_MONOTONIC, &end));
    long elapsed = (end.tv_sec - start.tv_sec) * 1000L +
                   (end.tv_nsec - start.tv_nsec) / 1000000L;
    assert(elapsed >= DENEB_SD_SCAN_TIMEOUT_MS - 1 && elapsed < 3000);
    assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    stalled_read = -1;
    assert(scan_timeout(8388608) == 1054000);
    assert(scan_timeout(UINT32_MAX) == 7200000);
    assert(!close(stall[0]) && !close(stall[1]) && !close(dir));
    fake_disk = 0;
}

static uint32_t le_sector(const unsigned char *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void check_mkfs_wait(void)
{
    assert(format_io_idle() && !finish_mkfs(-1));
    alarm(5);
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        for (;;) pause();
    }
    pending_format_io = child;
    assert(!format_io_idle());
    pending_format_io = 0;
    struct timespec start, end;
    assert(!clock_gettime(CLOCK_MONOTONIC, &start));
    assert(!finish_mkfs(child));
    assert(!clock_gettime(CLOCK_MONOTONIC, &end));
    long elapsed = (end.tv_sec - start.tv_sec) * 1000L +
                   (end.tv_nsec - start.tv_nsec) / 1000000L;
    assert(elapsed >= DENEB_MKFS_TIMEOUT_MS - 1 && elapsed < 3000);
    assert(format_io_idle() && waitpid(child, NULL, WNOHANG) == -1 && errno == ECHILD);
    for (int result = 1; result >= 0; --result) {
        child = fork();
        assert(child >= 0);
        if (!child)
            _exit(result);
        assert(finish_mkfs(child) == !result);
        assert(format_io_idle());
    }
    alarm(0);
}

static void check_partition_table(void)
{
    int fd = open("fixture.mbr", O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0);
    deneb_sd_info_t info = {.sectors = 31250001};
    deneb_sd_layout_t layout;
    assert(plan_layout(&info, &layout));
    assert(!verify_block(fd, makedev(179, 0), 12, info.sectors));
    assert(write_layout(fd, &layout));
    unsigned char sector[513];
    assert(pread(fd, sector, sizeof(sector), 0) == 512);
    assert(!memcmp(sector, "DENEBSD!", 8));
    assert(sector[510] == 0x55 && sector[511] == 0xaa);
    assert(sector[450] == 0x83 && sector[466] == 0x83);
    assert(le_sector(sector + 454) == 2048 && le_sector(sector + 458) == 2097152);
    assert(le_sector(sector + 470) == 2099200 && le_sector(sector + 474) == 29150801);
    for (int i = 478; i < 510; ++i)
        assert(!sector[i]);
    int ro = open("fixture.mbr", O_RDONLY);
    assert(ro >= 0 && !write_layout(ro, &layout) && !close(ro));
    assert(!close(fd));
}

static void check_inventory(void)
{
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_MISSING);
    deneb_sd_lease_t background = DENEB_SD_LEASE_INIT;
    assert(deneb_sd_acquire_ready(&background) == DENEB_SD_LEASE_ABSENT);
    assert(deneb_sd_acquire(&(deneb_sd_lease_t)DENEB_SD_LEASE_INIT) < 0);
    assert(!mkdir("./sys/devices", 0700));
    assert(!mkdir("./sys/devices/mmcblk0", 0700));
    assert(!symlink("../../devices/mmcblk0", SD_SYS));
    assert(!mkdir(SD_SYS "/device", 0700));
    put(SD_SYS "/device/type", "MMC\n");
    put(SD_SYS "/dev", "179:0\n");
    put(SD_SYS "/size", "7812500\n");
    put(SD_SYS "/ro", "0\n");
    identity(CID, 'a');
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    assert(deneb_sd_acquire_ready(&background) == DENEB_SD_LEASE_UNAVAILABLE);
    assert(background.lock == -1 && background.volume == -1);
    put(SD_SYS "/device/type", "SD\n");
    put(SD_SYS "/size", "7812499\n");
    assert(deneb_sd_prepare() == DENEB_SD_TOO_SMALL);
    assert(deneb_sd_acquire_ready(&background) == DENEB_SD_LEASE_UNAVAILABLE);
    put(SD_SYS "/size", "7812500x\n");
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    put(SD_SYS "/size", "18446744073709551616\n");
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    put(SD_SYS "/size", "7812500\n");
    identity(CID, '0');
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    identity(CID, 'g');
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    identity(CID, 'a');
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME);
    assert(deneb_sd_acquire_ready(&background) == DENEB_SD_LEASE_UNAVAILABLE);
    assert(deneb_sd_inspect(NULL, true) == DENEB_SD_UNKNOWN); /* regular file */
    put(SD_SYS "/ro", "1");
    assert(deneb_sd_prepare() == DENEB_SD_READ_ONLY);
    put(SD_SYS "/ro", "0");

    assert(!mkdir(P1, 0700));
    assert(!symlink("../../devices/mmcblk0/mmcblk0p1", SD_SYS "p1"));
    put(P1 "/partition", "1\n");
    put(P1 "/dev", "179:1\n");
    put(P1 "/ro", "0\n");
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME);
    put(P1 "/dev", "179:0");
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    put(P1 "/dev", "179:1");
    assert(!mkdir(P2, 0700));
    assert(!symlink("../../devices/mmcblk0/mmcblk0p2", SD_SYS "p2"));
    put(P2 "/partition", "2\n");
    put(P2 "/dev", "179:2\n");
    put(P2 "/ro", "0\n");
    mounted = makedev(179, 2);
    assert(!symlink(".", SD_SPOOL));
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME);
    assert(!unlink(SD_SPOOL));
    assert(!mkdir(SD_SPOOL, 0700));
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME); /* other device */
    assert(!rmdir(SD_SPOOL));
    put(P2 "/ro", "1");
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME);
    put(P2 "/ro", "0");
    put(P2 "/partition", "3");
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    put(P2 "/partition", "2");
    assert(!unlink(SD_SYS "p2"));
    assert(!symlink("../../devices/mmcblk0/mmcblk0p1", SD_SYS "p2"));
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    assert(!unlink(SD_SYS "p2"));
    assert(!symlink("../../devices/mmcblk0/mmcblk0p2", SD_SYS "p2"));
    deneb_sd_info_t info;
    fake_disk = 1;
    assert(deneb_sd_inspect(&info, true) == DENEB_SD_FIRST_USE);
    assert(info.partitions == 2 && info.data_partition == 2 && info.sectors == 7812500);
    fake_disk = 0;
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN); /* cannot verify the marker */
    assert(access(SD_RECEIPT, F_OK) < 0);
}

static void check_acceptance(void)
{
    fake_disk = 1;
    deneb_sd_lease_t background = DENEB_SD_LEASE_INIT;
    /* Naming the state is not the acceptance: nothing is enrolled. */
    assert(deneb_sd_report() == DENEB_SD_FIRST_USE);
    assert(deneb_sd_acquire_ready(&background) == DENEB_SD_LEASE_UNAVAILABLE);
    assert(background.volume == -1 && background.lock == -1);
    assert(access(SD_RECEIPT, F_OK) < 0);
    swap_during_write = 1;
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    assert(access(SD_RECEIPT, F_OK) < 0);
    identity(CID, 'a');
    competing_writer = 1;
    assert(deneb_sd_prepare() == DENEB_SD_CHANGED);
    assert(deneb_sd_acquire(&(deneb_sd_lease_t)DENEB_SD_LEASE_INIT) < 0);
    assert(!unlink(SD_RECEIPT));
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    struct stat st;
    assert(!stat(SD_RECEIPT, &st) && st.st_size == 32 && !(st.st_mode & 077));
    int pin = deneb_sd_pin_approval();
    assert(pin >= 0 && deneb_sd_approval_current(pin));
    const char *invalid[] = {"", "bad", "00000000000000000000000000000000",
                             "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF",
                             "aaaaaaaaxaaaaaaaaaaaaaaaaaaaaaaa", "a\nb"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        put(SD_RECEIPT, invalid[i]);
        assert(deneb_sd_pin_approval() < 0 && !deneb_sd_approval_current(pin));
    }
    identity(SD_RECEIPT, 'a');
    assert(deneb_sd_approval_current(pin));
    assert(!unlink(SD_RECEIPT) && deneb_sd_prepare() == DENEB_SD_READY);
    assert(!deneb_sd_approval_current(pin) && !close(pin));
    put(SD_SYS "/ro", "1");
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_READ_ONLY);
    assert(deneb_sd_acquire_ready(&background) == DENEB_SD_LEASE_READ_ONLY);
    assert(background.volume == -1 && background.lock == -1);
    put(SD_SYS "/ro", "0");
    assert(!deneb_sd_acquire_ready(&background));
    assert(deneb_sd_lease_current(&background));
    identity(CID, 'b');
    assert(!deneb_sd_lease_current(&background));
    identity(CID, 'a');
    deneb_sd_release(&background);
    assert(!deneb_sd_lease_current(&background));
    identity(CID, 'A');
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    identity(CID, 'b');
    assert(deneb_sd_prepare() == DENEB_SD_CHANGED);
    assert(deneb_sd_report() == DENEB_SD_CHANGED);
    assert(deneb_sd_acquire_ready(&background) == DENEB_SD_LEASE_UNAVAILABLE);
    assert(deneb_sd_acquire(&(deneb_sd_lease_t)DENEB_SD_LEASE_INIT) < 0);
    identity(CID, 'a');
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    const mode_t insecure[] = {0644, 0640, 0604, 0610, 0601, 0666};
    for (size_t i = 0; i < sizeof(insecure) / sizeof(insecure[0]); ++i) {
        assert(!chmod(SD_RECEIPT, insecure[i]));
        assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
        assert(deneb_sd_acquire(&(deneb_sd_lease_t)DENEB_SD_LEASE_INIT) < 0);
    }
    assert(!chmod(SD_RECEIPT, 0600));
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    assert(!unlink(SD_RECEIPT));
    assert(!symlink("../../sys/class/block/mmcblk0/device/cid", SD_RECEIPT));
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    assert(!unlink(SD_RECEIPT));
    put(SD_RECEIPT, "bad");
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    assert(!unlink(SD_RECEIPT));
}

/* The fixture never touches the system thumbnail. */
void __wrap_deneb_print_job_file_clear_active_thumbnail(void) {}

static int admission_pipe[2], read_ready[2];
static atomic_size_t stall_size;
ssize_t __real_pread(int fd, void *buf, size_t size, off_t offset);
ssize_t __wrap_pread(int fd, void *buf, size_t size, off_t offset)
{
    if (size && size == atomic_load(&stall_size)) {
        atomic_store(&stall_size, 0);
        assert(write(read_ready[1], "x", 1) == 1);
        return read(admission_pipe[0], buf, size);
    }
    return __real_pread(fd, buf, size, offset);
}

static int accept_small(deneb_print_service_t *svc, const deneb_command_t *cmd,
                        char *reply, size_t size)
{
    int rc = deneb_job_control_accept(svc, cmd, reply, size);
    while (svc->job_check) {
        usleep(1000);
        rc = deneb_print_service_poll_job(svc);
        if (rc < 0)
            snprintf(reply, size, "%s", svc->status.error.detail);
    }
    return rc;
}

static void stop_during_read(deneb_print_service_t *svc, const deneb_command_t *cmd,
                             size_t read_size)
{
    char reply[128], ready;
    assert(!pipe(admission_pipe) && !pipe(read_ready));
    atomic_store(&stall_size, read_size);
    while (deneb_job_control_accept(svc, cmd, reply, sizeof(reply))) {
        assert(strstr(reply, "previous file check still stopping"));
        usleep(1000);
    }
    assert(svc->job_check);
    assert(read(read_ready[0], &ready, 1) == 1 && deneb_background_action_running(SD_LOCK));
    assert(!deneb_job_control_abort(svc, reply, sizeof(reply)));
    /* No data or EOF arrives before cancellation releases the card. */
    while (deneb_background_action_running(SD_LOCK))
        usleep(1000);
    assert(!close(admission_pipe[0]) && !close(admission_pipe[1]));
    assert(!close(read_ready[0]) && !close(read_ready[1]));
    assert(!svc->flow.sent_count);
}

static void check_job(void)
{
    deneb_print_service_t svc;
    deneb_print_service_init(&svc);
    char reply[128];
    deneb_command_t cmd = {.type = DENEB_COMMAND_JOB, .file = "test.gcode"};
    assert(accept_small(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(!deneb_background_action_running(SD_LOCK)); /* open failure */

    /* Linux opens a directory read-only, then fails the metadata read. */
    assert(!mkdir(cmd.file, 0700));
    assert(accept_small(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "failed to read print job file"));
    assert(svc.status.error.code == DENEB_ERROR_STORAGE);
    assert(!svc.job_active && !svc.job_prepare_stage && !svc.heater_wait.active);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE && svc.job_stream.fd == -1);
    assert(svc.storage.lock == -1 && svc.storage.volume == -1);
    assert(!deneb_background_action_running(SD_LOCK));
    assert(!rmdir(cmd.file));

    /* Admission refusal and Stop during a longer scan both release the
     * shared card lease without sending a job or cleanup command. */
    put(cmd.file, "G1 X1\nG10\n");
    assert(accept_small(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(!strcmp(svc.status.error.detail, "unsupported G-code G10 on line 2"));
    assert(!deneb_background_action_running(SD_LOCK));
    FILE *job = fopen(cmd.file, "w");
    assert(job && fprintf(job, ";%32768s\nG11\n", "") > 0 && !fclose(job));
    stop_during_read(&svc, &cmd, 4096); /* metadata */
    stop_during_read(&svc, &cmd, 32768 + 6); /* full parser */
    deneb_command_t ufp = {.type = DENEB_COMMAND_JOB, .file = "test.ufp"};
    job = fopen(ufp.file, "w");
    assert(job && fprintf(job, ";%70000s\nM105\n", "") > 0 && !fclose(job));
    stop_during_read(&svc, &ufp, 66000); /* heap-backed ZIP tail */
    assert(!unlink(ufp.file));
    while (deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply))) {
        assert(strstr(reply, "previous file check still stopping"));
        usleep(1000);
    }
    while (svc.job_check) {
        deneb_print_service_poll_job(&svc);
        usleep(1000);
    }
    assert(!svc.job_active && svc.job_stream.fd < 0 && !svc.flow.sent_count);
    assert(!deneb_background_action_running(SD_LOCK));

    /* An ordinary readable job without optional metadata is still valid. */
    put(cmd.file, "; fixture\nG1 X1\n");
    identity(CID, 'b');
    assert(accept_small(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(!svc.job_active && strstr(reply, "storage unavailable"));
    identity(CID, 'a');
    assert(!accept_small(&svc, &cmd, reply, sizeof(reply)));
    assert(svc.job_active && deneb_background_action_running(SD_LOCK));
    svc.status.fault = 1;
    assert(deneb_print_service_poll_job(&svc) < 0);
    assert(!deneb_background_action_running(SD_LOCK));
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    assert(!accept_small(&svc, &cmd, reply, sizeof(reply)));
    deneb_print_service_close(&svc);
    assert(!deneb_background_action_running(SD_LOCK));
}

static void check_replacement_warning(void)
{
    deneb_sd_layout_t plan;
    uint64_t ref, format;
    assert(deneb_sd_replacement_choices(&ref) && !ref); /* no disk sequence */
    put(SD_SYS "/diskseq", "12");
    assert(deneb_sd_replacement_choices(&ref) && ref);
    put(SD_SYS "/diskseq", "13");
    format = deneb_sd_format_offer(&plan);
    assert(format && !deneb_sd_replacement_matches(ref, format));

    assert(deneb_sd_replacement_choices(&ref) && ref);
    identity(CID, 'd');
    format = deneb_sd_format_offer(&plan);
    assert(format && !deneb_sd_replacement_matches(ref, format));
    identity(CID, 'c');
    assert(deneb_sd_replacement_choices(&ref) && ref);
    identity(SD_RECEIPT, 'd');
    format = deneb_sd_format_offer(&plan);
    assert(format && !deneb_sd_replacement_matches(ref, format));
    identity(SD_RECEIPT, 'a');

    assert(deneb_sd_replacement_choices(&ref) && ref);
    uint64_t stale = ref;
    uint64_t use = deneb_sd_replacement_choices(&ref);
    format = deneb_sd_format_offer(&plan);
    assert(use && format && !deneb_sd_replacement_matches(stale, format));
    assert(deneb_sd_replacement_matches(ref, format));
    assert(!deneb_sd_replacement_matches(ref, format));
    assert(deneb_sd_accept_replacement(use) == DENEB_SD_UNKNOWN);

    mounted = 0;
    assert(!deneb_sd_replacement_choices(&ref) && ref);
    assert(deneb_sd_accept_replacement(ref) == DENEB_SD_UNKNOWN);
    format = deneb_sd_format_offer(&plan);
    assert(format && deneb_sd_replacement_matches(ref, format));
    mounted = makedev(179, 2);
    assert(!unlink(SD_SYS "/diskseq"));
}

static void check_replacement(void)
{
    deneb_sd_lease_t lease;
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    assert(!deneb_sd_offer_replacement());
    assert(deneb_sd_accept_replacement(0) == DENEB_SD_UNKNOWN);

    /* An existing job or upload retains the shared lock through cleanup. */
    assert(!deneb_sd_acquire(&lease));
    identity(CID, 'c');
    assert(deneb_sd_prepare() == DENEB_SD_CHANGED);
    uint64_t token = deneb_sd_offer_replacement();
    assert(token && deneb_sd_accept_replacement(token) == DENEB_SD_UNKNOWN);
    deneb_sd_release(&lease);
    assert(deneb_sd_accept_replacement(token) == DENEB_SD_UNKNOWN);

    token = deneb_sd_offer_replacement();
    int maintenance = open(SD_LOCK, O_RDWR);
    assert(maintenance >= 0 && !flock(maintenance, LOCK_EX | LOCK_NB));
    assert(token && deneb_sd_accept_replacement(token) == DENEB_SD_UNKNOWN);
    assert(!close(maintenance));
    assert(!deneb_background_action_running(SD_LOCK));

    token = deneb_sd_offer_replacement();
    mounted = 0;
    assert(token && deneb_sd_accept_replacement(token) == DENEB_SD_UNKNOWN);
    assert(!deneb_sd_offer_replacement());
    mounted = makedev(179, 2);
    put(P2 "/ro", "1");
    assert(!deneb_sd_offer_replacement());
    put(P2 "/ro", "0");

    /* A swap on either side of the prompt invalidates the confirmation. */
    check_replacement_warning();
    token = deneb_sd_offer_replacement();
    identity(CID, 'b');
    assert(token && deneb_sd_accept_replacement(token) == DENEB_SD_UNKNOWN);
    identity(CID, 'c');
    token = deneb_sd_offer_replacement();
    identity(SD_RECEIPT, 'd');
    assert(token && deneb_sd_accept_replacement(token) == DENEB_SD_UNKNOWN);
    field_t saved;
    assert(!receipt_field(saved) && saved[0] == 'd');
    identity(SD_RECEIPT, 'a');
    token = deneb_sd_offer_replacement();
    swap_during_write = 1;
    assert(token && deneb_sd_accept_replacement(token) == DENEB_SD_UNKNOWN);
    assert(!receipt_field(saved) && saved[0] == 'a');

    /* Automatic paths never accept a replacement, even with an offer. */
    uint64_t stale = deneb_sd_offer_replacement();
    token = deneb_sd_offer_replacement();
    assert(stale && token && stale != token);
    assert(deneb_sd_accept_replacement(stale) == DENEB_SD_UNKNOWN);
    assert(deneb_sd_prepare() == DENEB_SD_CHANGED);
    assert(deneb_sd_acquire(&lease) < 0);
    put(SD_DATA "/kept.gcode", "keep");
    assert(deneb_sd_accept_replacement(token) == DENEB_SD_READY);
    assert(deneb_sd_accept_replacement(token) == DENEB_SD_UNKNOWN);
    assert(!deneb_sd_offer_replacement());
    assert(!receipt_field(saved) && saved[0] == 'b' && valid_cid(saved));
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    assert(!deneb_sd_acquire(&lease));
    assert(!field(lease.volume, "kept.gcode", saved) && !strcmp(saved, "keep"));
    deneb_sd_release(&lease);
    assert(!deneb_background_action_running(SD_LOCK));
}

static void check_maintenance(void)
{
    deneb_sd_lease_t job, upload;
    assert(!deneb_sd_acquire(&job) && !deneb_sd_acquire(&upload));
    assert(fcntl(job.lock, F_GETFD) & FD_CLOEXEC);
    assert(fcntl(job.volume, F_GETFD) & FD_CLOEXEC);
    pid_t child = 0;
    assert(deneb_background_action_start(SD_LOCK, ":", "./tmp/test-log", &child) < 0);
    assert(!child);
    deneb_sd_release(&job);
    assert(deneb_background_action_running(SD_LOCK));
    deneb_sd_release(&upload);
    assert(!deneb_background_action_running(SD_LOCK));
    int maintenance = open(SD_LOCK, O_RDWR);
    assert(maintenance >= 0 && !flock(maintenance, LOCK_EX | LOCK_NB));
    assert(deneb_sd_acquire(&(deneb_sd_lease_t)DENEB_SD_LEASE_INIT) < 0);
    assert(deneb_sd_acquire_ready(&upload) == DENEB_SD_LEASE_UNAVAILABLE);
    assert(upload.lock == -1 && upload.volume == -1);
    /* Whatever the card looks like meanwhile, do not advise to take it out. */
    identity(CID, 'c');
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_CHANGED);
    assert(deneb_sd_report() == DENEB_SD_UNKNOWN);
    identity(CID, 'b');
    assert(!deneb_background_action_seal(maintenance));
    assert(!close(maintenance));
    /* A reset owner exited. Neither enrollment nor a ready-only upload
     * may use this otherwise healthy card until a new boot. */
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    assert(deneb_sd_acquire(&job) < 0 && job.lock == -1 && job.volume == -1);
    assert(deneb_sd_acquire_ready(&upload) == DENEB_SD_LEASE_UNAVAILABLE);
    assert(upload.lock == -1 && upload.volume == -1);
    assert(deneb_background_action_start(SD_LOCK, ":", "./tmp/test-log", &child) < 0);
    assert(!child && deneb_background_action_running(SD_LOCK));
    assert(!unlink(SD_LOCK)); /* Simulate a fresh /tmp. */
    assert(deneb_sd_report() == DENEB_SD_READY && !deneb_background_action_running(SD_LOCK));
    assert(!deneb_sd_acquire(&job) && !deneb_sd_acquire_ready(&upload));
    deneb_sd_release(&job);
    deneb_sd_release(&upload);
    mounted = 0;
    assert(deneb_sd_acquire(&(deneb_sd_lease_t)DENEB_SD_LEASE_INIT) < 0);
    assert(!deneb_background_action_running(SD_LOCK));
}

static void check_split_unavailable(void)
{
    deneb_sd_lease_t lease;
    assert(deneb_sd_prepare() != DENEB_SD_READY);
    assert(deneb_sd_acquire_ready(&lease) == DENEB_SD_LEASE_UNAVAILABLE);
    assert(lease.lock == -1 && lease.volume == -1);
}

static void *check_pending_marker(void *unused)
{
    (void)unused;
    assert(layout_marker(makedev(179, 0)) == MARKER_UNKNOWN);
    return NULL;
}

static void check_marker_stall(deneb_sd_lease_t *lease)
{
    atomic_store(marker_gate, -1);
    alarm(20);
    pthread_t other_reader;
    assert(!pthread_create(&other_reader, NULL, check_pending_marker, NULL));
    assert(!deneb_sd_lease_current(lease));
    assert(!pthread_join(other_reader, NULL));
    assert(hold_marker_reader() > 0);
    /* A second reader would see an ordinary, usable card. Deny admission
     * while the first read is stuck, without starting another one. */
    deneb_sd_lease_t other;
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_UNKNOWN);
    assert(deneb_sd_acquire_ready(&other) == DENEB_SD_LEASE_UNAVAILABLE);
    assert(other.lock == -1 && other.volume == -1);

    /* The delayed ordinary marker must not mask a newly split card. This
     * card has no disk sequence, so the lease keeps no marker for it. */
    put(SD_DEVICE, "DENEBSD1");
    atomic_store(marker_gate, 0);
    int marker;
    while ((marker = layout_marker(makedev(179, 0))) < 0)
        usleep(1000);
    assert(marker == 1 && !deneb_sd_lease_current(lease));
    put(SD_DEVICE, "ordinary");
    assert(deneb_sd_lease_current(lease));
    alarm(0);
}

/* No format can run while a lease is held, so the marker of the card in
 * the slot is read once. The first read can be late on a busy host. */
static void check_held_marker(void)
{
    deneb_sd_lease_t lease, other;
    put(SD_SYS "/diskseq", "41");
    alarm(10);
    while (deneb_sd_acquire_ready(&lease))
        usleep(1000);
    atomic_store(marker_gate, -1);
    int reads = atomic_load(marker_reads);
    assert(deneb_sd_lease_current(&lease) && deneb_sd_lease_current(&lease));
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_READY && !deneb_sd_acquire(&other));

    /* Everything else is checked each time. */
    put(SD_SYS "/ro", "1");
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_READ_ONLY && !deneb_sd_lease_current(&lease));
    put(SD_SYS "/ro", "0");
    put(P2 "/ro", "1");
    assert(!deneb_sd_lease_current(&lease));
    put(P2 "/ro", "0");
    identity(CID, 'b');
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_CHANGED && !deneb_sd_lease_current(&lease));
    identity(CID, 'd');
    identity(SD_RECEIPT, 'b');
    assert(!deneb_sd_lease_current(&lease));
    identity(SD_RECEIPT, 'd');
    mounted = makedev(8, 1);
    assert(!deneb_sd_lease_current(&lease));
    mounted = makedev(179, 2);

    /* The hold lasts until its last lease ends. */
    deneb_sd_release(&lease);
    assert(deneb_sd_lease_current(&other));
    assert(atomic_load(marker_gate) == -1 && atomic_load(marker_reads) == reads);

    /* Another card needs its own answer. A late one is no answer. */
    put(SD_SYS "/diskseq", "42");
    assert(!deneb_sd_lease_current(&other));
    assert(hold_marker_reader() > 0);
    put(SD_DEVICE, "DENEBSD1");
    atomic_store(marker_gate, 0);
    int marker;
    while ((marker = card_marker(makedev(179, 0))) < 0)
        usleep(1000);
    assert(marker == 1 && !deneb_sd_lease_current(&other));
    /* An unsupported marker is refused, and never kept. */
    put(SD_SYS "/diskseq", "43");
    put(SD_DEVICE, "DENEBSD9");
    assert(!deneb_sd_lease_current(&other));
    put(SD_DEVICE, "ordinary");
    while (!deneb_sd_lease_current(&other))
        usleep(1000);

    /* A format can follow the last lease. Nothing is kept without one, and
     * the next hold reads again. */
    deneb_sd_release(&other);
    while (deneb_sd_inspect(NULL, false) != DENEB_SD_READY)
        usleep(1000);
    atomic_store(marker_gate, -1);
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_UNKNOWN);
    assert(deneb_sd_acquire_ready(&lease) == DENEB_SD_LEASE_UNAVAILABLE && lease.lock == -1);
    assert(hold_marker_reader() > 0);
    atomic_store(marker_gate, 0);

    /* Nor may a hold keep a marker that was read before it began. */
    do {
        put(SD_DEVICE, "DENEBSD1");
        hold_at_sequence = 2;
        assert(deneb_sd_inspect(NULL, false) == DENEB_SD_UNKNOWN);
    } while (hold_at_sequence);
    assert(deneb_sd_lease_current(&late_hold));
    deneb_sd_release(&late_hold);
    alarm(0);
    assert(!deneb_background_action_running(SD_LOCK) && !unlink(SD_SYS "/diskseq"));
}

static long long elapsed_ms(const struct timespec *start)
{
    struct timespec now;
    assert(!clock_gettime(CLOCK_MONOTONIC, &now));
    return (now.tv_sec - start->tv_sec) * 1000LL + (now.tv_nsec - start->tv_nsec) / 1000000;
}

/* Let the card answer soon after its next reader has arrived. */
static void *answer_late(void *unused)
{
    (void)unused;
    assert(await_marker_reader() > 0);
    usleep(100000);
    atomic_store(marker_gate, 0);
    return NULL;
}

/* Right after a large write the card can answer late. A repeated check
 * gives up at once, but a lease for an action waits up to a second. */
static void check_action_wait(void)
{
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    struct timespec start;
    pthread_t card;
    put(SD_SYS "/diskseq", "44");
    alarm(20);
    while (deneb_sd_inspect(NULL, false) != DENEB_SD_READY)
        usleep(1000);
    atomic_store(marker_gate, -1);
    assert(!pthread_create(&card, NULL, answer_late, NULL));
    assert(!deneb_sd_acquire_action(&lease, false) && !pthread_join(card, NULL));
    deneb_sd_release(&lease);

    /* A check soon after an action is quick again. Its read is still in the device:
     * the next action waits for the end of that, then reads for itself. */
    atomic_store(marker_gate, -1);
    assert(!clock_gettime(CLOCK_MONOTONIC, &start));
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_UNKNOWN && elapsed_ms(&start) < 600);
    int reads = atomic_load(marker_reads);
    assert(!pthread_create(&card, NULL, answer_late, NULL));
    assert(!deneb_sd_acquire_action(&lease, true) && !pthread_join(card, NULL));
    assert(atomic_load(marker_reads) > reads);
    deneb_sd_release(&lease);

    /* The longer wait has an end too. */
    atomic_store(marker_gate, -1);
    assert(!clock_gettime(CLOCK_MONOTONIC, &start));
    assert(deneb_sd_acquire_action(&lease, true) == DENEB_SD_LEASE_UNAVAILABLE && lease.lock == -1);
    assert(elapsed_ms(&start) >= 900 && elapsed_ms(&start) < 3000);
    pid_t reader = hold_marker_reader();
    assert(reader > 0 && !clock_gettime(CLOCK_MONOTONIC, &start));
    assert(deneb_sd_acquire(&lease) < 0 && deneb_sd_inspect(NULL, false) == DENEB_SD_UNKNOWN);
    assert(elapsed_ms(&start) < 900 && atomic_load(marker_gate) == reader);
    atomic_store(marker_gate, 0);

    /* It accepts no other answer than a check does. */
    put(SD_DEVICE, "DENEBSD9");
    assert(deneb_sd_acquire_action(&lease, true) == DENEB_SD_LEASE_UNAVAILABLE);
    put(SD_DEVICE, "ordinary");
    identity(CID, 'b');
    assert(deneb_sd_acquire_action(&lease, true) == DENEB_SD_LEASE_UNAVAILABLE);
    identity(CID, 'd');
    assert(!deneb_sd_acquire_action(&lease, true));
    deneb_sd_release(&lease);
    alarm(0);
    assert(!deneb_background_action_running(SD_LOCK) && !unlink(SD_SYS "/diskseq"));
}

/* The API's request loop takes the lease of an upload, and its worker
 * confirms the card later. The first step must never wait for the card. */
static void check_split_action(void)
{
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    pthread_t card;
    put(SD_SYS "/diskseq", "45");
    alarm(20);
    atomic_store(marker_gate, -1);
    int reads = atomic_load(marker_reads);
    assert(!deneb_sd_acquire_unread(&lease, true) && atomic_load(marker_reads) == reads);
    assert(deneb_sd_format_lock() < 0);
    assert(!pthread_create(&card, NULL, answer_late, NULL));
    assert(deneb_sd_confirm_action(&lease, true) && !pthread_join(card, NULL));
    assert(atomic_load(marker_reads) == reads + 1);
    /* The answer counts for the rest of the lease. */
    atomic_store(marker_gate, -1);
    assert(deneb_sd_lease_current(&lease) && atomic_load(marker_reads) == reads + 1);
    deneb_sd_release(&lease);

    /* Without an answer in time there is no confirmation. */
    assert(!deneb_sd_acquire_unread(&lease, true) && !deneb_sd_confirm_action(&lease, true));
    deneb_sd_release(&lease);
    assert(hold_marker_reader() > 0);
    atomic_store(marker_gate, 0);
    put(SD_DEVICE, "DENEBSD9");
    assert(!deneb_sd_acquire_unread(&lease, true) && !deneb_sd_confirm_action(&lease, true));
    deneb_sd_release(&lease);
    put(SD_DEVICE, "ordinary");

    /* Nor for another volume at the same place. */
    assert(!deneb_sd_acquire_unread(&lease, true) && !rename(SD_DATA, "./away"));
    assert(!mkdir(SD_DATA, 0700) && !mkdir(SD_SPOOL, 0700));
    assert(!deneb_sd_confirm_action(&lease, true));
    assert(!rmdir(SD_SPOOL) && !rmdir(SD_DATA) && !rename("./away", SD_DATA));
    assert(deneb_sd_confirm_action(&lease, true));
    deneb_sd_release(&lease);

    /* Every other reason to refuse is known without a read. */
    put(SD_SYS "/ro", "1");
    assert(deneb_sd_acquire_unread(&lease, true) == DENEB_SD_LEASE_READ_ONLY && lease.lock == -1);
    put(SD_SYS "/ro", "0");
    identity(CID, 'b');
    assert(deneb_sd_acquire_unread(&lease, true) == DENEB_SD_LEASE_UNAVAILABLE);
    identity(CID, 'd');

    /* Only the confirmation accepts a first card, and only if asked to. */
    assert(!unlink(SD_RECEIPT));
    assert(deneb_sd_acquire_unread(&lease, false) == DENEB_SD_LEASE_UNAVAILABLE);
    assert(!deneb_sd_acquire_unread(&lease, true) && !deneb_sd_confirm_action(&lease, false));
    assert(access(SD_RECEIPT, F_OK) && deneb_sd_confirm_action(&lease, true));
    assert(!access(SD_RECEIPT, F_OK));
    deneb_sd_release(&lease);
    alarm(0);
    assert(!deneb_background_action_running(SD_LOCK) && !unlink(SD_SYS "/diskseq"));
}

static void check_mount(void)
{
    deneb_sd_layout_t layout;
    assert(deneb_sd_format_plan(&layout));
    assert(layout.log_sectors == 2097152 &&
           layout.data_start + layout.data_sectors == 7812500);
    put(SD_SYS "/ro", "1");
    assert(!deneb_sd_format_plan(&layout) && !layout.data_sectors);
    put(SD_SYS "/ro", "0");

    put(SD_DEVICE "p1", "");
    put(SD_DEVICE "p2", "");
    assert(!mkdir(volume_path[1], 0700) && !mkdir(volume_path[2], 0700));
    assert(!unlink(SD_RECEIPT));
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME); /* never cover a file */
    assert(!unlink(SD_DATA "/kept.gcode"));
    wrong_device = 1;
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME);
    wrong_device = 0;
    int lock = deneb_background_action_share(SD_LOCK);
    assert(lock >= 0 && !deneb_sd_format_plan(&layout));
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN && !close(lock));
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_NO_VOLUME);
    assert(deneb_sd_acquire(&(deneb_sd_lease_t)DENEB_SD_LEASE_INIT) < 0);
    assert(!tried[0] && !tried[1]);

    /* A marker that is not read, or too late, says nothing about the volume. */
    broken_read = true;
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    broken_read = false;
    atomic_store(marker_gate, -1);
    alarm(20);
    /* A late worker can drop the request without a reader. Repeat the mount
     * itself, so that it has met the stalled card. */
    do {
        usleep(1000);
        assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
        assert(!mounted && !tried[0] && !tried[1] && access(SD_RECEIPT, F_OK));
    } while (atomic_load(marker_gate) < 0);
    atomic_store(marker_gate, 0);
    while (layout_marker(makedev(179, 0)) < 0)
        usleep(1000);
    alarm(0);

    swap_on_mount = 1;
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME);
    assert(!mounted && tried[0] == 1 && !tried[1]);
    assert(access(SD_RECEIPT, F_OK) && access("./volume1/deneb-uploads", F_OK));
    swap_on_mount = 0;
    identity(CID, 'a');
    char stale[128];
    snprintf(stale, sizeof(stale), SD_SETTINGS "/.card-%ld.tmp", (long)getpid());
    put(stale, "stale");
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    assert(!mounted && access(SD_RECEIPT, F_OK) && !unlink(stale));
    assert(tried[0] == 2 && !tried[1]);
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    assert(tried[0] == 3 && !tried[1] && mounted == makedev(179, 1));
    assert(!access(SD_SPOOL, F_OK) && !access(SD_DATA "/deneb-logs", F_OK));
    assert(deneb_sd_prepare() == DENEB_SD_READY && tried[0] == 3);

    assert(!rename(SD_DATA, volume_path[1]) && !mkdir(SD_DATA, 0700));
    mounted = 0;
    identity(CID, 'b');
    assert(!rmdir("./volume1/deneb-logs") && !symlink("..", "./volume1/deneb-logs"));
    put("./volume2/keep", "original");
    assert(deneb_sd_prepare() == DENEB_SD_CHANGED);
    uint64_t token = deneb_sd_offer_replacement();
    assert(token && tried[0] == 3 && !tried[1]);
    identity(CID, 'd');
    assert(deneb_sd_accept_replacement(token) == DENEB_SD_UNKNOWN);
    assert(!mounted && tried[0] == 3 && !tried[1]);
    /* Refuse publication of a new receipt after attaching the volume. */
    put(stale, "stale");
    token = deneb_sd_offer_replacement();
    assert(token && deneb_sd_accept_replacement(token) == DENEB_SD_UNKNOWN);
    assert(!mounted && !unlink(stale));
    token = deneb_sd_offer_replacement();
    fat_only = true;
    assert(token && deneb_sd_accept_replacement(token) == DENEB_SD_READY);
    assert(fat && masked && dirs_masked);
    fat_only = false;
    assert(tried[0] == 5 && tried[1] == 2 && mounted == makedev(179, 2));
    assert(!access(SD_SPOOL, F_OK) && !access(SD_DATA "/deneb-logs", F_OK));
    field_t saved;
    assert(!field(AT_FDCWD, SD_DATA "/keep", saved) && !strcmp(saved, "original"));
    assert(!receipt_field(saved) && saved[0] == 'd');

    /* Matching geometry alone does not turn a reused card into a split card. */
    put(P1 "/start", "2048");
    put(P1 "/size", "2097152");
    put(P2 "/start", "2099200");
    put(P2 "/size", "5713300");
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    assert(!deneb_sd_acquire_ready(&lease));
    check_marker_stall(&lease);
    deneb_sd_release(&lease);
    check_held_marker();
    check_action_wait();
    check_split_action();

    /* A restart between the two moves leaves deneb-logs on the print volume. */
    put(SD_DEVICE, "DENEBSD1");
    check_split_unavailable();
    logs = makedev(8, 1);
    check_split_unavailable();
    logs = 0;
    assert(!unlink(SD_RECEIPT));
    check_split_unavailable();
    assert(access(SD_RECEIPT, F_OK) < 0);
    mounted = makedev(179, 1);
    check_split_unavailable();

    /* On restart the first partition of a Deneb card is for logs only. */
    assert(!rename(SD_DATA, volume_path[2]) && !mkdir(SD_DATA, 0700));
    mounted = 0;
    assert(!unlink("./volume1/deneb-logs"));
    put("./volume1/log", "previous boot");
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    assert(mounted == makedev(179, 2) && logs == makedev(179, 1));
    assert(!access(SD_DATA "/keep", F_OK) && !access(SD_DATA "/deneb-logs/log", F_OK));
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    assert(!deneb_sd_acquire_ready(&lease));
    put(P1 "/ro", "1");
    assert(!deneb_sd_lease_current(&lease));
    deneb_sd_release(&lease);
    check_split_unavailable();
    put(P1 "/ro", "0");
    put(SD_DEVICE, "DENEBSD!");
    check_split_unavailable();
    put(SD_DEVICE, "DENEBSD1");
    assert(!deneb_sd_acquire(&lease));
    int log_fd = openat(lease.volume, "deneb-logs", O_RDONLY | O_DIRECTORY);
    assert(log_fd >= 0 && deneb_sd_log_partition_current(&lease, log_fd));
    assert(!close(log_fd));
    deneb_sd_release(&lease);
    assert(!fixture_SYS_umount2(SD_DATA, MNT_DETACH));
    put(P2 "/size", "5713299");
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME && !mounted && !logs);
    put(P2 "/size", "5713300");
    put(SD_DEVICE, "DENEBSD!");
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME && !mounted && !logs);
    put(SD_DEVICE, "DENEBSD1");
    fat_only = true;
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME && !mounted && !logs);
    fat_only = false;
    put("./volume2/deneb-logs/keep", "never cover");
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME && !mounted && !logs);
    assert(!unlink("./volume2/deneb-logs/keep"));
    assert(deneb_sd_prepare() == DENEB_SD_READY && logs);
}

/* A card taken out of a running printer keeps its volume, and the number of
 * its partition, until the folder is uncovered. The card put in then gets
 * other numbers. */
static void check_removed_card(void)
{
    const dev_t left = makedev(179, 10), data = makedev(179, 2);
    assert(mounted == data && logs == makedev(179, 1));
    assert(!mkdir("./sys/dev", 0700) && !mkdir(SD_NUMBERS, 0700));

    /* Nothing is detached while the partition is there, */
    put(SD_NUMBERS "/179:10", "");
    mounted = left;
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME && mounted == left && logs);
    assert(!unlink(SD_NUMBERS "/179:10"));
    /* by a look at the state, */
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_NO_VOLUME && mounted == left);
    /* while a job or upload holds the card, */
    int lock = deneb_background_action_share(SD_LOCK);
    assert(lock >= 0 && deneb_sd_prepare() == DENEB_SD_UNKNOWN && mounted == left && !close(lock));
    /* or without a card in the slot. */
    assert(!rename(SD_SYS, "./no-card"));
    assert(deneb_sd_prepare() == DENEB_SD_MISSING && mounted == left);
    assert(!rename("./no-card", SD_SYS));

    /* The accepted card is mounted again, with its files. */
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    assert(mounted == data && logs == makedev(179, 1) && !access(SD_DATA "/keep", F_OK));

    /* Another card still needs its confirmation, which works again. */
    mounted = left;
    identity(CID, 'e');
    assert(!deneb_sd_offer_replacement() && mounted == left);
    assert(deneb_sd_prepare() == DENEB_SD_CHANGED && !mounted && !logs);
    uint64_t token = deneb_sd_offer_replacement();
    assert(token && !mounted);
    assert(deneb_sd_accept_replacement(token) == DENEB_SD_READY && mounted == data && logs);

    mounted = left;
    identity(CID, 'd');
    assert(deneb_sd_prepare() == DENEB_SD_CHANGED && !mounted);
    token = deneb_sd_offer_replacement();
    assert(token && deneb_sd_accept_replacement(token) == DENEB_SD_READY && mounted == data);

    /* A folder that is no mount point has no partition to miss. */
    assert(!fixture_SYS_umount2(SD_DATA, MNT_DETACH) && !volume_removed());
    assert(deneb_sd_prepare() == DENEB_SD_READY && mounted == data && logs);
    assert(!rmdir(SD_NUMBERS) && !rmdir("./sys/dev"));
}

static enum { BUSY_DATA, NEW_MOUNT, NEW_LOG_MOUNT, NEW_CARD, OCCUPIED, NO_CLONE } detach_case;
static int detach_lock, unmounts;
static uint64_t data_mount = 100;

static int fixture_SYS_open_tree(int fd, const char *path, unsigned flags)
{
    struct stat st, target;
    assert(!*path && flags == (OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC | AT_EMPTY_PATH));
    assert(!fstat(fd, &st) && !stat(SD_DATA "/deneb-logs", &target) && st.st_ino == target.st_ino);
    return detach_case == NO_CLONE ? -1 : fcntl(fd, F_DUPFD_CLOEXEC, 0);
}

static int fixture_SYS_statx(int fd, const char *path, int flags, unsigned mask, void *result)
{
    struct stat data;
    assert(!*path && flags == AT_EMPTY_PATH && mask == STATX_MNT_ID_UNIQUE);
    assert(!fixture_stat(fd, &data) && data.st_dev == mounted);
    uint64_t mount_id = data_mount;
    if (detach_case == NEW_LOG_MOUNT && unmounts == 2) {
        /* Only deneb-logs has been bind-mounted from the same filesystem. */
        struct stat folder;
        assert(!stat(SD_DATA "/deneb-logs", &folder));
        if (data.st_ino == folder.st_ino)
            ++mount_id;
    }
    *(format_statx_t *)result = (format_statx_t){.stx_mask = mask, .stx_mnt_id = mount_id};
    return 0;
}

static int fixture_unmount(const char *path, int flags)
{
    assert(holds_lock(detach_lock) && flags == UMOUNT_NOFOLLOW);
    if (++unmounts == 1) {
        assert(!strcmp(path, SD_DATA "/deneb-logs") && logs == makedev(179, 1));
        assert(!rename(path, volume_path[1]) && !mkdir(path, 0700));
        logs = 0;
        return 0;
    }
    assert(unmounts == 2 && !strcmp(path, SD_DATA));
    if (detach_case == NEW_MOUNT)
        ++data_mount; /* same device and root inode, different mount */
    if (detach_case == NEW_CARD)
        put(SD_SYS "/diskseq", "13");
    if (detach_case == OCCUPIED)
        put(SD_DATA "/deneb-logs/keep", "never cover");
    errno = EBUSY;
    return -1;
}

static void check_busy_detach(void)
{
    deneb_sd_layout_t layout;
    for (detach_case = BUSY_DATA; detach_case <= NO_CLONE; ++detach_case) {
        unmounts = 0;
        assert(offer_format(&layout));
        detach_lock = deneb_sd_format_lock();
        assert(detach_lock >= 0 && !detach_card() && holds_lock(detach_lock));
        assert(unmounts == (detach_case == NO_CLONE ? 0 : 2));
        assert(!close(detach_lock) && !access(SD_DATA "/keep", F_OK));
        if (detach_case != BUSY_DATA && detach_case != NO_CLONE) {
            assert(!logs && !access("./volume1/log", F_OK));
            check_split_unavailable();
            if (detach_case == OCCUPIED)
                assert(!unlink(SD_DATA "/deneb-logs/keep"));
            put(SD_SYS "/diskseq", "12");
            assert(!rename(volume_path[1], SD_DATA "/deneb-logs"));
            logs = makedev(179, 1);
        }
        assert(!access(SD_DATA "/deneb-logs/log", F_OK));
        assert(deneb_sd_prepare() == DENEB_SD_READY);
    }
}

typedef struct {
    unsigned calls;
    bool blank, swap, fail, stall_accept;
} model_t;

static model_t *confirmed_model;
static int stall_refresh, claimed = -1;
static enum { NO_RACE, SAVE_IDENTITY, CHANGE_CARD, CHANGE_SEQUENCE, NEW_PARTITION } race;

static int block_ioctl(int fd, unsigned long request, ...)
{
    struct stat st;
    assert(!fstat(fd, &st) && S_ISREG(st.st_mode));
    if (request == BLKRRPART) {
        int refresh = ++io_test->refreshes;
        if (refresh == stall_refresh || (stall == BEFORE_TABLE && refresh == 1) ||
            (stall == AFTER_TABLE && refresh == 2))
            stall_device();
        if (refresh == 2 && claimed >= 0) {
            /* The second refresh is immediately before the first write.
             * It must still have the open file description read by the child. */
            assert(fd == claimed && lseek(fd, 0, SEEK_CUR) == 1024);
            if (race == SAVE_IDENTITY) identity(SD_RECEIPT, 'a');
            if (race == CHANGE_CARD) identity(CID, 'e');
            if (race == CHANGE_SEQUENCE) put(SD_SYS "/diskseq", "99");
            if (race == NEW_PARTITION) assert(!rename("./partition1", P1));
        }
        return 0;
    }
    va_list args;
    va_start(args, request);
    if (request == BLKGETDISKSEQ)
        assert(read_sequence(va_arg(args, uint64_t *)));
    else if (request == BLKGETSIZE64) {
        /* The disk and the two partitions of the planned 4 GB layout. */
        const uint64_t sectors[] = {UINT64_C(4000000000) / 512, 2097152, 5713300};
        unsigned part = fixture_stat(fd, &st) ? 3 : minor(st.st_rdev);
        *va_arg(args, uint64_t *) = part < 3 ? sectors[part] * 512 : 0;
    } else if (request == BLKSSZGET)
        *va_arg(args, int *) = 512;
    else {
        assert(request == BLKROGET);
        if (stall == VERIFY_TABLE && io_test->refreshes == 1 &&
            (fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDWR)
            stall_device();
        *va_arg(args, int *) = 0;
    }
    va_end(args);
    return 0;
}

static deneb_sd_state_t short_scan(int exclusive, uint64_t bytes, int channel)
{
    assert(bytes == UINT64_C(4000000000) && io_test->refreshes == 1);
    claimed = exclusive;
    atomic_store(&io_test->scanning, true);
    while (atomic_load(&io_test->hold_scan))
        usleep(1000);
    return inspect_bytes(exclusive, stall == SCAN ? 32768 : 1024, channel);
}

static bool format_fixture(void *ctx, format_step_t step, uint64_t diskseq,
                           const deneb_sd_layout_t *layout)
{
    model_t *model = ctx;
    assert((diskseq == 12 || model->blank) && deneb_background_action_running(SD_LOCK));
    assert(deneb_sd_acquire(&(deneb_sd_lease_t)DENEB_SD_LEASE_INIT) < 0);
    assert(layout->log_start == 2048 && layout->log_sectors == 2097152);
    assert(layout->data_start == 2099200 && layout->data_sectors == 5713300);
    assert((unsigned)step == model->calls + (model->blank ? 0 : 1));
    model->calls++;
    switch (step) {
    case SD_CHECK_ZERO:
        /* The full-device scanner is tested separately in check_scan. */
        assert(!mounted && model->blank);
        return !model->fail;
    case SD_DETACH:
        if (model->swap) {
            put(SD_SYS "/diskseq", "13");
            return true;
        }
        if (model->fail)
            return false;
        if (mounted) {
            assert(!rename(SD_DATA, "./old-volume") && !mkdir(SD_DATA, 0700));
            mounted = logs = 0;
        }
        break;
    case SD_PARTITION:
        if (model->blank) {
            assert(!rename("./partition1", P1) && !rename("./partition2", P2));
        }
        put(P1 "/start", "2048");
        put(P1 "/size", "2097152");
        put(P2 "/start", "2099200");
        put(P2 "/size", "5713300");
        break;
    case SD_LOG_FS:
        assert(!mkdir("./log-fs", 0700));
        break;
    case SD_DATA_FS:
        assert(!mkdir("./data-fs", 0700) && !mkdir("./data-fs/deneb-uploads", 0700));
        break;
    case SD_FINISH_IO:
        break;
    case SD_MOUNT_BOTH:
        put(SD_DEVICE, "DENEBSD1");
        if (model->stall_accept)
            atomic_store(marker_gate, -1);
        assert(!rename("./data-fs", SD_DATA));
        assert(!rename("./log-fs", SD_DATA "/deneb-logs"));
        mounted = makedev(179, 2);
        logs = makedev(179, 1);
        break;
    }
    return true;
}

static void await_setup(void)
{
    for (int i = 0; i < 3000 && atomic_load(&preparing); ++i)
        usleep(1000);
    assert(!atomic_load(&preparing) && !deneb_background_action_running(SD_LOCK));
}

/* A caller stops waiting on its own clock, but the host may run the
 * device process late. Wait until that process stalls or is gone. */
static bool await_stall(void)
{
    while (!atomic_load(&io_test->stalled) && !format_io_idle())
        usleep(1000);
    return atomic_load(&io_test->stalled);
}

static void check_format_timeout(void)
{
    deneb_sd_layout_t layout;
    deneb_sd_info_t info = {.sectors = 7812500};
    assert(plan_layout(&info, &layout));
    put(SD_SYS "/diskseq", "12");
    for (stall = SCAN; stall <= NO_FREE_FDS; ++stall) {
        put(SD_DEVICE, "ordinary");
        io_test->refreshes = io_test->formatted = 0;
        io_test->stalled = io_test->release = false;
        struct format_context ctx = {.lock = deneb_sd_format_lock(), .published = -1};
        assert(ctx.lock >= 0);
        alarm(20);
        if (stall == SCAN) {
            format_card_t card;
            assert(format_snapshot(&card));
            ctx.first = &card;
            assert(!format_ext4(&ctx, SD_CHECK_ZERO, 12, &layout));
        } else {
            assert(format_ext4(&ctx, SD_DETACH, 12, &layout));
            bool written = format_ext4(&ctx, SD_PARTITION, 12, &layout);
            assert(written == (stall >= CLOSE_PIN));
        }
        /* No spare descriptors are available for a cleanup pipe or
         * pidfd. Releasing the last pin must still stay off this thread. */
        struct rlimit saved;
        if (stall == NO_FREE_FDS) {
            assert(!getrlimit(RLIMIT_NOFILE, &saved));
            struct rlimit limit = saved;
            limit.rlim_cur = 0;
            assert(!setrlimit(RLIMIT_NOFILE, &limit));
        }
        assert(!stop_format_io(&ctx));
        if (stall == NO_FREE_FDS)
            assert(!setrlimit(RLIMIT_NOFILE, &saved));
        assert(await_stall());
        /* The caller has no device reference. Only the guard keeps
         * maintenance exclusive while the last device close is stuck. */
        assert(!close(ctx.lock) && !format_io_idle() && deneb_sd_format_lock() < 0);
        io_test->release = true;
        while (!format_io_idle())
            usleep(1000);
        assert(!deneb_background_action_running(SD_LOCK));
        if (stall == SCAN)
            assert(io_test->reads == 1);
        char tag[8];
        int fd = open(SD_DEVICE, O_RDONLY);
        assert(fd >= 0 && read(fd, tag, 8) == 8 && !close(fd));
        assert(!memcmp(tag, stall <= VERIFY_TABLE ? "ordinary" : "DENEBSD!", 8));
        alarm(0);
    }
    /* After the table: the flush of a new filesystem, then the write and
     * the flush of the completion marker. Each wait ends on time and the
     * caller gets no success, but maintenance stays exclusive until the
     * stalled operation actually returns. */
    for (stall = FLUSH_VOLUME; stall <= FLUSH_MARK; ++stall) {
        put(SD_DEVICE, "ordinary");
        io_test->refreshes = io_test->formatted = 0;
        io_test->stalled = io_test->release = false;
        struct format_context ctx = {.lock = deneb_sd_format_lock(), .published = -1};
        assert(ctx.lock >= 0);
        alarm(20);
        assert(format_ext4(&ctx, SD_DETACH, 12, &layout));
        assert(format_ext4(&ctx, SD_PARTITION, 12, &layout));
        struct timespec start, end;
        assert(!clock_gettime(CLOCK_MONOTONIC, &start));
        assert(stall == FLUSH_VOLUME ?
               !request_io(&ctx, IO_LOGS, makedev(179, 1), DENEB_MKFS_TIMEOUT_MS) :
               !request_io(&ctx, IO_MARK, makedev(179, 0), DENEB_MKFS_TIMEOUT_MS));
        assert(!clock_gettime(CLOCK_MONOTONIC, &end));
        long elapsed = (end.tv_sec - start.tv_sec) * 1000L +
                       (end.tv_nsec - start.tv_nsec) / 1000000L;
        assert(elapsed >= DENEB_MKFS_TIMEOUT_MS - 1 && elapsed < 3000);
        assert(ctx.failed && !stop_format_io(&ctx) && await_stall());
        assert(!close(ctx.lock) && !format_io_idle() && deneb_sd_format_lock() < 0);
        io_test->release = true;
        while (!format_io_idle())
            usleep(1000);
        assert(!deneb_background_action_running(SD_LOCK));
        char tag[8];
        int fd = open(SD_DEVICE, O_RDONLY);
        assert(fd >= 0 && read(fd, tag, 8) == 8 && !close(fd));
        /* The stalled marker write still finishes, without a success result. */
        assert(!memcmp(tag, stall == FLUSH_VOLUME ? "DENEBSD!" : "DENEBSD1", 8));
        alarm(0);
    }
    stall = NO_STALL;
    io_test->refreshes = io_test->formatted = 0;
    struct format_context ctx = {.lock = deneb_sd_format_lock(), .published = -1};
    assert(ctx.lock >= 0 && format_ext4(&ctx, SD_DETACH, 12, &layout));
    assert(format_ext4(&ctx, SD_PARTITION, 12, &layout));
    assert(request_io(&ctx, IO_LOGS, makedev(179, 1), DENEB_MKFS_TIMEOUT_MS));
    assert(request_io(&ctx, IO_DATA, makedev(179, 2), DENEB_MKFS_TIMEOUT_MS));
    assert(io_test->formatted == (1 << 1 | 1 << 2));
    assert(request_io(&ctx, IO_MARK, makedev(179, 0), DENEB_MKFS_TIMEOUT_MS));
    assert(stop_format_io(&ctx) && !close(ctx.lock));
    char tag[8];
    int fd = open(SD_DEVICE, O_RDONLY);
    assert(fd >= 0 && read(fd, tag, 8) == 8 && !close(fd));
    assert(!memcmp(tag, "DENEBSD1", 8));
    io_test->refreshes = io_test->formatted = 0;
}

/* The completion marker is written, then its reread stalls on the card.
 * The caller's wait ends on time and nothing is mounted. Maintenance
 * stays exclusive until the read returns. After recovery, the next
 * attempt mounts both volumes without reading the disk again. */
static void check_marker_reread(void)
{
    deneb_sd_layout_t layout;
    deneb_sd_info_t info = {.sectors = 7812500};
    assert(plan_layout(&info, &layout));
    assert(!rename("./partition1", P1) && !rename("./partition2", P2));
    put(P1 "/start", "2048");
    put(P1 "/size", "2097152");
    put(P2 "/start", "2099200");
    put(P2 "/size", "5713300");
    assert(!mkdir(volume_path[1], 0700) && !mkdir(volume_path[2], 0700));
    assert(format_snapshot(&proposed) && !proposed.saved[0]);
    struct format_context ctx = {.lock = deneb_sd_format_lock(), .published = -1};
    assert(ctx.lock >= 0);
    alarm(20);
    assert(format_ext4(&ctx, SD_DETACH, 12, &layout));
    assert(format_ext4(&ctx, SD_PARTITION, 12, &layout));
    atomic_store(marker_gate, -1);
    struct timespec start, end;
    assert(!clock_gettime(CLOCK_MONOTONIC, &start));
    assert(!(format_ext4(&ctx, SD_FINISH_IO, 12, &layout) &&
             format_ext4(&ctx, SD_MOUNT_BOTH, 12, &layout)));
    bool stopped = stop_format_io(&ctx);
    assert(!format_ext4(&ctx, SD_MOUNT_BOTH, 12, &layout));
    assert(!clock_gettime(CLOCK_MONOTONIC, &end));
    long elapsed = (end.tv_sec - start.tv_sec) * 1000L +
                   (end.tv_nsec - start.tv_nsec) / 1000000L;
    assert(elapsed < 3000);
    /* The device process may reach the read after the caller stopped
     * waiting. Wait until it has, or until it is gone. */
    while (atomic_load(marker_gate) < 0 && !format_io_idle())
        usleep(1000);
    assert(atomic_load(marker_gate) > 0);
    /* Only the device process holds maintenance while the read is pending. */
    assert(!close(ctx.lock) && deneb_sd_format_lock() < 0 && !format_io_idle());
    assert(!stopped && ctx.published < 0 && !mounted && !logs);
    char tag[8];
    int fd = open(SD_DEVICE, O_RDONLY);
    assert(fd >= 0 && read(fd, tag, sizeof(tag)) == sizeof(tag) && !close(fd));
    assert(!memcmp(tag, "DENEBSD1", sizeof(tag)));
    atomic_store(marker_gate, 0);
    while (!format_io_idle())
        usleep(1000);
    assert(!deneb_background_action_running(SD_LOCK));

    /* The mount step must not read the card, even when the card stalls. */
    ctx = (struct format_context){.lock = deneb_sd_format_lock(), .published = -1};
    assert(ctx.lock >= 0 && format_ext4(&ctx, SD_DETACH, 12, &layout));
    assert(format_ext4(&ctx, SD_PARTITION, 12, &layout));
    assert(format_ext4(&ctx, SD_FINISH_IO, 12, &layout));
    atomic_store(marker_gate, -1);
    assert(format_ext4(&ctx, SD_MOUNT_BOTH, 12, &layout));
    assert(atomic_exchange(marker_gate, 0) == -1);
    assert(ctx.published >= 0 && mounted == makedev(179, 2) && logs == makedev(179, 1));
    assert(stop_format_io(&ctx));
    finish_mount(ctx.published, DENEB_SD_UNKNOWN);
    confirmed = (struct format_marker){0}; /* as the format callers do */
    assert(!mounted && !logs && !close(ctx.lock));
    alarm(0);
    assert(!rmdir("./volume2/deneb-uploads") && !rmdir("./volume2/deneb-logs"));
    assert(!rmdir(volume_path[1]) && !rmdir(volume_path[2]));
    assert(!rename(P1, "./partition1") && !rename(P2, "./partition2"));
    io_test->refreshes = 0;
}

/* The checks that accept a new layout after mounting must not reopen
 * the released card. Its next read stalls, but maintenance must not be
 * free while a read is pending. */
static void check_accept_stall(void)
{
    model_t model = {.blank = true, .stall_accept = true};
    model_t *previous = confirmed_model;
    confirmed_model = &model;
    int fd = open(SD_DEVICE, O_RDWR | O_TRUNC);
    assert(fd >= 0 && !ftruncate(fd, 1024) && !close(fd));
    put(SD_SYS "/diskseq", "30");
    alarm(20);
    assert(deneb_sd_prepare() == DENEB_SD_PREPARING);
    while (atomic_load(&preparing))
        usleep(1000);
    int lock = deneb_sd_format_lock();
    assert(lock >= 0 && atomic_load(marker_gate) <= 0);
    assert(atomic_exchange(marker_gate, 0) == -1 && !close(lock));
    alarm(0);
    field_t saved;
    assert(model.calls == SD_MOUNT_BOTH + 1 && !receipt_field(saved) && saved[0] == 'a');
    assert(mounted == makedev(179, 2) && logs == makedev(179, 1));
    assert(!unlink(SD_RECEIPT) && !rename(SD_DATA "/deneb-logs", "./log-fs"));
    assert(!rename(SD_DATA, "./data-fs") && !mkdir(SD_DATA, 0700));
    mounted = logs = 0;
    assert(!rmdir("./data-fs/deneb-uploads") && !rmdir("./data-fs") && !rmdir("./log-fs"));
    assert(!rename(P1, "./partition1") && !rename(P2, "./partition2"));
    io_test->refreshes = 0;
    confirmed_model = previous;
}

static void check_first_setup(void)
{
    model_t model = {.blank = true};
    confirmed_model = &model;
    int previous_disk = fake_disk;
    fake_disk = 1;
    io_test = mmap(NULL, sizeof(*io_test), PROT_READ | PROT_WRITE,
                   MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(io_test != MAP_FAILED);
    check_format_timeout();
    check_marker_reread();
    check_accept_stall();
    io_test->scanning = false;
    field_t saved;
    int fd = open(SD_DEVICE, O_RDWR | O_TRUNC);
    assert(fd >= 0 && !ftruncate(fd, 1024) && pwrite(fd, "x", 1, 1023) == 1);
    assert(!close(fd));
    identity(SD_RECEIPT, 'a');
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME); /* even a matching receipt */
    assert(!execute_layout(0, true, format_fixture, &model) && !model.calls);
    assert(!unlink(SD_RECEIPT));
    int reader = deneb_background_action_share(SD_LOCK);
    assert(reader >= 0 && deneb_sd_prepare() == DENEB_SD_UNKNOWN && !close(reader));
    put(SD_SYS "/diskseq", "10");
    assert(!rename(SD_SETTINGS, "./away"));
    assert(deneb_sd_prepare() == DENEB_SD_PREPARING);
    await_setup();
    assert(!io_test->refreshes && !rename("./away", SD_SETTINGS));
    put(SD_SYS "/diskseq", "11");
    put(SD_DATA "/existing", "keep");
    assert(deneb_sd_prepare() == DENEB_SD_PREPARING);
    await_setup();
    assert(!io_test->refreshes && !unlink(SD_DATA "/existing"));
    put(SD_SYS "/diskseq", "12");
    atomic_store(&io_test->hold_scan, true);
    assert(deneb_sd_prepare() == DENEB_SD_PREPARING);
    for (int i = 0; i < 3000 && !atomic_load(&io_test->scanning); ++i)
        usleep(1000);
    assert(atomic_load(&io_test->scanning) && deneb_sd_prepare() == DENEB_SD_PREPARING);
    assert(deneb_background_action_share(SD_LOCK) < 0);
    assert(!deneb_sd_format_offer(&(deneb_sd_layout_t){0}));
    atomic_store(&io_test->hold_scan, false);
    await_setup();
    assert(io_test->refreshes == 1 && !model.calls && deneb_sd_prepare() == DENEB_SD_NO_VOLUME);
    assert(!truncate(SD_DEVICE, 1023));
    put(SD_SYS "/diskseq", "13");
    io_test->refreshes = io_test->formatted = 0;
    assert(deneb_sd_prepare() == DENEB_SD_PREPARING);
    await_setup();
    assert(io_test->refreshes == 1 && !model.calls); /* short read */
    assert(!truncate(SD_DEVICE, 1024));
    for (race = SAVE_IDENTITY; race <= NEW_PARTITION; ++race) {
        char seq[16];
        snprintf(seq, sizeof(seq), "%u", 13 + (unsigned)race);
        put(SD_SYS "/diskseq", seq);
        io_test->refreshes = io_test->formatted = 0;
        model.calls = 0;
        assert(deneb_sd_prepare() == DENEB_SD_PREPARING);
        await_setup();
        assert(io_test->refreshes == 2 && model.calls == 2 && !mounted);
        fd = open(SD_DEVICE, O_RDONLY);
        assert(fd >= 0 && inspect_bytes(fd, 1024, -1) == DENEB_SD_EMPTY && !close(fd));
        if (race == SAVE_IDENTITY) assert(!unlink(SD_RECEIPT));
        if (race == CHANGE_CARD) identity(CID, 'a');
        if (race == NEW_PARTITION) assert(!rename(P1, "./partition1"));
    }
    race = NO_RACE;
    /* Exercise the final check on the scanned disk and the post-write
     * reread. A blocked refresh must never proceed to filesystem creation. */
    for (stall_refresh = 2; stall_refresh <= 3; ++stall_refresh) {
        io_test->refreshes = io_test->formatted = 0;
        io_test->stalled = io_test->release = false;
        model.calls = 0;
        put(SD_SYS "/diskseq", stall_refresh == 2 ? "21" : "22");
        alarm(20);
        assert(deneb_sd_prepare() == DENEB_SD_PREPARING);
        while (atomic_load(&preparing))
            usleep(1000);
        assert(await_stall() && deneb_sd_format_lock() < 0);
        io_test->release = true;
        while (!format_io_idle())
            usleep(1000);
        alarm(0);
        assert(io_test->refreshes == stall_refresh && model.calls == 2 && !mounted);
        fd = open(SD_DEVICE, O_RDWR);
        assert(fd >= 0 && inspect_bytes(fd, 1024, -1) ==
               (stall_refresh == 2 ? DENEB_SD_EMPTY : DENEB_SD_NO_VOLUME));
        assert(!ftruncate(fd, 0) && !ftruncate(fd, 1024) && !close(fd));
    }
    stall_refresh = 0;
    /* A stalled flush of the new log volume must stop setup before the
     * data volume. Even after filesystem creation, a stalled marker write
     * or flush, or a stalled final close, must leave both mounts
     * unpublished and the first-use receipt absent. */
    const char *sequence[] = {"23", "24", "25", "26"};
    for (unsigned i = 0; i < 4; ++i) {
        stall = i == 0 ? FLUSH_VOLUME : i == 1 ? WRITE_MARK : i == 2 ? FLUSH_MARK : CLOSE_PIN;
        bool volume = stall == FLUSH_VOLUME;
        io_test->stalled = io_test->release = false;
        io_test->refreshes = io_test->formatted = 0;
        model.calls = 0;
        put(SD_SYS "/diskseq", sequence[i]);
        alarm(20);
        assert(deneb_sd_prepare() == DENEB_SD_PREPARING);
        while (atomic_load(&preparing))
            usleep(1000);
        assert(await_stall() && deneb_sd_format_lock() < 0);
        assert(access(SD_RECEIPT, F_OK) && errno == ENOENT);
        assert(!mounted && !logs && model.calls == (volume ? SD_LOG_FS : SD_FINISH_IO));
        io_test->release = true;
        while (!format_io_idle())
            usleep(1000);
        alarm(0);
        assert(!deneb_background_action_running(SD_LOCK));
        /* Only the log volume was created before its flush stalled. */
        assert(io_test->formatted == (volume ? 1 << 1 : (1 << 1 | 1 << 2)));
        char tag[8];
        fd = open(SD_DEVICE, O_RDONLY);
        assert(fd >= 0 && read(fd, tag, sizeof(tag)) == sizeof(tag) && !close(fd));
        assert(!memcmp(tag, volume ? "DENEBSD!" : "DENEBSD1", sizeof(tag)));
        if (volume)
            assert(access("./log-fs", F_OK) && access("./data-fs", F_OK));
        else
            assert(!rmdir("./data-fs/deneb-uploads") && !rmdir("./data-fs") && !rmdir("./log-fs"));
        assert(!rename(P1, "./partition1") && !rename(P2, "./partition2"));
        assert(!truncate(SD_DEVICE, 0) && !truncate(SD_DEVICE, 1024));
    }
    stall = NO_STALL;
    io_test->refreshes = io_test->formatted = 0;
    model.calls = 0;
    put(SD_SYS "/diskseq", "12");
    assert(deneb_sd_prepare() == DENEB_SD_PREPARING);
    await_setup();
    assert(io_test->refreshes == 3 && model.calls == SD_MOUNT_BOTH + 1);
    assert(io_test->formatted == (1 << 1 | 1 << 2));
    assert(!receipt_field(saved) && saved[0] == 'a');
    assert(deneb_sd_prepare() == DENEB_SD_READY && io_test->refreshes == 3);
    assert(!munmap(io_test, sizeof(*io_test)));
    fake_disk = previous_disk;
    confirmed_model = NULL;
}

static void check_format(void)
{
    deneb_sd_layout_t layout;
    model_t model = {0};
    assert(!offer_format(&layout)); /* no disk sequence */
    put(SD_SYS "/diskseq", "12");
    check_busy_detach();
    assert(!execute_layout(0, false, format_fixture, &model));
    assert(!execute_layout(0, true, format_fixture, &model)); /* partitioned */
    uint64_t token = offer_format(&layout);
    assert(token && layout.data_sectors == 5713300);
    deneb_sd_lease_t lease;
    assert(!deneb_sd_acquire(&lease));
    assert(!execute_layout(token, false, format_fixture, &model));
    assert(!offer_format(&layout));
    deneb_sd_release(&lease);
    token = offer_format(&layout);
    put(SD_SYS "/diskseq", "13");
    assert(!execute_layout(token, false, format_fixture, &model));
    put(SD_SYS "/diskseq", "12");
    assert(!execute_layout(token, false, format_fixture, &model));
    token = offer_format(&layout);
    identity(CID, 'e');
    assert(!execute_layout(token, false, format_fixture, &model));
    assert(!model.calls && !access(SD_DATA "/keep", F_OK));

    model.swap = true;
    assert(!execute_layout(offer_format(&layout), false, format_fixture, &model));
    assert(model.calls == 1 && !access(SD_DATA "/keep", F_OK));
    put(SD_SYS "/diskseq", "12");
    model = (model_t){.fail = true};
    assert(!execute_layout(offer_format(&layout), false, format_fixture, &model));
    assert(model.calls == 1 && !access(SD_DATA "/keep", F_OK));
    model = (model_t){0};
    token = offer_format(&layout);
    assert(execute_layout(token, false, format_fixture, &model));
    assert(!execute_layout(token, false, format_fixture, &model));
    assert(model.calls == SD_MOUNT_BOTH && access(SD_DATA "/keep", F_OK));
    assert(!deneb_sd_acquire(&lease));
    int log_dir = openat(lease.volume, "deneb-logs", O_RDONLY | O_DIRECTORY);
    assert(log_dir >= 0 && deneb_sd_log_partition_current(&lease, log_dir));
    assert(!deneb_sd_log_partition_current(&lease, lease.volume));
    logs = makedev(8, 1);
    assert(!deneb_sd_log_partition_current(&lease, log_dir));
    logs = makedev(179, 1);
    put(P1 "/size", "2097151");
    assert(!deneb_sd_log_partition_current(&lease, log_dir));
    put(P1 "/size", "2097152");
    put(P2 "/start", "2099201");
    assert(!deneb_sd_log_partition_current(&lease, log_dir));
    put(P2 "/start", "2099200");
    identity(CID, 'b');
    assert(!deneb_sd_log_partition_current(&lease, log_dir));
    identity(CID, 'e');
    assert(deneb_sd_log_partition_current(&lease, log_dir));
    assert(!close(log_dir));
    deneb_sd_release(&lease);
    field_t saved;
    assert(!receipt_field(saved) && saved[0] == 'e');

    assert(!rename(SD_DATA, "./former") && !mkdir(SD_DATA, 0700));
    mounted = logs = 0;
    assert(!rename(P1, "./partition1") && !rename(P2, "./partition2"));
    identity(CID, 'a');
    model = (model_t){.blank = true, .fail = true};
    assert(!execute_layout(0, true, format_fixture, &model)); /* different card */
    assert(!model.calls && !unlink(SD_RECEIPT));
    assert(!execute_layout(0, true, format_fixture, &model)); /* not all zero */
    assert(model.calls == 1 && !mounted && access(SD_RECEIPT, F_OK));
    check_first_setup();
    assert(!deneb_sd_acquire(&lease));
    deneb_sd_release(&lease);
}

/* First-use setup exercises the Linux claim, partitioning, filesystem
 * requests and final release. Never run a real filesystem formatter or
 * mount in this host test: mke2fs is a stand-in and mounts are modelled. */
bool confirmed_backend(void *ctx, format_step_t step, uint64_t diskseq,
                       const deneb_sd_layout_t *layout)
{
    assert(confirmed_model);
    if (ctx && step != SD_MOUNT_BOTH &&
        !format_ext4(ctx, step, diskseq, layout))
        return false;
    return format_fixture(confirmed_model, step, diskseq, layout);
}

/* The public reformat path: one confirmation, the caller's exclusive lock
 * throughout, every stage once, and the card accepted again. */
static void check_confirmed_format(void)
{
    deneb_sd_layout_t layout;
    model_t model = {0};
    confirmed_model = &model;
    assert(deneb_sd_format_supported());
    assert(!rename("./old-volume", "./older-volume"));
    put(SD_DATA "/owner.gcode", "owner");
    deneb_sd_lease_t lease;
    assert(!deneb_sd_acquire(&lease));
    assert(deneb_sd_format_lock() < 0 && !deneb_sd_format_offer(&layout));
    deneb_sd_release(&lease);

    uint64_t token = deneb_sd_format_offer(&layout);
    assert(token && layout.data_sectors == 5713300);
    assert(deneb_sd_format(token, -1) == DENEB_SD_UNKNOWN);
    int lock = deneb_sd_format_lock();
    assert(lock >= 0 && deneb_sd_format(token, lock) == DENEB_SD_UNKNOWN); /* consumed */
    assert(!close(lock));
    assert(!model.calls && !access(SD_DATA "/owner.gcode", F_OK));

    /* Another descriptor holds the lock, shared or exclusive. */
    token = deneb_sd_format_offer(&layout);
    int other = open(SD_LOCK, O_RDWR | O_CLOEXEC);
    lock = deneb_sd_format_lock();
    assert(token && other >= 0 && lock >= 0);
    assert(deneb_sd_format(token, other) == DENEB_SD_UNKNOWN && !close(other));
    token = deneb_sd_format_offer(&layout);
    assert(!token && !close(lock)); /* maintenance holds the card */
    token = deneb_sd_format_offer(&layout);
    lock = deneb_sd_format_lock();
    other = deneb_background_action_share(SD_LOCK);
    assert(other < 0 && lock >= 0);
    int shared = open(SD_LOCK, O_RDWR | O_CLOEXEC);
    assert(shared >= 0 && !close(lock) && !flock(shared, LOCK_SH | LOCK_NB));
    assert(deneb_sd_format(token, shared) == DENEB_SD_UNKNOWN && !close(shared));
    assert(!model.calls && !access(SD_DATA "/owner.gcode", F_OK));

    token = deneb_sd_format_offer(&layout);
    lock = deneb_sd_format_lock();
    assert(token && lock >= 0);
    assert(deneb_sd_format(token, lock) == DENEB_SD_READY);
    assert(model.calls == SD_MOUNT_BOTH && deneb_background_action_running(SD_LOCK));
    assert(deneb_sd_format(token, lock) == DENEB_SD_UNKNOWN && model.calls == SD_MOUNT_BOTH);
    assert(!close(lock) && !deneb_background_action_running(SD_LOCK));
    assert(access(SD_DATA "/owner.gcode", F_OK) && !access(SD_SPOOL, F_OK));
    assert(!deneb_sd_acquire(&lease));
    deneb_sd_release(&lease);
    field_t saved;
    assert(!receipt_field(saved) && saved[0] == 'a');
    confirmed_model = NULL;
}

static int clean(const char *name, const struct stat *st, int type, struct FTW *walk)
{
    (void)st;
    (void)type;
    (void)walk;
    return remove(name);
}

int main(void)
{
    char tmp[] = "./storage-XXXXXX";
    umask(077);
    assert(mkdtemp(tmp) && !chdir(tmp));
    const char *dirs[] = {"sys", "sys/class", "sys/class/block", "dev", "etc",
                          "tmp", "home", SD_DATA};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i)
        assert(!mkdir(dirs[i], 0700));
    marker_gate = mmap(NULL, 2 * sizeof(*marker_gate), PROT_READ | PROT_WRITE,
                       MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(marker_gate != MAP_FAILED);
    atomic_init(marker_gate, 0);
    marker_reads = marker_gate + 1;
    atomic_init(marker_reads, 0);
    check_scan();
    check_inventory();
    check_partition_table();
    check_mkfs_wait();
    check_acceptance();
    check_job();
    check_replacement();
    check_maintenance();
    check_mount();
    check_removed_card();
    check_format();
    check_confirmed_format();
    assert(!munmap(marker_gate, 2 * sizeof(*marker_gate)));
    assert(!chdir("..") && !nftw(tmp, clean, 8, FTW_DEPTH | FTW_PHYS));
    return 0;
}
