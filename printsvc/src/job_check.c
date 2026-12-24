/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "job_check.h"
#include "plate.h"
#include "print_job_review.h"
#include "print_profile.h"
#include "record_file.h"
#include "manual_request.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/* One reader per service process, including a cancelled reader still in
 * kernel I/O. No worker ever references the service or the caller's command. */
static atomic_flag occupied = ATOMIC_FLAG_INIT;
struct deneb_job_check {
    pthread_t worker;
    atomic_bool released, large;
    const char *policy_dir;
    char path[256], review[65];
    deneb_gcode_stream_t stream;
    int source_fd;
    int stage_fd;
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t storage;
#endif
    deneb_error_t error;
    deneb_job_check_result_t result;
};

static void dispose(void *arg)
{
    struct deneb_job_check *check = arg;
    if (check->stage_fd >= 0)
        close(check->stage_fd);
    if (check->source_fd >= 0)
        close(check->source_fd);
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
static void stage_thumbnail(struct deneb_job_check *check)
{
    char path[] = DENEB_ACTIVE_THUMB_PATH ".XXXXXX";
    check->stage_fd = mkostemp(path, O_CLOEXEC);
    if (check->stage_fd < 0)
        return;
    memcpy(check->result.thumbnail, path, sizeof(path));
    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
    int rc = deneb_print_job_file_extract_ufp_thumbnail_fd(check->stream.fd, check->stage_fd);
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
    if (close(check->stage_fd) || rc) {
        unlink(path);
        check->result.thumbnail[0] = '\0';
    }
    check->stage_fd = -1;
}

/* Cap the fallback at the same 2 MiB budget as a maximum-size job's
 * digest table. Never stage a second copy on flash or removable media. */
#define SNAPSHOT_LIMIT (2U * 1024U * 1024U)

static int copy_snapshot(int input, int output, off_t size)
{
    unsigned char buf[8192];
    for (off_t pos = 0; pos < size;) {
        size_t want = (size_t)(size - pos);
        if (want > sizeof(buf))
            want = sizeof(buf);
        ssize_t n = pread(input, buf, want, pos);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        for (ssize_t done = 0; done < n;) {
            ssize_t count = write(output, buf + done, (size_t)(n - done));
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0)
                return -1;
            done += count;
        }
        pos += n;
    }
    return 0;
}

static int seal_snapshot(struct deneb_job_check *check, const struct stat *original)
{
    int fd = memfd_create("deneb-job", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0)
        return -1;
    check->source_fd = check->stream.fd;
    check->stream.fd = fd;
    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
    int rc = copy_snapshot(check->source_fd, fd, original->st_size);
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
    if (rc || fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL) ||
        !deneb_print_job_identity_current(check->source_fd, original))
        return -1;
    check->stream.sealed = 1;
    return 0;
}

/* Read one atomically replaced setting on the worker, before inspecting the
 * file. A change affects the next check, never a running job. A missing
 * record keeps compatibility. Damage must not turn refusal into a warning. */
static bool reject_job_warnings(const char *directory)
{
    if (!directory)
        return false;
    int dir = open(directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0)
        return true;
    const char *name = "reject-job-warnings";
    struct stat st;
    bool reject = true;
    if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW)) {
        reject = errno != ENOENT;
    } else if (S_ISREG(st.st_mode) && st.st_uid == geteuid() && st.st_nlink == 1) {
        char value[4];
        int n = deneb_record_file_read(dir, name, value, sizeof(value));
        reject = n != 2 || memcmp(value, "0\n", 2);
    }
    return close(dir) != 0 || reject;
}

