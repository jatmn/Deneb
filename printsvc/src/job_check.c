/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "job_check.h"

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* One reader per service process, including a cancelled reader still in
 * kernel I/O. No worker ever references the service or the caller's command. */
static atomic_flag occupied = ATOMIC_FLAG_INIT;
struct deneb_job_check {
    pthread_t worker;
    atomic_bool released, large;
    char path[256], review[65];
    deneb_gcode_stream_t stream;
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t storage;
#endif
    deneb_error_t error;
    deneb_job_check_result_t result;
};

static void dispose(void *arg)
{
    struct deneb_job_check *check = arg;
    if (check->result.thumbnail[0])
        unlink(check->result.thumbnail);
    if (check->stream.fd >= 0)
        deneb_gcode_stream_close(&check->stream);
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_release(&check->storage);
#endif
    free(check);
    atomic_flag_clear(&occupied);
}

/* Decode from the checked descriptor off the control thread. The worker
 * never touches the active name, even if Stop races a slow decoder. */
static void stage_thumbnail(struct deneb_job_check *check, const char *source)
{
    char path[] = DENEB_ACTIVE_THUMB_PATH ".XXXXXX";
    int fd = mkostemp(path, O_CLOEXEC);
    if (fd < 0)
        return;
    char target[48];
    snprintf(target, sizeof(target), "/proc/self/fd/%d", fd);
    int rc = deneb_print_job_file_extract_ufp_thumbnail(source, target);
    if (close(fd) || rc)
        unlink(path);
    else
        memcpy(check->result.thumbnail, path, sizeof(path));
}

static deneb_error_t inspect(struct deneb_job_check *check)
{
#ifdef DENEB_IMAGE_STORAGE
    if (deneb_sd_acquire(&check->storage) < 0)
        return deneb_error_make(DENEB_ERROR_STORAGE, "storage unavailable or maintenance active");
#endif
    deneb_gcode_stream_t *stream = &check->stream;
    if (atomic_load(&check->released) || deneb_gcode_stream_open(stream, check->path))
        return deneb_error_make(DENEB_ERROR_STORAGE, "failed to open job file");
    struct stat original;
    if (fstat(stream->fd, &original) || !S_ISREG(original.st_mode))
        return deneb_error_make(DENEB_ERROR_STORAGE, "failed to read print job file");
    /* Refuse existing writers and hold off new ones through preparation.
     * SIGURG is ignored by default. Poll F_GETLEASE for break requests
     * without installing a process-wide SIGIO handler. */
    if (fcntl(stream->fd, F_SETSIG, SIGURG) ||
        fcntl(stream->fd, F_SETLEASE, F_RDLCK))
        return deneb_error_make(DENEB_ERROR_STORAGE, "cannot protect print job from changes");
    if (original.st_size > 16384)
        atomic_store(&check->large, true);

    deneb_print_job_file_metadata_t meta;
    deneb_print_job_file_metadata_init(&meta);
    char proc[48];
    snprintf(proc, sizeof(proc), "/proc/self/fd/%d", stream->fd);
    if (check->review[0] && !deneb_print_job_file_has_extension(check->path, ".gcode"))
        return deneb_error_make(DENEB_ERROR_COMMAND, "reviewed print file changed");
    int result = deneb_print_job_file_metadata_load(proc, &meta);
    if (result < 0)
        return deneb_error_make(DENEB_ERROR_STORAGE, "failed to read print job file");
    char reason[256] = "";
    if (deneb_print_job_file_check_build_volume(&meta, reason, sizeof(reason)) < 0)
        return deneb_error_make(DENEB_ERROR_COMMAND, reason);
    if (!result && meta.print_time_seconds > 0)
        check->result.seconds = meta.print_time_seconds;

    unsigned long line;
    int rc = deneb_gcode_stream_check(stream, &original, check->review, &check->released, &line);
    if (rc == -2)
        return deneb_error_make(DENEB_ERROR_COMMAND, "reviewed print file changed");
    if (rc > 0)
        return deneb_error_make(DENEB_ERROR_COMMAND, "print job has no commands");
    if (rc < 0) {
        if (!line)
            return deneb_error_make(DENEB_ERROR_STORAGE, "print job changed or unreadable");
        snprintf(reason, sizeof(reason), "unsupported or malformed G-code on line %lu", line);
        return deneb_error_make(DENEB_ERROR_COMMAND, reason);
    }
    if (!atomic_load(&check->released) && deneb_print_job_file_has_extension(check->path, ".ufp")) {
        stage_thumbnail(check, proc);
        if (!deneb_gcode_stream_current(stream))
            return deneb_error_make(DENEB_ERROR_STORAGE, "print job changed or unreadable");
    }
    if (!deneb_gcode_stream_protected(stream))
        return deneb_error_make(DENEB_ERROR_STORAGE, "print job write requested");
    return (deneb_error_t){0};
}

