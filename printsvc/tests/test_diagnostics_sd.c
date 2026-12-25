/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "diagnostics_log.h"
#include "diagnostics_export.h"
#include "diagnostics_sd.h"
#include "sd_card.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define LOGS "card/deneb-logs"
#define CURRENT LOGS "/" DENEB_SD_LOG_NAME
#define PREVIOUS CURRENT DENEB_DIAG_PREVIOUS_SUFFIX
#define GENERATION (512 * 1024)

/* Only the lease boundary is substituted. All directory, file, rotation
 * and readback operations use ordinary files under the temporary root. */
static int acquired, released, checks, stale_at;
static bool ready = true;
bool __wrap_deneb_sd_log_partition_current(const deneb_sd_lease_t *lease, int logs)
{
    /* This fixture uses one filesystem. test_sd_card covers split media. */
    (void)lease;
    (void)logs;
    abort();
}
#ifndef DENEB_STORAGE_SESSION
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static sem_t first_release, writer_done;
static bool notify_release;

/* Observe completion without changing the daemon's detached thread or
 * its bounded shutdown. Only one writer may be started at a time. */
static void *(*writer_entry)(void *);
static void *watch_writer(void *arg)
{
    void *result = writer_entry(arg);
    assert(!sem_post(&writer_done));
    return result;
}

int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int __wrap_pthread_create(pthread_t *id, const pthread_attr_t *attr,
                          void *(*entry)(void *), void *arg)
{
    writer_entry = entry;
    return __real_pthread_create(id, attr, watch_writer, arg);
}

static void wait_for(sem_t *event)
{
    /* CTest bounds the whole test. Synchronize on the actual event. */
    while (sem_wait(event))
        assert(errno == EINTR);
}

static void finish_writer(void)
{
    deneb_diagnostics_log_close();
    wait_for(&writer_done);
}

int __wrap_deneb_sd_pin_approval(void)
{
    return open("approval", O_RDONLY | O_CLOEXEC);
}

bool __wrap_deneb_sd_approval_current(int pin)
{
    struct stat held, now;
    assert(acquired == released + 1 && !fstat(pin, &held));
    return !stat("approval", &now) && held.st_ino == now.st_ino;
}
#endif

/* Both the writer and the exporter use the lease that waits for a busy card. */
int __wrap_deneb_sd_acquire_action(deneb_sd_lease_t *lease, bool enroll)
{
    assert(!enroll);
#ifndef DENEB_STORAGE_SESSION
    assert(!pthread_mutex_lock(&gate));
    assert(!pthread_mutex_unlock(&gate));
#endif
    assert(acquired == released);
    if (!ready)
        return -1;
    lease->volume = open("card", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(lease->volume >= 0);
    ++acquired;
    return 0;
}

bool __wrap_deneb_sd_lease_current(const deneb_sd_lease_t *lease)
{
    assert(lease->volume >= 0 && acquired == released + 1);
    if (++checks == stale_at)
        ready = false;
    return ready;
}

void __wrap_deneb_sd_release(deneb_sd_lease_t *lease)
{
    if (lease->volume == -1 && lease->lock == -1)
        return; /* The idle service also closes its unused job lease. */
    assert(acquired == released + 1);
    assert(!close(lease->volume));
    ++released;
#ifndef DENEB_STORAGE_SESSION
    if (notify_release) {
        notify_release = false;
        assert(!sem_post(&first_release));
    }
#endif
}

static off_t bytes(const char *path)
{
    struct stat st;
    assert(!stat(path, &st));
    return st.st_size;
}

static bool contains(const char *path, const char *marker)
{
    FILE *file = fopen(path, "r");
    assert(file);
    bool found = false;
    char buf[2048];
    while (fgets(buf, sizeof(buf), file))
        if (strstr(buf, marker))
            found = true;
    assert(!ferror(file) && !fclose(file));
    return found;
}

static unsigned descriptor_count(void)
{
    DIR *dir = opendir("/proc/self/fd");
    assert(dir);
    unsigned count = 0;
    errno = 0;
    while (readdir(dir))
        ++count;
    assert(!errno && !closedir(dir));
    return count;
}

#ifdef DENEB_STORAGE_SESSION
#define main session_main
#include "../src/storage_session.c"
#undef main

static unsigned prepares, syncs, fail_sync;
static bool permit = true;
static bool replace_log, replace_dir, expose_dir;
static bool fail_write, occupy_name;
static const char *swap_slot;
static bool fail_tail_read;
static bool replace_after_read, replace_after_write;
static bool interrupt_copy;
static bool occupy_backup;
static unsigned fail_move;
int __real_renameat2(int from, const char *old, int to, const char *name, unsigned flags);
int __wrap_renameat2(int from, const char *old, int to, const char *name, unsigned flags)
{
    assert(from == to && flags == RENAME_NOREPLACE);
    if (occupy_backup && !strcmp(name, DENEB_SD_LOG_NAME DENEB_DIAG_PREVIOUS_SUFFIX)) {
        occupy_backup = false;
        FILE *other = fopen(PREVIOUS, "wx");
        assert(other && fputs("private\n", other) >= 0 && !fclose(other));
    }
    if (fail_move && !--fail_move) {
        errno = EIO;
        return -1;
    }
    return __real_renameat2(from, old, to, name, flags);
}

ssize_t __real_pwrite(int fd, const void *data, size_t length, off_t offset);
ssize_t __wrap_pwrite(int fd, const void *data, size_t length, off_t offset)
{
    if (interrupt_copy && offset > (off_t)(sizeof(DENEB_SD_LOG_HEADER) - 1)) {
        interrupt_copy = false;
        errno = ENOSPC;
        return -1;
    }
    return __real_pwrite(fd, data, length, offset);
}

ssize_t __real_pread(int fd, void *data, size_t length, off_t offset);
ssize_t __wrap_pread(int fd, void *data, size_t length, off_t offset)
{
    if (fail_tail_read && offset > 0) {
        fail_tail_read = false;
        errno = EIO;
        return -1;
    }
    ssize_t n = __real_pread(fd, data, length, offset);
    if (replace_after_read && n > (ssize_t)sizeof(DENEB_SD_LOG_HEADER)) {
        replace_after_read = false;
        assert(!rename(CURRENT, "old.log"));
        assert(!close(open(CURRENT, O_WRONLY | O_CREAT | O_EXCL, 0600)));
    }
    return n;
}

ssize_t __real_write(int fd, const void *data, size_t length);
ssize_t __wrap_write(int fd, const void *data, size_t length)
{
    if (fail_write) {
        errno = ENOSPC;
        return -1;
    }
    ssize_t n = __real_write(fd, data, length);
    if (replace_after_write && n > 0) {
        replace_after_write = false;
        assert(!rename(CURRENT, "old.log"));
        assert(!close(open(CURRENT, O_WRONLY | O_CREAT | O_EXCL, 0600)));
    }
    return n;
}

deneb_sd_state_t deneb_sd_prepare(void)
{
    ++prepares;
    return permit ? DENEB_SD_READY : DENEB_SD_CHANGED;
}

deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *info, bool scan)
{
    assert(!scan);
    info->partitions = 2;
    info->data_partition = ready ? 1 : 0;
    return ready ? DENEB_SD_READY : DENEB_SD_NO_VOLUME;
}

