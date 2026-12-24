/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <inttypes.h>
#include <net/if.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "admin_settings.h"
#include "api_admin.h"
#include "backend_zmq.h"
#include "background_action.h"
#include "command_format.h"
#include "pending_job_file.h"
#include "print_job_file.h"
#include "upload_receipt.h"

/* Only the restart handler sees simulated monotonic time. Keep the event
 * loop's timeouts and real-time token expiration on their normal clocks. */
static _Thread_local bool in_restart;

void __real_api_admin_restart(const http_request_t *, http_response_t *);
void __wrap_api_admin_restart(const http_request_t *req, http_response_t *resp)
{
    in_restart = true;
    __real_api_admin_restart(req, resp);
    in_restart = false;
}

int __real_clock_gettime(clockid_t, struct timespec *);
int __wrap_clock_gettime(clockid_t id, struct timespec *now)
{
    FILE *file = id == CLOCK_BOOTTIME ? fopen("login-clock-ms", "r") : NULL;
    if (in_restart && id == CLOCK_MONOTONIC)
        file = fopen("restart-clock-ms", "r");
    if (!file)
        return __real_clock_gettime(id, now);
    long ms;
    if (fscanf(file, "%ld", &ms) != 1)
        _exit(1);
    fclose(file);
    *now = (struct timespec){ .tv_sec = ms / 1000, .tv_nsec = ms % 1000 * 1000000 };
    return 0;
}

/* A file replaces the host's interfaces. Each line has a name, hexadecimal
 * flags and an IPv4 address, or "-" for the entry without an address. */
static struct {
    struct ifaddrs entry;
    struct sockaddr_in address;
    char name[IF_NAMESIZE];
} interfaces[8];

int __real_getifaddrs(struct ifaddrs **);
int __wrap_getifaddrs(struct ifaddrs **result)
{
    if (!unlink("fail-interfaces")) {
        errno = ENOBUFS;
        return -1;
    }
    FILE *file = fopen("interfaces", "r");
    if (!file)
        return __real_getifaddrs(result);
    memset(interfaces, 0, sizeof(interfaces));
    char address[INET_ADDRSTRLEN];
    size_t count = 0;
    while (count < sizeof(interfaces) / sizeof(interfaces[0]) &&
           fscanf(file, "%15s %x %15s", interfaces[count].name,
                  &interfaces[count].entry.ifa_flags, address) == 3) {
        struct ifaddrs *entry = &interfaces[count].entry;
        entry->ifa_name = interfaces[count].name;
        interfaces[count].address.sin_family = AF_INET;
        if (inet_pton(AF_INET, address, &interfaces[count].address.sin_addr) == 1)
            entry->ifa_addr = (struct sockaddr *)&interfaces[count].address;
        if (count)
            interfaces[count - 1].entry.ifa_next = entry;
        count++;
    }
    if (!feof(file) || !count)
        _exit(1);
    fclose(file);
    *result = &interfaces[0].entry;
    return 0;
}

void __real_freeifaddrs(struct ifaddrs *);
void __wrap_freeifaddrs(struct ifaddrs *list)
{
    if (list != &interfaces[0].entry)
        __real_freeifaddrs(list);
}

ssize_t __real_getrandom(void *, size_t, unsigned);
ssize_t __wrap_getrandom(void *buf, size_t len, unsigned flags)
{
    if (!unlink("short-random-read"))
        return 0;
    return __real_getrandom(buf, len, flags);
}

int __real_upload_finish(upload_receipt_t *, upload_result_t);
int __wrap_upload_finish(upload_receipt_t *claim, upload_result_t result)
{
    if (result == UPLOAD_REGISTERED && !unlink("fail-receipt-save")) {
        close(claim->fd);
        claim->fd = -1; /* inject a failure after registration */
    }
    return __real_upload_finish(claim, result);
}

int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*start)(void *), void *arg)
{
    if (unlink("fail-worker-start") == 0)
        return EAGAIN;
    return __real_pthread_create(thread, attr, start, arg);
}

/* Use the same idle check for external commands and for the backend's
 * own pending cancellation, which bypasses linker wrapping. */
