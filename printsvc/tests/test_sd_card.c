/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include "job_control.h"

/* No privileges, mounts or real devices. Simulate the kernel's st_dev only
 * for the fixture data directory. Keep all production validation in place. */
static int fixture_stat(int fd, struct stat *st);
static int fixture_sync(int fd);
static int fixture_current(int fd, const char *name, struct stat *st, int flags);
static int fixture_link(int from, const char *name, int to, const char *target, int flags);
#define DENEB_SD_ROOT "."
#define fstat fixture_stat
#define fstatat fixture_current
#define fsync fixture_sync
#define linkat fixture_link
#include "../../common/print/sd_card.c"
#undef linkat
#undef fsync
#undef fstat
#undef fstatat

#define P1 SD_SYS "/mmcblk0p1"
#define P2 SD_SYS "/mmcblk0p2"
#define CID SD_SYS "/device/cid"

static int swap_during_write;
static int competing_writer;
static dev_t mounted;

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
    if (!result && mounted && S_ISDIR(st->st_mode) &&
        !stat(SD_DATA, &data) && st->st_ino == data.st_ino)
        st->st_dev = mounted;
    return result;
}

static int fixture_current(int fd, const char *name, struct stat *st, int flags)
{
    int result = fstatat(fd, name, st, flags);
    if (!result && mounted && !strcmp(name, SD_DATA))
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

static void check_scan(void)
{
    int fd = open(SD_DEVICE, O_CREAT | O_RDWR, 0600);
    assert(fd >= 0 && !ftruncate(fd, 32769));
    assert(inspect_bytes(fd, 32769) == DENEB_SD_EMPTY);
    assert(!lseek(fd, 0, SEEK_SET));
    assert(inspect_bytes(fd, 32770) == DENEB_SD_UNKNOWN);
    assert(pwrite(fd, "x", 1, 32768) == 1);
    assert(!lseek(fd, 0, SEEK_SET));
    assert(inspect_bytes(fd, 32769) == DENEB_SD_NO_VOLUME);
    assert(!close(fd));
}

static void check_inventory(void)
{
    assert(deneb_sd_inspect(NULL, false) == DENEB_SD_MISSING);
    assert(deneb_sd_acquire(&(deneb_sd_lease_t)DENEB_SD_LEASE_INIT) < 0);
    assert(!mkdir(SD_SYS, 0700));
    assert(!mkdir(SD_SYS "/device", 0700));
    put(SD_SYS "/device/type", "MMC\n");
    put(SD_SYS "/dev", "179:0\n");
    put(SD_SYS "/size", "7812500\n");
    put(SD_SYS "/ro", "0\n");
    identity(CID, 'a');
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
    put(SD_SYS "/device/type", "SD\n");
    put(SD_SYS "/size", "7812499\n");
    assert(deneb_sd_prepare() == DENEB_SD_TOO_SMALL);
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
    assert(deneb_sd_inspect(NULL, true) == DENEB_SD_UNKNOWN); /* regular file */
    put(SD_SYS "/ro", "1");
    assert(deneb_sd_prepare() == DENEB_SD_READ_ONLY);
    put(SD_SYS "/ro", "0");

    assert(!mkdir(P1, 0700));
    put(P1 "/partition", "1\n");
    put(P1 "/dev", "179:1\n");
    put(P1 "/ro", "0\n");
    assert(deneb_sd_prepare() == DENEB_SD_NO_VOLUME);
    assert(!mkdir(P2, 0700));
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
    deneb_sd_info_t info;
    assert(deneb_sd_inspect(&info, true) == DENEB_SD_FIRST_USE);
    assert(info.partitions == 2 && info.data_partition == 2 && info.sectors == 7812500);
    assert(access(SD_RECEIPT, F_OK) < 0);
}

static void check_acceptance(void)
{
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
    identity(CID, 'A');
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    identity(CID, 'b');
    assert(deneb_sd_prepare() == DENEB_SD_CHANGED);
    assert(deneb_sd_acquire(&(deneb_sd_lease_t)DENEB_SD_LEASE_INIT) < 0);
    identity(CID, 'a');
    assert(deneb_sd_prepare() == DENEB_SD_READY);
    assert(!chmod(SD_RECEIPT, 0666));
    assert(deneb_sd_prepare() == DENEB_SD_UNKNOWN);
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

static void check_job(void)
{
    deneb_print_service_t svc;
    deneb_print_service_init(&svc);
    char reply[128];
    deneb_command_t cmd = {.type = DENEB_COMMAND_JOB, .file = "test.gcode"};
    assert(deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(!deneb_background_action_running(SD_LOCK)); /* open failure */
    put(cmd.file, "; fixture\n");
    identity(CID, 'b');
    assert(deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(!svc.job_active && strstr(reply, "storage unavailable"));
    identity(CID, 'a');
    assert(!deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)));
    assert(svc.job_active && deneb_background_action_running(SD_LOCK));
    svc.status.fault = 1;
    assert(deneb_print_service_poll_job(&svc) < 0);
    assert(!deneb_background_action_running(SD_LOCK));
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    assert(!deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)));
    deneb_print_service_close(&svc);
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
    assert(!close(maintenance));
    mounted = 0;
    assert(deneb_sd_acquire(&(deneb_sd_lease_t)DENEB_SD_LEASE_INIT) < 0);
    assert(!deneb_background_action_running(SD_LOCK));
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
    check_scan();
    check_inventory();
    check_acceptance();
    check_job();
    check_maintenance();
    assert(!chdir("..") && !nftw(tmp, clean, 8, FTW_DEPTH | FTW_PHYS));
    return 0;
}