int __real_fsync(int fd);
int __wrap_fsync(int fd)
{
    if (++syncs == fail_sync) {
        errno = EIO;
        return -1;
    }
    if (occupy_name && syncs == 1)
        assert(!close(open(CURRENT, O_WRONLY | O_CREAT | O_EXCL, 0600)));
    if (expose_dir && syncs == 1)
        assert(!chmod(LOGS, 0770));
    if (syncs == 1 && swap_slot) {
        assert(!rename(swap_slot, "original") || errno == ENOENT);
        assert(!rename("replacement", swap_slot));
    }
    if (syncs == 1 && replace_log) {
        assert(!rename(CURRENT, "old.log"));
        assert(!close(open(CURRENT, O_WRONLY | O_CREAT | O_EXCL, 0600)));
    }
    if (syncs == 3 && replace_dir) {
        assert(!rename(LOGS, "old-dir") && !mkdir(LOGS, 0700));
    }
    return __real_fsync(fd);
}

static char *args[] = {"deneb-storage-session", "--use-existing", "extra", NULL};

static bool attempt(void)
{
    return session_main(2, args) == 0;
}

static void expect_probe_failure(const char *expected)
{
    assert(!fflush(stdout));
    int saved = dup(STDOUT_FILENO);
    FILE *result = tmpfile();
    assert(saved >= 0 && result && dup2(fileno(result), STDOUT_FILENO) == STDOUT_FILENO);
    assert(session_main(2, args) == 1 && !fflush(stdout));
    assert(dup2(saved, STDOUT_FILENO) == STDOUT_FILENO && !close(saved));
    rewind(result);
    char line[160];
    assert(fgets(line, sizeof(line), result));
    const char *status = strstr(line, "log_probe=");
    assert(status && !strcmp(status, expected));
    assert(!fclose(result));
}

static void failed_open_tests(void)
{
    FILE *file = fopen(CURRENT, "wx");
    assert(file && fputs(DENEB_SD_LOG_HEADER, file) >= 0);
    assert(!fseek(file, 4096, SEEK_SET) && fputc('\n', file) >= 0 && !fclose(file));
    assert(!close(open(PREVIOUS, O_WRONLY | O_CREAT | O_EXCL, 0600)));
    unsigned before = descriptor_count();
    /* The first pin succeeds but the empty previous file is refused. */
    for (int i = 0; i < 8; ++i)
        assert(deneb_sd_log_probe() < 0);
    assert(descriptor_count() == before);
    file = fopen(PREVIOUS, "w");
    assert(file && fputs(DENEB_SD_LOG_HEADER "previous\n", file) >= 0 && !fclose(file));
    /* Both pins succeed before the log opener fails reading the tail. */
    for (int i = 0; i < 8; ++i) {
        fail_tail_read = true;
        assert(deneb_sd_log_probe() < 0 && !fail_tail_read);
    }
    assert(descriptor_count() == before && acquired == released);
    assert(!unlink(CURRENT) && !unlink(PREVIOUS));
}