int test_pending_idle(void)
{
    /* A second descriptor must not be able to claim the queue here. */
    if (deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH) >= 0)
        _exit(1);
    if (unlink("service-busy") == 0)
        return DENEB_COMMAND_STALE;
    if (unlink("idle-reply-lost") == 0)
        return DENEB_COMMAND_UNCONFIRMED;
    return 0;
}

int __real_deneb_print_job_file_metadata_load(const char *path,
                                             deneb_print_job_file_metadata_t *meta);

/* Upload registration must not reopen the public name after publication. */
int __wrap_deneb_print_job_file_metadata_load(const char *path,
                                             deneb_print_job_file_metadata_t *meta)
{
    const char prefix[] = DENEB_PRINT_JOB_SPOOL_DIR "/.upload-";
    if (strncmp(path, prefix, sizeof(prefix) - 1) != 0)
        _exit(1);
    const char *leaf = strchr(path + sizeof(prefix) - 1, '/');
    if (!leaf || strcmp(leaf, "/job") != 0)
        _exit(1);
    if (!unlink("hold-metadata")) {
        for (int i = 0; i < 500 && access("release-metadata", F_OK); i++)
            usleep(10000);
        if (unlink("release-metadata")) _exit(1);
    }
    if (unlink("fail-metadata-read") == 0)
        return -1;
    return __real_deneb_print_job_file_metadata_load(path, meta);
}

/* Never execute a restart, including in an accidentally misconfigured
 * fixture. The queue and the sealed maintenance file must both be held. */
bool __wrap_deneb_reset_restart(void)
{
    FILE *lock = fopen("./tmp/deneb-maintenance.lock", "r");
    if (!lock || fgetc(lock) == EOF || fclose(lock) ||
        deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH) >= 0)
        _exit(1);
    FILE *log = fopen("simulated-restarts", "a");
    if (!log || fputs("accepted\n", log) < 0 || fclose(log))
        _exit(1);
    return unlink("restart-uncertain") < 0;
}

/* The panel hides the Web pages after the worker started, just before
 * the next admin lock. The hide takes that lock itself, then releases it. */
int __real_deneb_background_action_exclusive(const char *path);
int __wrap_deneb_background_action_exclusive(const char *path)
{
    if (!strcmp(path, "./tmp/deneb-admin.lock") && !unlink("hide-pages-at-admin-lock") &&
        !deneb_web_pages_set(false))
        _exit(1);
    return __real_deneb_background_action_exclusive(path);
}

const printer_state_t *__real_backend_zmq_get_state(void);
const printer_state_t *__wrap_backend_zmq_get_state(void)
{
    const printer_state_t *state = __real_backend_zmq_get_state();
    if (access("interrupted", F_OK))
        return state;
    static printer_state_t interrupted;
    interrupted = *state;
    interrupted.print_interrupted = true;
    /* Same later receipt, sampled on opposite sides of the dismissal. */
    if (!access("queued-interruption", F_OK))
        interrupted.notice_sample_ms = 1;
    else if (!access("next-interruption", F_OK))
        interrupted.notice_sample_ms = INT64_MAX;
    if (interrupted.notice_sample_ms)
        ++interrupted.last_update_ms;
    return &interrupted;
}

int __real_backend_zmq_send_command(const char *cmd, const char *args);
int __wrap_backend_zmq_send_command(const char *cmd, const char *args)
{
    if (!strcmp(cmd, DENEB_COMMAND_VERB_CHECK_IDLE) && !access("usb-test", F_OK)) {
        if (strcmp(args, "{}")) _exit(1);
        if (!unlink("usb-busy")) return DENEB_COMMAND_STALE;
        if (!unlink("usb-lost")) return DENEB_COMMAND_UNCONFIRMED;
        /* After this idle reply, a touchscreen saved print tries to start
         * under the queue lock. It must not slip in before the copy. */
        int start = deneb_pending_job_file_lock_empty_default();
        if (start >= 0) {
            FILE *log = fopen("usb-print-started", "w");
            if (!log || fclose(log)) _exit(1);
            close(start);
        }
        return 0;
    }
    if (!strcmp(cmd, DENEB_COMMAND_VERB_CHECK_COLD)) {
        if (strcmp(args, "{}") || deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH) >= 0 ||
            deneb_background_action_share("./tmp/deneb-maintenance.lock") >= 0)
            _exit(1);
        if (!unlink("cold-busy")) return DENEB_COMMAND_STALE;
        if (!unlink("cold-lost")) return DENEB_COMMAND_UNCONFIRMED;
        if (rename("cold-reply-ms", "restart-clock-ms") && errno != ENOENT)
            _exit(1);
        return 0;
    }
    if (!strcmp(cmd, DENEB_COMMAND_VERB_DISMISS_NOTICE) && !access("interrupted", F_OK)) {
        FILE *log = fopen("notice-command", "a");
        if (!log || fprintf(log, "%s\n", args) < 0 || fclose(log))
            _exit(1);
        if (!unlink("lose-dismissal"))
            return DENEB_COMMAND_UNCONFIRMED;
        /* Reply now. The test publishes the new status separately. */
        return 0;
    }
    if (!strcmp(cmd, DENEB_COMMAND_VERB_CHECK_IDLE)) {
        return test_pending_idle();
    }
    return __real_backend_zmq_send_command(cmd, args);
}

