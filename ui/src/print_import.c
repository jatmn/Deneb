/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "print_import.h"
#include "print_spool_space.h"
#include "pending_job_file.h"
#include "print_state_rules.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>

static bool source_current(const print_import_t *job)
{
    if (!usb_media_print_current(&job->mount, job->source) ||
        !deneb_print_job_identity_current(job->source, &job->listed))
        return false;
    int root = open(DENEB_PRINT_JOB_USB_SCAN_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (root < 0)
        return false;
    int fd = deneb_print_job_open_at(root, job->relative, O_NONBLOCK);
    close(root);
    if (fd < 0)
        return false;
    bool ok = usb_media_print_current(&job->mount, fd) &&
              deneb_print_job_identity_current(fd, &job->listed);
    close(fd);
    return ok;
}

static bool spool_current(int spool, const deneb_sd_lease_t *lease, const struct stat *approval)
{
    struct stat held, named;
    return print_card_current(lease, approval) && !fstat(spool, &held) &&
           !fstatat(lease->volume, DENEB_PRINT_JOB_SPOOL_NAME, &named, AT_SYMLINK_NOFOLLOW) &&
           held.st_dev == named.st_dev && held.st_ino == named.st_ino;
}

/* Match the reviewed USB identity and metadata window against the bytes
 * actually copied. The saved review later uses the new file's identity. */
static const char *copy_gcode(const print_import_t *job, int stage, size_t size)
{
    deneb_sha256_t hash;
    if (deneb_print_job_review_init(&hash, &job->listed))
        return "print.changed";
    uint8_t data[8192];
    for (size_t offset = 0; offset < size;) {
        if (atomic_load(&job->cancel))
            return "print.changed";
        size_t left = size - offset;
        ssize_t n = pread(job->source, data, left < sizeof(data) ? left : sizeof(data), (off_t)offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0 || write(stage, data, (size_t)n) != n)
            return "print.import_failed";
        if (offset < DENEB_REVIEW_BYTES) {
            size_t header = DENEB_REVIEW_BYTES - offset;
            deneb_sha256_update(&hash, data, (size_t)n < header ? (size_t)n : header);
        }
        offset += (size_t)n;
    }
    uint8_t digest[32];
    char token[65];
    deneb_sha256_final(&hash, digest);
    deneb_sha256_hex(digest, token);
    return strcmp(token, job->review.token) ? "print.changed" : NULL;
}

static const char *stage_model(print_import_t *job, const deneb_sd_lease_t *lease,
                               int spool, int stage, const char *temporary, bool ufp)
{
    /* The unzip child has its own descriptor table. Point it at the
     * worker's pinned source, never at the removable drive's pathname. */
    char archive[64], output[48];
    snprintf(archive, sizeof(archive), "/proc/%ld/fd/%d", (long)getpid(), job->source);
    snprintf(output, sizeof(output), "/proc/self/fd/%d", stage);
    size_t size = ufp ? deneb_print_job_file_ufp_model_size(archive) : (size_t)job->listed.st_size;
    if (!size)
        return "print.import_failed";
    if (deneb_print_spool_space(lease->volume, size) != 1)
        return "print.space";
    if (ufp) {
        if (deneb_print_job_file_extract_ufp_model_gcode(archive, output, size, &job->cancel) != DENEB_UFP_MODEL_OK)
            return "print.import_failed";
    } else {
        const char *error = copy_gcode(job, stage, size);
        if (error)
            return error;
    }

    struct stat validated;
    deneb_print_job_file_metadata_t meta;
    char token[65];
    if (fstat(stage, &validated) || deneb_print_job_review(stage, &meta, token) < 0 ||
        deneb_print_job_file_check_build_volume(&meta, NULL, 0) || fsync(stage))
        return "print.import_failed";
    if (deneb_print_spool_space(lease->volume, 0) != 1)
        return "print.space";
    struct stat named;
    if (!source_current(job) || !spool_current(spool, lease, &job->approval) ||
        fstatat(spool, temporary, &named, AT_SYMLINK_NOFOLLOW) ||
        !S_ISREG(named.st_mode) || named.st_nlink != 1 || named.st_size != (off_t)size ||
        named.st_dev != validated.st_dev || named.st_ino != validated.st_ino ||
        !deneb_print_job_identity_current(stage, &validated) || atomic_load(&job->cancel))
        return "print.changed";

    /* A successful rename commits the copy. Never unlink a published job
     * on a later error or navigate to it after the operator went back. */
    if (renameat2(spool, temporary, spool, job->saved.filename, RENAME_NOREPLACE))
        return errno == EEXIST ? "print.exists" : "print.import_failed";
    if (fsync(spool) || fstat(stage, &job->published) ||
        !spool_current(spool, lease, &job->approval))
        return "print.changed";
    return NULL;
}

static const char *save_job(print_import_t *job)
{
    const char *leaf = strrchr(job->relative, '/');
    leaf = leaf ? leaf + 1 : job->relative;
    bool ufp = deneb_print_job_file_has_extension(leaf, ".ufp");
    char model[sizeof(job->saved.filename)];
    if (ufp) {
        if (deneb_print_job_file_replace_extension(leaf, ".gcode", model, sizeof(model)))
            return "print.import_failed";
        leaf = model;
    } else if (!deneb_print_job_file_has_extension(leaf, ".gcode") ||
               job->listed.st_size <= 0 || (uintmax_t)job->listed.st_size > SIZE_MAX) {
        return "print.import_failed";
    }
    if (!print_saved_leaf(leaf) || !deneb_print_file_is_candidate(leaf) ||
        deneb_print_job_file_upload_storage_plan(leaf, &job->saved) || strcmp(leaf, job->saved.filename))
        return "print.import_failed";
    if (atomic_load(&job->cancel) || !source_current(job))
        return "print.changed";

    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    if (deneb_sd_acquire_ready(&lease))
        return "print.changed";
    int spool = -1, queue = deneb_pending_job_file_lock_empty_default();
    const char *error = "material.busy";
    if (queue < 0)
        goto done;
    error = "print.changed";
    if (!print_card_current(&lease, &job->approval) ||
        (mkdirat(lease.volume, DENEB_PRINT_JOB_SPOOL_NAME, 0755) && errno != EEXIST))
        goto done;
    spool = deneb_print_job_open_at(lease.volume, DENEB_PRINT_JOB_SPOOL_NAME, O_DIRECTORY);
    if (spool < 0 || !spool_current(spool, &lease, &job->approval))
        goto done;
    error = "material.busy";
    if (flock(spool, LOCK_EX | LOCK_NB))
        goto done;
    /* One private, non-printable file on the same volume. No full archive
     * copy, temporary job on flash or per-job directory to leave behind. */
    char path[64];
    snprintf(path, sizeof(path), "/proc/self/fd/%d/.upload-XXXXXX", spool);
    int stage = mkostemp(path, O_CLOEXEC);
    error = "print.import_failed";
    if (stage >= 0) {
        const char *temporary = strrchr(path, '/') + 1;
        error = stage_model(job, &lease, spool, stage, temporary, ufp);
        struct stat leftover;
        if (!fstatat(spool, temporary, &leftover, AT_SYMLINK_NOFOLLOW) &&
            deneb_print_job_identity_current(stage, &leftover))
            unlinkat(spool, temporary, 0);
        close(stage);
    }
done:
    if (spool >= 0)
        close(spool);
    if (queue >= 0)
        close(queue);
    if (error)
        deneb_sd_release(&lease);
    else
        job->card = lease;
    return error;
}

static void release_review(print_import_t *job)
{
    if (job->reader >= 0)
        close(job->reader);
    deneb_sd_release(&job->card);
    free(job->pixels);
}

/* The second of Back and worker completion releases an unwanted review.
 * Neither side waits for I/O on the other, even when the screen is gone. */
void print_import_cancel(print_import_t *job)
{
    if (!atomic_exchange(&job->cancel, true) && atomic_exchange(&job->handoff, true))
        release_review(job);
}

void *print_import_worker(void *request)
{
    print_import_t *job = request;
    job->card = (deneb_sd_lease_t)DENEB_SD_LEASE_INIT;
    job->reader = -1;
    job->pixels = NULL;
    job->error = save_job(job);
    close(job->source);
    if (!job->error && !atomic_load(&job->cancel)) {
        char proc[48];
        job->reader = preview_open(job->saved.dest_path, &job->review, proc);
        if (job->reader < 0 || !deneb_print_job_identity_current(job->reader, &job->published) ||
            !print_card_current(&job->card, &job->approval))
            job->error = "print.changed";
        else
            job->pixels = deneb_print_job_file_read_gcode_thumbnail_fd(job->reader);
    }
    if (job->error || atomic_exchange(&job->handoff, true))
        release_review(job);
    atomic_store(&job->done, true);
    return NULL;
}