static void session_tests(void)
{
    assert(session_main(1, args) == 2 && session_main(3, args) == 2);
    assert(session_main(2, (char *[]){"test", "--other", NULL}) == 2);
    assert(!prepares && !acquired);
    permit = false;
    assert(!attempt() && !acquired);
    permit = true;
    failed_open_tests();
    /* No empty live file after an interrupted first append. A name taken
     * during the sync belongs to someone else, even when it is empty. */
    fail_write = true;
    assert(!attempt() && access(CURRENT, F_OK));
    fail_write = false;
    occupy_name = true;
    assert(!attempt() && !bytes(CURRENT) && !unlink(CURRENT));
    occupy_name = false;
    const char *orphan = LOGS "/." DENEB_SD_LOG_NAME ".00.tmp";
    /* If the directory becomes shared after staging, neither publish
     * nor unlink by name. Leave the staged bytes for recovery. */
    syncs = 0;
    expose_dir = true;
    assert(!attempt() && syncs == 1 && access(CURRENT, F_OK) && errno == ENOENT);
    expose_dir = false;
    assert(contains(orphan, "event=storage_probe"));
    assert(!chmod(LOGS, 0700) && !unlink(orphan));
    assert(!close(open(orphan, O_WRONLY | O_CREAT | O_EXCL, 0600)));
    const off_t probe_size = sizeof("event=storage_probe component=deneb-printsvc\n") - 1;
    for (unsigned i = 1; i <= 3; i++) {
        syncs = 0;
        fail_sync = i;
        expect_probe_failure(i == 1 ? "log_probe=failed\n" : "log_probe=unconfirmed\n");
        assert(syncs == i);
        if (i == 1) {
            assert(access(CURRENT, F_OK) && errno == ENOENT);
        } else {
            assert(contains(CURRENT, "event=storage_probe"));
            assert(bytes(CURRENT) == (off_t)sizeof(DENEB_SD_LOG_HEADER) - 1 + probe_size);
            if (i == 2)
                assert(!unlink(CURRENT));
        }
    }
    assert(!bytes(orphan) && !unlink(orphan));
    /* A direct append is already visible before even its first sync. */
    off_t length = bytes(CURRENT);
    syncs = 0;
    fail_sync = 1;
    expect_probe_failure("log_probe=unconfirmed\n");
    assert(syncs == 1 && bytes(CURRENT) == length + probe_size);
    fail_sync = 0;
    syncs = 0;
    replace_log = true;
    expect_probe_failure("log_probe=unconfirmed\n");
    assert(!bytes(CURRENT) && !unlink("old.log"));
    replace_log = false;
    assert(!attempt() && !bytes(CURRENT) && !unlink(CURRENT));
    syncs = 0;
    replace_dir = true;
    expect_probe_failure("log_probe=unconfirmed\n");
    assert(access(CURRENT, F_OK));
    assert(!rmdir(LOGS) && !rename("old-dir", LOGS));
    replace_dir = false;
    stale_at = checks + 2;
    expect_probe_failure("log_probe=unconfirmed\n");
    assert(!ready);
    ready = true;
    syncs = 0;
    assert(attempt() && syncs == 3 && contains(CURRENT, "event=storage_probe"));
    assert(!unlink(CURRENT));

    /* The production writer syncs the directory at publish, even without
     * probe readback. A failed directory sync must leave the live file. */
    int dir = open(LOGS, O_RDONLY | O_DIRECTORY);
    assert(dir >= 0 && !flock(dir, LOCK_EX | LOCK_NB));
    deneb_diag_event_t event = { .text = "event=log_open component=deneb-printsvc\n" };
    event.length = strlen(event.text);
    syncs = 0;
    fail_sync = 2;
    assert(deneb_diagnostics_write_sd_record(dir, &event, false) == DENEB_SD_LOG_UNCONFIRMED);
    assert(syncs == 2);
    assert(contains(CURRENT, "event=log_open"));
    fail_sync = syncs = 0;
    assert(!deneb_diagnostics_write_sd_record(dir, &event, false) && !syncs);
    /* Replace the live name after normalization reads the last line, and
     * again during the append. The replacement must never receive data. */
    length = bytes(CURRENT);
    replace_after_read = true;
    assert(deneb_diagnostics_write_sd_record(dir, &event, false) < 0);
    assert(!replace_after_read && !bytes(CURRENT) && bytes("old.log") == length);
    assert(!unlink(CURRENT) && !rename("old.log", CURRENT));
    replace_after_write = true;
    assert(deneb_diagnostics_write_sd_record(dir, &event, false) == DENEB_SD_LOG_UNCONFIRMED);
    assert(!replace_after_write && !bytes(CURRENT) && bytes("old.log") == length + (off_t)event.length);
    assert(!unlink("old.log"));
    assert(!close(dir) && !unlink(CURRENT));
}
#else
#define main service_main
#include "../src/main.c"
#undef main

static bool fail_queue, drop_next;
static unsigned starts, sends;
static unsigned fail_receive;
static _Thread_local bool measure_drain;
static _Thread_local long drain_ns;

int __real_nanosleep(const struct timespec *, struct timespec *);
int __wrap_nanosleep(const struct timespec *delay, struct timespec *left)
{
    if (!measure_drain)
        return __real_nanosleep(delay, left);
    assert(!delay->tv_sec && delay->tv_nsec > 0 && delay->tv_nsec <= 200000000 - drain_ns);
    drain_ns += delay->tv_nsec;
    return 0;
}

ssize_t __real_recvmsg(int, struct msghdr *, int);
ssize_t __wrap_recvmsg(int fd, struct msghdr *msg, int flags)
{
    ssize_t n = __real_recvmsg(fd, msg, flags);
    if (n > 0 && fail_receive && !--fail_receive) {
        errno = EIO;
        return -1;
    }
    return n;
}

static _Atomic time_t test_time;
int __real_clock_gettime(clockid_t, struct timespec *);
int __wrap_clock_gettime(clockid_t clock, struct timespec *ts)
{
    time_t now = test_time;
    if (clock != CLOCK_MONOTONIC || !now)
        return __real_clock_gettime(clock, ts);
    *ts = (struct timespec){.tv_sec = now};
    return 0;
}

ssize_t __real_sendmsg(int, const struct msghdr *, int);
ssize_t __wrap_sendmsg(int fd, const struct msghdr *msg, int flags)
{
    assert((flags & MSG_DONTWAIT) && (flags & MSG_NOSIGNAL));
    ++sends;
    if (drop_next) {
        drop_next = false;
        errno = EAGAIN;
        return -1;
    }
    return __real_sendmsg(fd, msg, flags);
}

int __real_socketpair(int, int, int, int *);
int __wrap_socketpair(int domain, int type, int protocol, int *fds)
{
    ++starts;
    return fail_queue ? -1 : __real_socketpair(domain, type, protocol, fds);
}

static unsigned receipt_checks, motion_opens, status_runs;
static const char *blocked_reason;
static const char *startup_hex = "controller.hex";
static bool dry_run;
bool __real_deneb_plate_restore(deneb_print_service_t *, const char *);
bool __wrap_deneb_plate_restore(deneb_print_service_t *svc, const char *directory)
{
    assert(!strcmp(directory, "/etc/deneb"));
    return __real_deneb_plate_restore(svc, "settings");
}

deneb_motion_fw_result_t __real_deneb_motion_firmware_check_cache(
    const char *, const char *, char [65]);
deneb_motion_fw_result_t __wrap_deneb_motion_firmware_check_cache(
    const char *hex, const char *cache, char digest[65])
{
    assert(!strcmp(hex, "/usr/share/deneb/motion-controller/stock/cygnus-marlin.hex"));
    assert(!strcmp(cache, "/etc/deneb/motion-controller-firmware.sha256") && digest);
    ++receipt_checks;
    return __real_deneb_motion_firmware_check_cache(startup_hex, "receipt", digest);
}

int __wrap_deneb_print_service_open_motion(deneb_print_service_t *svc)
{
    assert(!blocked_reason && !svc->status.fault && !svc->serial_ready);
    assert(svc->status.plate_id);
    ++motion_opens;
    return 0;
}