static void *run_check(void *arg)
{
    struct deneb_job_check *check = arg;
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
    pthread_cleanup_push(dispose, check);
    check->error = inspect(check);
    pthread_cleanup_pop(0);
    /* Last owner disposes. The exchange publishes all fields to poll, or
     * observes cancellation and cleans up after the blocked read returns. */
    if (atomic_exchange(&check->released, true))
        dispose(check);
    return NULL;
}

void deneb_job_check_cancel(deneb_print_service_t *svc)
{
    struct deneb_job_check *check = svc->job_check;
    svc->job_check = NULL;
    if (!check)
        return;
    /* Keep the thread ID joinable until after cancellation. Once the
     * service releases ownership the worker may immediately free check. */
    pthread_t worker = check->worker;
    if (atomic_exchange(&check->released, true))
        dispose(check);
    else
        pthread_cancel(worker);
    pthread_detach(worker);
}

int deneb_job_check_poll(deneb_print_service_t *svc, deneb_job_check_result_t *result)
{
    struct deneb_job_check *check = svc->job_check;
    if (!atomic_load(&check->released))
        return 1;
    pthread_detach(check->worker);
    svc->job_check = NULL;
    int failed = check->error.code != DENEB_ERROR_NONE;
    if (failed) {
        svc->status.error = check->error;
    } else {
        *result = check->result;
        check->result.thumbnail[0] = '\0';
        svc->job_stream = check->stream;
        check->stream.fd = -1;
#ifdef DENEB_IMAGE_STORAGE
        svc->storage = check->storage;
        check->storage = (deneb_sd_lease_t)DENEB_SD_LEASE_INIT;
#endif
    }
    dispose(check);
    return failed ? -1 : 0;
}

int deneb_job_check_begin(deneb_print_service_t *svc, const deneb_command_t *cmd,
                          deneb_job_check_result_t *result)
{
    if (atomic_flag_test_and_set(&occupied)) {
        svc->status.error = deneb_error_make(DENEB_ERROR_STORAGE, "previous file check still stopping");
        return -1;
    }
    struct deneb_job_check *check = calloc(1, sizeof(*check));
    if (!check) {
        atomic_flag_clear(&occupied);
        goto failed;
    }
    check->stream.fd = -1;
#ifdef DENEB_IMAGE_STORAGE
    check->storage = (deneb_sd_lease_t)DENEB_SD_LEASE_INIT;
#endif
    atomic_init(&check->released, false);
    atomic_init(&check->large, false);
    snprintf(check->path, sizeof(check->path), "%s", cmd->file);
    snprintf(check->review, sizeof(check->review), "%s", cmd->review);
    if (pthread_create(&check->worker, NULL, run_check, check)) {
        dispose(check);
        goto failed;
    }
    svc->job_check = check;
    /* Keep immediate replies for short local jobs within one active status
     * interval. A slow device never holds up the control loop indefinitely. */
    struct timespec start, now;
    if (clock_gettime(CLOCK_MONOTONIC, &start))
        return 1;
    while (!atomic_load(&check->released)) {
        if (atomic_load(&check->large) || clock_gettime(CLOCK_MONOTONIC, &now) ||
            (now.tv_sec - start.tv_sec) * 1000LL +
                (now.tv_nsec - start.tv_nsec) / 1000000 >= 40)
            return 1;
        nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
    }
    return atomic_load(&check->large) ? 1 : deneb_job_check_poll(svc, result);

failed:
    svc->status.error = deneb_error_make(DENEB_ERROR_STORAGE, "cannot start print file check");
    return -1;
}