static deneb_error_t inspect(struct deneb_job_check *check, bool reject_warnings)
{
    deneb_gcode_stream_t *stream = &check->stream;
#ifdef DENEB_IMAGE_STORAGE
    const char *saved = check->review[0] ? deneb_print_job_saved_name(check->path) : NULL;
    if (deneb_sd_acquire_action(&check->storage, !saved))
        return deneb_error_make(DENEB_ERROR_STORAGE, "storage unavailable or maintenance active");
#endif
    if (atomic_load(&check->released))
        return deneb_error_make(DENEB_ERROR_STORAGE, "file check cancelled");
#ifdef DENEB_IMAGE_STORAGE
    if (saved) {
        /* Use the service's own approved volume. The job check starts
         * with a zeroed stream and takes ownership of this descriptor. */
        if (!*saved || *saved == '.' || strpbrk(saved, "/\\") ||
            strlen(saved) >= sizeof(((deneb_status_t *)0)->file))
            return deneb_error_make(DENEB_ERROR_COMMAND, "invalid saved print file");
        stream->fd = deneb_print_job_open_at(check->storage.volume,
                       check->path + strlen(DENEB_PRINT_JOB_LOCAL_SCAN_DIR "/"), O_NONBLOCK);
        if (stream->fd < 0)
            return deneb_error_make(DENEB_ERROR_STORAGE, "failed to open saved job file");
        snprintf(stream->path, sizeof(stream->path), "%s", check->path);
    } else
#endif
    if (deneb_gcode_stream_open(stream, check->path))
        return deneb_error_make(DENEB_ERROR_STORAGE, "failed to open job file");
    struct stat original;
    if (fstat(stream->fd, &original) || !S_ISREG(original.st_mode))
        return deneb_error_make(DENEB_ERROR_STORAGE, "failed to read print job file");
#ifdef DENEB_IMAGE_STORAGE
    if (saved && original.st_nlink != 1)
        return deneb_error_make(DENEB_ERROR_STORAGE, "invalid saved print file");
#endif
    if (original.st_size > 16384)
        atomic_store(&check->large, true);
    stream->nozzle = deneb_print_profile_nozzle_ratio();
    if (deneb_gcode_stream_lease(stream->fd)) {
        if (errno != EOPNOTSUPP && errno != ENOSYS && errno != EINVAL)
            return deneb_error_make(DENEB_ERROR_STORAGE, "cannot protect print job from changes");
        if (original.st_size < 0 || original.st_size > SNAPSHOT_LIMIT)
            return deneb_error_make(DENEB_ERROR_STORAGE, "jobs over 2 MiB require file lease support");
        if (seal_snapshot(check, &original))
            return deneb_error_make(DENEB_ERROR_STORAGE, "cannot seal print job snapshot");
    }

    deneb_print_job_file_metadata_t meta;
    deneb_print_job_file_metadata_init(&meta);
    if (check->review[0] && !deneb_print_job_file_has_extension(check->path, ".gcode"))
        return deneb_error_make(DENEB_ERROR_COMMAND, "reviewed print file changed");
    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
    int result = deneb_print_job_file_metadata_fd(stream->fd, &meta);
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
    if (result < 0)
        return deneb_error_make(DENEB_ERROR_STORAGE, "failed to read print job file");
    char reason[256] = "";
    if (deneb_print_job_file_check_build_volume(&meta, reason, sizeof(reason)) < 0)
        return deneb_error_make(DENEB_ERROR_COMMAND, reason);
    if (!result && meta.print_time_seconds > 0)
        check->result.seconds = meta.print_time_seconds;

    unsigned long line;
    deneb_gcode_report_t report = {0};
    int rc = deneb_gcode_stream_check(stream, check->source_fd, &original,
                                       check->review, &check->released, &line, &report);
    if (rc == -2)
        return deneb_error_make(DENEB_ERROR_COMMAND, "reviewed print file changed");
    if (rc > 0)
        return deneb_error_make(DENEB_ERROR_COMMAND, "print job has no commands");
    if (rc < 0) {
        if (!line)
            return deneb_error_make(DENEB_ERROR_STORAGE, "print job changed or unreadable");
        deneb_gcode_report_refusal(&report, line, reason, sizeof(reason));
        return deneb_error_make(DENEB_ERROR_COMMAND, reason);
    }
    /* Decide from the counters, even when the full advisory would not fit
     * on the status wire. Existing command refusals take priority above. */
    if (reject_warnings && report.warnings) {
        snprintf(reason, sizeof(reason), "job policy refused %s on line %lu",
                 report.first_code[0] ? report.first_code : "command", report.first_line);
        deneb_error_t refusal = deneb_error_make(DENEB_ERROR_COMMAND, reason);
        refusal.policy_refused = 1;
        return refusal;
    }
    deneb_gcode_report_warning(&report, check->result.warning, sizeof(check->result.warning));
    /* Resolve the file's requested material here. Imported profiles can require disk I/O. */
    if (!result && meta.material_guid[0] && !atomic_load(&check->released)) {
        deneb_print_profile_material_name_from_guid(meta.material_guid, check->result.material,
                                                    sizeof(check->result.material));
        if (!strcmp(check->result.material, "Unknown"))
            check->result.material[0] = '\0';
    }
    if (!atomic_load(&check->released) && deneb_print_job_file_has_extension(check->path, ".ufp")) {
        stage_thumbnail(check);
        if (!deneb_gcode_stream_current(stream))
            return deneb_error_make(DENEB_ERROR_STORAGE, "print job changed or unreadable");
    }
    if (!deneb_gcode_stream_protected(stream))
        return deneb_error_make(DENEB_ERROR_STORAGE, "print job write requested");
#ifdef DENEB_IMAGE_STORAGE
    if (saved && !deneb_sd_lease_current(&check->storage))
        return deneb_error_make(DENEB_ERROR_STORAGE, "saved print storage changed");
#endif
    return (deneb_error_t){0};
}