int deneb_printsvc_ipc_run(deneb_print_service_t *svc, const volatile sig_atomic_t *stop)
{
    assert(svc->job_policy_dir && !strcmp(svc->job_policy_dir, "/etc/deneb"));
    assert(!svc->serial_ready && !*stop && deneb_sd_log_running() == !fail_queue);
    ++status_runs;
    if (blocked_reason) {
        char frame[1536], reply[256];
        assert(svc->status.fault && svc->status.state == DENEB_PRINT_STATE_ERROR);
        assert(!svc->startup_heat_off);
        assert(deneb_status_serialize_frame(&svc->status, frame, sizeof(frame)) > 0);
        assert(strstr(frame, "\"denebErrorKey\":\"controller_unverified\"") &&
               strstr(frame, blocked_reason) && strstr(frame, "\"headMissing\":true") &&
               strstr(frame, "\"bedMissing\":true"));
        assert(deneb_printsvc_ipc_handle_frame(svc, "ABORT<{}", reply, sizeof(reply)) < 0);
        assert(strstr(reply, blocked_reason) && svc->status.fault);
        assert(deneb_printsvc_ipc_handle_frame(svc, "JOB<{}", reply, sizeof(reply)) < 0);
        assert(strstr(reply, blocked_reason) && !svc->job_active);
    } else {
        assert(!svc->status.fault && svc->status.state == DENEB_PRINT_STATE_IDLE);
        /* Every start with a controller first switches the heaters off. */
        assert(svc->startup_heat_off == !dry_run);
    }
    if (fail_queue)
        return -1;
    assert(!raise(SIGTERM) && *stop && deneb_sd_log_running());
    return 0;
}

static void check_blocked_start(char **argv)
{
    unsigned before = status_runs, opens = motion_opens;
    assert(service_main(1, argv) == -1 && !deneb_sd_log_running());
    assert(motion_opens == opens && status_runs == before + 1 && receipt_checks == status_runs);
}