/* Exercise both sides of the access record's publication boundary. */
int __real_fsync(int fd);
int __wrap_fsync(int fd)
{
    struct stat target, actual;
    if (!fstat(fd, &actual)) {
        int directory = S_ISDIR(actual.st_mode);
        if (!stat(directory ? "." : ".web-auth.conf.tmp", &target) &&
            actual.st_ino == target.st_ino && actual.st_dev == target.st_dev &&
            !unlink(directory ? "fail-auth-directory-sync" : "fail-auth-file-sync")) {
            errno = EIO;
            return -1;
        }
    }
    return __real_fsync(fd);
}

int __real_accept4(int fd, struct sockaddr *addr, socklen_t *addrlen, int flags);

int __wrap_accept4(int fd, struct sockaddr *addr, socklen_t *addrlen, int flags)
{
    int client = __real_accept4(fd, addr, addrlen, flags);
    /* Only the explicitly armed slow-reader connection gets a small queue. */
    if (client < 0 || unlink("small-send-buffer") < 0)
        return client;

    const int size = 4096;
    if (setsockopt(client, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)) < 0) {
        int error = errno;
        close(client);
        errno = error;
        return -1;
    }
    return client;
}

const char *__real_backend_zmq_get_status_event(size_t *len, uint64_t *revision);

/* The upload fixture requests a new status while REST and upload work is
 * active. An unchanged source only emits its initial snapshot. */
const char *__wrap_backend_zmq_get_status_event(size_t *len, uint64_t *revision)
{
    FILE *file = fopen("status-revision", "r");
    if (!file)
        return __real_backend_zmq_get_status_event(len, revision);

    uint64_t next;
    int parsed = fscanf(file, "%" SCNu64, &next);
    fclose(file);
    if (parsed != 1)
        return __real_backend_zmq_get_status_event(len, revision);

    static char event[1200];
    static uint64_t cached_revision;
    static size_t event_len;
    if (next != cached_revision) {
        int n = snprintf(event, sizeof(event), "data: {\"revision\":%" PRIu64
                         ",\"fixture\":\"%01100d\"}\n\n", next, 0);
        if (n < 0 || (size_t)n >= sizeof(event))
            return NULL;
        event_len = (size_t)n;
        cached_revision = next;
    }
    *len = event_len;
    *revision = cached_revision;
    return event;
}

/* Force a post-acceptance storage failure without changing the queue. */
int __real_deneb_pending_job_file_finish_locked(const char *path,
    const deneb_pending_job_file_t *job, const deneb_pending_job_action_plan_t *plan);

int __wrap_deneb_pending_job_file_finish_locked(const char *path,
    const deneb_pending_job_file_t *job, const deneb_pending_job_action_plan_t *plan)
{
    if (unlink("block-pending-cleanup") == 0)
        return -1;
    return __real_deneb_pending_job_file_finish_locked(path, job, plan);
}

int __real_deneb_pending_job_file_clear_after_stop(void);
int __wrap_deneb_pending_job_file_clear_after_stop(void)
{
    if (unlink("block-stop-cleanup") != 0)
        return __real_deneb_pending_job_file_clear_after_stop();
    int fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
    if (fd < 0)
        _exit(1);
    int rc = __real_deneb_pending_job_file_clear_after_stop();
    close(fd);
    return rc;
}