static void *run_check(void *arg)
{
    struct deneb_job_check *check = arg;
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
    pthread_cleanup_push(dispose, check);
    check->error = inspect(check, reject_job_warnings(check->policy_dir));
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

/* Nothing was sent for this job, and the card may answer the next start. */
static deneb_error_t before_start(deneb_error_t error)
{
    if (error.code == DENEB_ERROR_STORAGE)
        error.policy_refused = 1;
    return error;
}

int deneb_job_check_poll(deneb_print_service_t *svc, deneb_job_check_result_t *result)
{
    struct deneb_job_check *check = svc->job_check;
    if (!atomic_load(&check->released))
        return 1;
    pthread_detach(check->worker);
    svc->job_check = NULL;
    int failed = check->error.code != DENEB_ERROR_NONE;
    /* Both immediate and asynchronous admission pass here after a full
     * file check and before the service can send any preparation command. */
    if (!failed && !deneb_plate_claim(svc)) {
        check->error = deneb_error_make(DENEB_ERROR_STORAGE, "cannot record build plate use");
        failed = 1;
    }
    if (failed) {
        /* Both immediate and deferred refusals pass here, before preparation.
         * Keep the token on this exact error so any replacement retires it. */
        if (check->error.code == DENEB_ERROR_COMMAND && !svc->status.fault &&
            svc->status.head_t_set == 0 && svc->status.bed_t_set == 0) {
            uint64_t id = deneb_manual_request_now();
            if (id && svc->last_file_refusal_id < UINT64_MAX) {
                if (id <= svc->last_file_refusal_id)
                    id = svc->last_file_refusal_id + 1;
                check->error.file_refusal_id = svc->last_file_refusal_id = id;
            }
        }
        svc->status.error = before_start(check->error);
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
        svc->status.error = before_start(deneb_error_make(DENEB_ERROR_STORAGE,
                                                          "previous file check still stopping"));
        return DENEB_JOB_CHECK_REFUSED;
    }
    struct deneb_job_check *check = calloc(1, sizeof(*check));
    if (!check) {
        atomic_flag_clear(&occupied);
        goto failed;
    }
    check->stream.fd = -1;
    check->source_fd = -1;
    check->stage_fd = -1;
#ifdef DENEB_IMAGE_STORAGE
    check->storage = (deneb_sd_lease_t)DENEB_SD_LEASE_INIT;
#endif
    atomic_init(&check->released, false);
    atomic_init(&check->large, false);
    check->policy_dir = svc->job_policy_dir;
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
    svc->status.error = before_start(deneb_error_make(DENEB_ERROR_STORAGE,
                                                      "cannot start print file check"));
    return DENEB_JOB_CHECK_REFUSED;
}