static void service_shutdown(void)
{
    char *argv[] = {"deneb-printsvc", "--dry-run", NULL};
    char *program[] = {"deneb-printsvc", "--dry-run", "--program-motion-firmware", NULL};
    int saved = dup(STDERR_FILENO);
    int err = open("startup", O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(saved >= 0 && err >= 0 && dup2(err, STDERR_FILENO) >= 0 && !close(err));
    fail_queue = true;
    assert(service_main(3, program) == 2 && !receipt_checks && !starts);
    /* The settings directory is missing. Stop before checking firmware,
     * opening motion or serving a status that would report a clear plate. */
    assert(service_main(1, argv) == 1 && !deneb_sd_log_running());
    assert(!receipt_checks && !motion_opens && !status_runs);
    assert(!fflush(stderr) && contains("startup", "build plate record unavailable"));
    assert(!mkdir("settings", 0700));
    assert(!close(open("settings/plate-occupied", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    blocked_reason = "Controller firmware verification unavailable";
    check_blocked_start(argv);
    assert(!fflush(stderr) && contains("startup", "diagnostics unavailable at startup"));
    assert(contains("startup", blocked_reason));
    FILE *hex = fopen("controller.hex", "wx");
    assert(hex && fputs("fixture", hex) >= 0 && !fclose(hex));
    blocked_reason = "No matching controller firmware receipt";
    check_blocked_start(argv);
    assert(!fflush(stderr) && contains("startup", blocked_reason));
    assert(!mkdir("receipt", 0700));
    check_blocked_start(argv);
    assert(!rmdir("receipt") && !mkfifo("receipt", 0600));
    check_blocked_start(argv);
    assert(!unlink("receipt"));
    char digest[65];
    assert(!deneb_motion_firmware_hash_file("controller.hex", digest));
    FILE *receipt = fopen("receipt", "wx");
    assert(receipt && fprintf(receipt, "%064d\n", 0) == 65 && !fclose(receipt));
    check_blocked_start(argv);
    receipt = fopen("receipt", "w");
    assert(receipt && fprintf(receipt, "%s\nextra", digest) == 70 && !fclose(receipt));
    check_blocked_start(argv);
    assert(!truncate("receipt", 65) && !rename("receipt", "actual") && !symlink("actual", "receipt"));
    check_blocked_start(argv);
    assert(!unlink("receipt") && !rename("actual", "receipt"));
    /* A receipt matching a different image cannot stand in for the
     * pinned firmware that the installed verifier actually checks. */
    blocked_reason = "Controller firmware differs from the pinned image";
    check_blocked_start(argv);
    assert(!fflush(stderr) && contains("startup", blocked_reason));
    blocked_reason = "Controller firmware verification unavailable";
    assert(!unlink("controller.hex") && !symlink(TEST_STOCK_HEX, "controller.hex"));
    assert(!deneb_motion_firmware_hash_file(TEST_STOCK_HEX, digest));
    receipt = fopen("receipt", "w");
    assert(receipt && fprintf(receipt, "%s\n", digest) == 65 && !fclose(receipt));
    check_blocked_start(argv);
    assert(!unlink("controller.hex") && !mkfifo("controller.hex", 0600));
    check_blocked_start(argv);
    assert(!unlink("controller.hex"));
    startup_hex = TEST_STOCK_HEX;
    blocked_reason = NULL;
    assert(service_main(1, argv) == -1 && motion_opens == 1 && !deneb_sd_log_running());
    /* Recheck the receipt on every restart, including after a valid boot. */
    assert(!rename("receipt", "removed"));
    blocked_reason = "No matching controller firmware receipt";
    check_blocked_start(argv);
    assert(!rename("removed", "receipt"));
    assert(!unlink("settings/plate-occupied") && !rmdir("settings"));
    blocked_reason = NULL;
    fail_queue = false;
    ready = false;
    assert(!deneb_diagnostics_log_open(NULL));
    finish_writer();
    assert(!fflush(stderr) && contains("startup", "cannot save diagnostics") && access(CURRENT, F_OK));
    assert(!contains("startup", "microSD diagnostics writable"));
    ready = true;
    dry_run = true;
    assert(!service_main(2, argv) && !deneb_sd_log_running());
    assert(motion_opens == 1 && !unlink("receipt"));
    wait_for(&writer_done);
    assert(!fflush(stderr) && dup2(saved, STDERR_FILENO) >= 0 && !close(saved));
    assert(contains("startup", "microSD diagnostics writable") && !unlink("startup"));
    assert(contains(CURRENT, "event=log_open") && contains(CURRENT, "event=log_close"));
    assert(!unlink(CURRENT));
}

static void queue_recovery(void)
{
    deneb_status_t status = {0};
    deneb_command_t command = {0};
    int saved = dup(STDERR_FILENO);
    FILE *report = tmpfile();
    assert(saved >= 0 && report && dup2(fileno(report), STDERR_FILENO) >= 0);
    test_time = 100;
    unsigned before = starts;
    fail_queue = true;
    assert(deneb_diagnostics_log_open(NULL) < 0);
    test_time = 159;
    deneb_diagnostics_log_status(&status, 0);
    assert(starts == before + 1 && !deneb_sd_log_running());
    test_time = 160;
    deneb_diagnostics_log_command(&command, 0, 1);
    assert(starts == before + 2 && !deneb_sd_log_running());
    fail_queue = false;
    test_time = 219;
    deneb_diagnostics_log_status(&status, 0);
    assert(starts == before + 2 && !deneb_sd_log_running());
    test_time = 220;
    deneb_diagnostics_log_command(&command, 0, 1);
    assert(starts == before + 3 && deneb_sd_log_running());

    /* A rejected packet must leave this same status eligible immediately.
     * A successful retry must restore the usual heartbeat suppression. */
    before = sends;
    drop_next = true;
    deneb_diagnostics_log_status(&status, 0);
    assert(!drop_next && sends == before + 1);
    drop_next = true;
    deneb_diagnostics_log_status(&status, 0);
    assert(!drop_next && sends == before + 2);
    deneb_diagnostics_log_status(&status, 0);
    assert(sends == before + 3);
    deneb_diagnostics_log_status(&status, 0);
    assert(sends == before + 3);
    finish_writer();
    assert(!fflush(stderr) && dup2(saved, STDERR_FILENO) >= 0 && !close(saved));
    rewind(report);
    char line[256];
    /* The writer can wake between the two rejected attempts. */
    unsigned rejected = 0;
    while (fgets(line, sizeof(line), report)) {
        if (!strcmp(line, "deneb-printsvc: diagnostics queue rejected 1 send attempt\n"))
            ++rejected;
        if (!strcmp(line, "deneb-printsvc: diagnostics queue rejected 2 send attempts\n"))
            rejected += 2;
    }
    assert(rejected == 2 && !ferror(report) && !fclose(report));
    assert(contains(CURRENT, "event=command") && contains(CURRENT, "event=status"));
    assert(!unlink(CURRENT));
    fail_queue = true;
    assert(deneb_diagnostics_log_open(NULL) < 0);
    deneb_diagnostics_log_close();
    fail_queue = false;
    unsigned before_retry = starts;
    test_time += 120;
    deneb_diagnostics_log_status(&status, 0);
    assert(!deneb_sd_log_running() && starts == before_retry);
    test_time = 0;
}

static void receiver_recovery(void)
{
    unsigned descriptors = descriptor_count(), before = starts;
    deneb_status_t status = {0};
    test_time = 300;
    fail_receive = 2; /* Lose the status after receiving log_open. */
    assert(!deneb_diagnostics_log_open(NULL));
    test_time = 355; /* An unchanged status would normally be suppressed until 415. */
    deneb_diagnostics_log_status(&status, 0);
    wait_for(&writer_done);
    assert(!fail_receive && !deneb_sd_log_running());
    assert(contains(CURRENT, "event=log_open") && !contains(CURRENT, "event=status"));
    test_time = 359;
    deneb_diagnostics_log_status(&status, 0);
    assert(starts == before + 1);
    test_time = 360;
    deneb_diagnostics_log_status(&status, 0);
    assert(starts == before + 2 && deneb_sd_log_running());
    finish_writer();
    assert(contains(CURRENT, "event=status") && !unlink(CURRENT));
    assert(descriptor_count() == descriptors);

    /* Shutdown after a receiver failure must cancel any future retry. */
    fail_receive = 1;
    assert(!deneb_diagnostics_log_open(NULL));
    wait_for(&writer_done);
    deneb_diagnostics_log_close();
    test_time += 120;
    deneb_diagnostics_log_status(&status, 1);
    assert(starts == before + 3 && descriptor_count() == descriptors);
    test_time = 0;
}

static void change_approval(bool first_use)
{
    int before = acquired;
    if (first_use)
        assert(!unlink("approval"));
    notify_release = true;
    assert(!pthread_mutex_lock(&gate));
    assert(!deneb_diagnostics_log_open(NULL));
    deneb_diag_event_t old = {.text = "previous job\n", .length = 13};
    deneb_sd_log_enqueue(&old);
    assert(!close(open("replacement", O_CREAT | O_EXCL | O_RDWR, 0600)));
    assert(!rename("replacement", "approval"));
    assert(!pthread_mutex_unlock(&gate));
    wait_for(&first_release);
    finish_writer();
    assert(acquired == before + 2 && released == acquired);
    assert(contains(CURRENT, "event=log_close") && !contains(CURRENT, "event=log_open"));
    assert(!contains(CURRENT, "previous job") && !unlink(CURRENT));
}

static void stalled_shutdown(void)
{
    /* The writer cannot finish log_open until after close returns. It
     * still owns its queue and must drain it before a new writer starts. */
    int before = acquired;
    assert(!pthread_mutex_lock(&gate));
    assert(!deneb_diagnostics_log_open(NULL));
    /* Count the requested sleep budget while the writer is pinned. */
    measure_drain = true;
    deneb_diagnostics_log_close();
    measure_drain = false;
    assert(drain_ns == 200000000);
    assert(!deneb_sd_log_running());
    assert(deneb_diagnostics_log_open(NULL) == -1);
    assert(!pthread_mutex_unlock(&gate));

    wait_for(&writer_done);
    assert(!deneb_diagnostics_log_open(NULL));
    finish_writer();
    assert(acquired == before + 4 && acquired == released);
    assert(contains(CURRENT, "event=log_close"));
    assert(!unlink(CURRENT));
}

static bool attempt(void)
{
    deneb_status_t status = {0};
    strcpy(status.req, "idle");
    assert(deneb_diagnostics_log_open(NULL) == 0);
    deneb_diagnostics_log_status(&status, 1);
    finish_writer();
    struct stat st;
    return !lstat(CURRENT, &st) && S_ISREG(st.st_mode) && contains(CURRENT, "event=status");
}

/* From the service's own records on the card to the summary that leaves
 * the printer. */
static void exported_summary(void)
{
    deneb_status_t status = {.state = DENEB_PRINT_STATE_PRINTING, .job_line_number = 41,
                             .flow_last_response = "Private reply"};
    strcpy(status.file, "/home/3D/Private part.gcode");
    strcpy(status.firmware, "Apr  4 2022 13:13:25");
    deneb_command_t command = {.file = "/home/3D/Private part.gcode", .macro = "Private.gcode"};
    assert(!deneb_diagnostics_log_open(NULL));
    deneb_diagnostics_log_command(&command, 0, 3);
    deneb_diagnostics_log_status(&status, 1);
    status.job_line_number = 42;
    status.state = DENEB_PRINT_STATE_ERROR;
    status.fault = true;
    status.error = deneb_error_from_marlin_line("Error:HEATER_ERROR:0");
    for (int i = 0; i < 4; i++)
        deneb_diagnostics_log_status(&status, 1);
    status.error = deneb_error_from_marlin_line("Error:Unknown command: \"M117 Private note\"");
    deneb_diagnostics_log_status(&status, 1);
    finish_writer();
    assert(contains(CURRENT, "Private part") && contains(CURRENT, "Private note"));

    deneb_backend_status_state_t shown = {.connected = true, .error_key = "thermal_fault",
                                          .error_detail = "Error:HEATER_ERROR:0"};
    int count, before = acquired;
    char *json = deneb_diagnostics_report(&shown, "v1", &count);
    assert(json && count == (int)strlen(json) && acquired == before + 1 && acquired == released);
    assert(!strstr(json, "Private") && !strstr(json, "gcode\"") && !strchr(json, '/'));
    /* The status names the fault. The newest one in the log is another. */
    assert(strstr(json, "\"last_fault\":{\"time\":null,\"key\":\"thermal_fault\",\"code\":\"ER202\""));
    free(json);
    shown.connected = false;
    json = deneb_diagnostics_report(&shown, "v1", &count);
    assert(json && strstr(json, "\"last_fault\":{\"time\":\"20") &&
           strstr(json, "\"text\":\"Error:Unknown command: \"}"));
    const char *const lines[] = {" log_open\"", " command command.verb=", " native.phase=printing ",
                                 " native.jobLine=41 ", " native.jobLine=42 ",
                                 "native.errorDetail=Error:HEATER_ERROR:0\"",
                                 "native.errorDetail='Error:Unknown command: '\"", " log_close\"\n]}\n"};
    const char *at = strstr(json, "\"log\":[\n");
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        at = at ? strstr(at, lines[i]) : NULL;
        assert(at);
    }
    /* An unchanged stop is told once. */
    at = strstr(json, "Error:HEATER_ERROR:0");
    assert(at && !strstr(at + 1, "Error:HEATER_ERROR:0"));
    free(json);

    /* Without the card the rest of the summary is still saved. */
    ready = false;
    json = deneb_diagnostics_report(&shown, "v1", &count);
    assert(json && strstr(json, "\"last_fault\":null,\n\"log\":null}\n"));
    free(json);
    ready = true;
    assert(!unlink(CURRENT));
}

static void session_tests(void)
{
    assert(!sem_init(&first_release, 0, 0) && !sem_init(&writer_done, 0, 0));
    assert(deneb_diagnostics_log_open("internal.log") == -1);
    service_shutdown();
    queue_recovery();
    receiver_recovery();
    exported_summary();
    change_approval(true);
    change_approval(false);
    stalled_shutdown();
    /* Stall card I/O. A blocking send would deadlock under this load. */
    assert(!pthread_mutex_lock(&gate));
    assert(!deneb_diagnostics_log_open(NULL));
    deneb_status_t status = {0};
    for (unsigned i = 0; i < 5000; i++)
        deneb_diagnostics_log_status(&status, 1);
    assert(!pthread_mutex_unlock(&gate));
    finish_writer();
    assert(acquired > 0 && acquired < 5000 && acquired == released);
    assert(contains(CURRENT, "event=log_open"));
    assert(!unlink(CURRENT));
    /* Each event checks its own lease, including lifecycle events. */
    int before = acquired;
    assert(attempt() && acquired == before + 3);
    assert(contains(CURRENT, "event=log_close"));
    assert(!unlink(CURRENT));
}
#endif

static void recover_first_record(void)
{
    /* Fill every slot, including a partial Deneb record and a symlink.
     * Only a complete, single-link first record may be published. */
    char path[128];
    for (unsigned i = 0; i < 16; ++i) {
        snprintf(path, sizeof(path), LOGS "/." DENEB_SD_LOG_NAME ".%02x.tmp", i);
        if (i == 0) {
            assert(!symlink("missing", path));
            continue;
        }
        FILE *file = fopen(path, "wx");
        assert(file);
        if (i == 1 || i == 15)
            assert(fputs(DENEB_SD_LOG_HEADER "event=log_open component=deneb-printsvc", file) >= 0);
        if (i == 2)
            assert(fputs("event=log_open component=deneb-printsvc\n", file) >= 0);
        if (i == 15)
            assert(fputs(" recovered=yes\n", file) >= 0);
        assert(!fclose(file));
    }
    int dir = open(LOGS, O_RDONLY | O_DIRECTORY);
    assert(dir >= 0 && !flock(dir, LOCK_EX | LOCK_NB));
    assert(!attempt() && access(CURRENT, F_OK) && contains(path, "recovered=yes"));
    assert(!close(dir));
#ifdef DENEB_STORAGE_SESSION
    /* A pre-rename failure keeps the stage. A failure syncing the rename
     * leaves only the recovered record, without appending the new probe. */
    unsigned before = descriptor_count();
    off_t length = bytes(path);
    syncs = 0;
    fail_sync = 1;
    expect_probe_failure("log_probe=failed\n");
    assert(syncs == 1 && access(CURRENT, F_OK) && bytes(path) == length);
    syncs = 0;
    fail_sync = 2;
    expect_probe_failure("log_probe=skipped log_recovery=unconfirmed\n");
    assert(syncs == 2 && access(path, F_OK) && errno == ENOENT);
    assert(bytes(CURRENT) == length && contains(CURRENT, "recovered=yes"));
    assert(!contains(CURRENT, "event=storage_probe") && descriptor_count() == before);
    fail_sync = 0;
    assert(!rename(CURRENT, path));
#endif
    assert(attempt() && contains(CURRENT, "recovered=yes"));
    assert(access(path, F_OK) && errno == ENOENT);
    assert(!unlink(CURRENT));
    /* Without a complete record, preserve all 16 slots. Freeing just one
     * must allow the next attempt to publish without touching the rest. */
    FILE *header = fopen(path, "wx");
    assert(header && fputs(DENEB_SD_LOG_HEADER, header) >= 0 && !fclose(header));
    assert(!attempt() && access(CURRENT, F_OK));
    assert(bytes(path) == sizeof(DENEB_SD_LOG_HEADER) - 1);
    assert(!unlink(path) && attempt() && !unlink(CURRENT));
    for (unsigned i = 0; i < 15; ++i) {
        snprintf(path, sizeof(path), LOGS "/." DENEB_SD_LOG_NAME ".%02x.tmp", i);
        if (i == 1)
            assert(contains(path, "component=deneb-printsvc"));
        assert(!unlink(path));
    }
}

int main(void)
{
    umask(0077);
    char tmp[] = "/tmp/deneb-log-sd-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    assert(!mkdir("card", 0700) && !mkdir(LOGS, 0700));
    assert(!close(open("approval", O_CREAT | O_EXCL | O_RDWR, 0600)));
    session_tests();
    recover_first_record();

    ready = false;
    assert(!attempt() && access(CURRENT, F_OK));
    ready = true;
    stale_at = checks + 1;
    assert(!attempt() && !ready && access(CURRENT, F_OK));
    ready = true;
    assert(!rmdir(LOGS));
    assert(!attempt() && !symlink("..", LOGS));
    assert(!attempt() && access(DENEB_SD_LOG_NAME, F_OK));
    assert(!unlink(LOGS) && !mkdir(LOGS, 0700));
    assert(!chmod(LOGS, 0770) && !attempt() && access(CURRENT, F_OK) && errno == ENOENT);
    assert(!chmod(LOGS, 0702) && !attempt() && access(CURRENT, F_OK) && errno == ENOENT);
    assert(!chmod(LOGS, 0700));

    FILE *other = fopen("unrelated", "w");
    assert(other && fputs("not a log", other) >= 0 && !fclose(other));
    const char *slots[] = {CURRENT, PREVIOUS};
    for (size_t i = 0; i < 2; ++i) {
        /* A reserved name alone cannot establish ownership on reused media. */
        assert(!close(open(slots[i], O_WRONLY | O_CREAT | O_EXCL, 0600)));
        assert(!attempt() && !bytes(slots[i]) && !unlink(slots[i]));
        assert(access(CURRENT, F_OK));
        /* An exported log line can match the old component filter. */
        static const char unrelated[] = "event=log_open component=deneb-printsvc\nprivate notes";
        FILE *other_log = fopen(slots[i], "wx");
        assert(other_log && fputs(unrelated, other_log) >= 0 && !fclose(other_log));
        assert(!attempt() && bytes(slots[i]) == sizeof(unrelated) - 1);
        assert(contains(slots[i], "private notes") && !unlink(slots[i]));
        assert(access(CURRENT, F_OK));
        assert(!symlink("../../unrelated", slots[i]));
        assert(!attempt() && !unlink(slots[i]));
        /* A valid record still must not authorize writing a second name. */
        static const char original[] = DENEB_SD_LOG_HEADER "event=log_open component=deneb-printsvc\n";
        FILE *valid = fopen("retained", "w");
        assert(valid && fputs(original, valid) >= 0);
        assert(!fclose(valid));
        off_t before = bytes("retained");
        assert(!rename("retained", slots[i]));
        int dir = open(LOGS, O_RDONLY | O_DIRECTORY);
        int fd = open(slots[i], O_RDONLY);
        struct stat st;
        assert(dir >= 0 && fd >= 0 && !fstat(fd, &st));
        assert(deneb_sd_log_file_valid(dir, fd, &st, false));
        st.st_uid ^= 1;
        assert(!deneb_sd_log_file_valid(dir, fd, &st, false));
        assert(!close(dir) && !close(fd));
        assert(!chmod(slots[i], 0644));
        assert(!attempt() && bytes(slots[i]) == before);
        assert(!stat(slots[i], &st) && (st.st_mode & 0777) == 0644);
        char after[sizeof(original)];
        fd = open(slots[i], O_RDONLY | O_NOFOLLOW);
        assert(fd >= 0 && read(fd, after, sizeof(after)) == (ssize_t)sizeof(original) - 1);
        assert(!memcmp(after, original, sizeof(original) - 1) && !close(fd));
        assert(!chmod(slots[i], 0600) && !rename(slots[i], "retained"));
        assert(!link("retained", slots[i]));
        assert(!attempt() && !unlink(slots[i]));
        assert(bytes("retained") == before && !unlink("retained"));
        assert(!mkfifo(slots[i], 0600));
        assert(!attempt() && !unlink(slots[i]));
        assert(!rename("unrelated", slots[i]));
        assert(!attempt() && !rename(slots[i], "unrelated"));
        assert(bytes("unrelated") == 9 && contains("unrelated", "not a log"));
    }
    assert(!unlink("unrelated"));

    /* Leave room for the header during tail recovery. Both generations
     * must still be recognized on the next independent open. */
    for (size_t i = 0; i < 2; ++i) {
        FILE *large = fopen(slots[i], "wx");
        assert(large && fputs(DENEB_SD_LOG_HEADER "old record\n", large) >= 0);
        assert(!fseek(large, 16 * 1024, SEEK_SET) && fputc('\n', large) >= 0);
        for (int line = 0; line < 256; ++line)
            assert(fputs("retained record\n", large) >= 0);
        assert(!fseek(large, GENERATION + 100, SEEK_SET));
        assert(fputs("\nlast complete record\npartial", large) >= 0 && !fclose(large));
#ifdef DENEB_STORAGE_SESSION
        off_t original = bytes(slots[i]);
        fail_tail_read = true;
        assert(!attempt() && !fail_tail_read);
        assert(bytes(slots[i]) == original && contains(slots[i], "old record"));
        assert(contains(slots[i], "last complete record") && contains(slots[i], "partial"));
        interrupt_copy = true;
        assert(!attempt() && !interrupt_copy);
        assert(bytes(slots[i]) == original && contains(slots[i], "old record"));
        assert(contains(slots[i], "last complete record") && contains(slots[i], "partial"));
        fail_move = 2;
        assert(!attempt() && !fail_move);
        assert(bytes(slots[i]) == original && contains(slots[i], "old record"));
        assert(contains(slots[i], "last complete record") && contains(slots[i], "partial"));
#endif
    }
    assert(attempt() && attempt());
    for (size_t i = 0; i < 2; ++i) {
        assert(bytes(slots[i]) <= GENERATION);
        assert(contains(slots[i], DENEB_SD_LOG_HEADER));
        assert(contains(slots[i], "retained record"));
        assert(contains(slots[i], "last complete record") && !contains(slots[i], "partial"));
        assert(!unlink(slots[i]));
    }

    /* A full current file rotates on the next event, even after restart. */
    FILE *full = fopen(CURRENT, "w");
    assert(full && fputs(DENEB_SD_LOG_HEADER "event=log_open component=deneb-printsvc\n", full) >= 0);
    assert(!fseek(full, GENERATION - 1, SEEK_SET));
    assert(fputc('\n', full) >= 0 && !fclose(full));
    assert(!close(open(PREVIOUS, O_WRONLY | O_CREAT | O_EXCL, 0600)));
    assert(!attempt() && bytes(CURRENT) == GENERATION && !bytes(PREVIOUS));
    assert(!unlink(PREVIOUS));
#ifdef DENEB_STORAGE_SESSION
    /* At the pre-rotation sync, swap a valid-looking file into each slot.
     * Cover both an absent backup and one that passed the initial check. */
    const char *targets[] = {PREVIOUS, PREVIOUS, CURRENT};
    for (size_t i = 0; i < 3; ++i) {
        if (i == 1) {
            FILE *backup = fopen(PREVIOUS, "wx");
            assert(backup && fputs(DENEB_SD_LOG_HEADER "prior\n", backup) >= 0 && !fclose(backup));
        }
        FILE *file = fopen("replacement", "wx");
        assert(file && fputs(DENEB_SD_LOG_HEADER "private\n", file) >= 0 && !fclose(file));
        off_t size = bytes("replacement");
        swap_slot = targets[i];
        syncs = 0;
        assert(!attempt());
        assert(bytes(swap_slot) == size && contains(swap_slot, "private"));
        if (i < 2) {
            assert(bytes(CURRENT) == GENERATION && !unlink(PREVIOUS));
            if (i == 1)
                assert(contains("original", "prior") && !unlink("original"));
        } else {
            assert(access(PREVIOUS, F_OK) && errno == ENOENT);
            assert(bytes("original") == GENERATION && !rename("original", CURRENT));
        }
    }
    swap_slot = NULL;
#endif
    assert(attempt());
#ifdef DENEB_STORAGE_SESSION
    const char rotated[] = DENEB_SD_LOG_HEADER "event=storage_probe component=deneb-printsvc\n";
    assert(bytes(CURRENT) == (off_t)sizeof(rotated) - 1);
    char actual[sizeof(rotated)];
    int log_fd = open(CURRENT, O_RDONLY);
    assert(log_fd >= 0 && read(log_fd, actual, sizeof(actual)) == (ssize_t)sizeof(rotated) - 1);
    assert(!memcmp(rotated, actual, sizeof(rotated) - 1) && !close(log_fd));
#endif
    assert(bytes(CURRENT) > 0 && bytes(CURRENT) <= GENERATION);
    assert(bytes(PREVIOUS) == GENERATION && contains(PREVIOUS, "event=log_open"));
    /* Rotate only after the first new record has been staged. */
    full = fopen(CURRENT, "r+");
    assert(full && !fseek(full, 0, SEEK_END) && fputs("second generation\n", full) >= 0);
    assert(!fseek(full, GENERATION - 1, SEEK_SET));
    assert(fputc('\n', full) >= 0 && !fclose(full));
#ifdef DENEB_STORAGE_SESSION
    struct stat pinned[2];
    for (size_t i = 0; i < 2; ++i)
        assert(!stat(slots[i], &pinned[i]));
    /* Fail staging, each rename, and each sync through publication. */
    for (unsigned step = 0; step <= 6; ++step) {
        fail_write = step == 0;
        fail_move = step <= 3 ? step : 0;
        syncs = 0;
        fail_sync = step > 3 ? step - 3 : 0;
        assert(!attempt() && !fail_move && syncs >= fail_sync);
        fail_sync = 0;
        fail_write = false;
        for (size_t i = 0; i < 2; ++i) {
            struct stat st;
            assert(!stat(slots[i], &st) && st.st_ino == pinned[i].st_ino);
            assert(st.st_size == GENERATION);
        }
        assert(contains(CURRENT, "second generation"));
        assert(contains(PREVIOUS, "event=log_open") && !contains(PREVIOUS, "second generation"));
    }
    /* A replacement arriving after the old backup has been parked
     * must survive both publication and rollback. Preserve the displaced
     * generation in the recovery slot if its name is no longer free. */
    const char *parked = LOGS "/." DENEB_SD_LOG_NAME ".00.old";
    occupy_backup = true;
    assert(!attempt() && !occupy_backup && bytes(CURRENT) == GENERATION);
    assert(bytes(PREVIOUS) == 8 && contains(PREVIOUS, "private"));
    assert(bytes(parked) == GENERATION && contains(parked, "event=log_open"));
    assert(!unlink(PREVIOUS) && !rename(parked, PREVIOUS));
#endif
    assert(attempt() && bytes(PREVIOUS) == GENERATION && contains(PREVIOUS, "second generation"));
#ifndef DENEB_STORAGE_SESSION
    assert(!sem_destroy(&first_release) && !sem_destroy(&writer_done));
#endif
    assert(acquired == released);
    assert(access("internal.log", F_OK) && access("fallback.log", F_OK));
    assert(!unlink(CURRENT) && !unlink(PREVIOUS));
    assert(!unlink("approval"));
    assert(!rmdir(LOGS) && !rmdir("card") && !chdir("/") && !rmdir(tmp));
    return 0;
}
