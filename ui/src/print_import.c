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

/* Touchscreen and Web USB copies stage in this card folder, beside the
 * spool, only while they hold the spool lock. Every job is published in
 * the spool and Web uploads stage in their own spool folders, so no job
 * or other writer uses this name. */
#define STAGE_FOLDER DENEB_PRINT_JOB_USB_STAGE_NAME
#define STAGE_FILE "job"

static bool matches_source(const print_import_t *job, int fd, int private_root)
{
    return deneb_print_job_identity_current(fd, &job->listed) &&
           (private_root < 0 ? usb_media_print_current(&job->mount, fd) :
            job->mount.disk && usb_media_id(fd) == job->mount.disk);
}

static bool source_current(const print_import_t *job, int private_root)
{
    if (!matches_source(job, job->source, private_root))
        return false;
    int root = private_root;
    if (root < 0)
        root = open(DENEB_PRINT_JOB_USB_SCAN_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (root < 0)
        return false;
    int fd = deneb_print_job_open_at(root, job->relative, O_NONBLOCK);
    if (private_root < 0)
        close(root);
    if (fd < 0)
        return false;
    bool ok = matches_source(job, fd, private_root);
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
static print_save_result_t copy_gcode(const print_import_t *job, int stage, size_t size)
{
    deneb_sha256_t hash;
    if (deneb_print_job_review_init(&hash, &job->listed))
        return PRINT_SAVE_CHANGED;
    uint8_t data[8192];
    for (size_t offset = 0; offset < size;) {
        if (atomic_load(&job->cancel))
            return PRINT_SAVE_CHANGED;
        size_t left = size - offset;
        ssize_t n = pread(job->source, data, left < sizeof(data) ? left : sizeof(data), (off_t)offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0 || write(stage, data, (size_t)n) != n)
            return PRINT_SAVE_FAILED;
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
    return strcmp(token, job->review.token) ? PRINT_SAVE_CHANGED : PRINT_SAVE_OK;
}

static print_save_result_t stage_model(print_import_t *job, int private_root,
                                       int spool, int folder, int stage, bool ufp)
{
    const deneb_sd_lease_t *lease = &job->card;
    /* The unzip child has its own descriptor table. Point it at the
     * worker's pinned source, never at the removable drive's pathname. */
    char archive[64], output[48];
    snprintf(archive, sizeof(archive), "/proc/%ld/fd/%d", (long)getpid(), job->source);
    snprintf(output, sizeof(output), "/proc/self/fd/%d", stage);
    size_t size = ufp ? deneb_print_job_file_ufp_model_size(archive) : (size_t)job->listed.st_size;
    if (!size)
        return PRINT_SAVE_FAILED;
    if (deneb_print_spool_space(lease->volume, size) != 1)
        return PRINT_SAVE_NO_SPACE;
    if (ufp) {
        if (deneb_print_job_file_extract_ufp_model_gcode(archive, output, size, &job->cancel) != DENEB_UFP_MODEL_OK)
            return PRINT_SAVE_FAILED;
    } else {
        print_save_result_t error = copy_gcode(job, stage, size);
        if (error)
            return error;
    }

    struct stat validated;
    deneb_print_job_file_metadata_t meta;
    char token[65];
    if (fstat(stage, &validated) || deneb_print_job_review(stage, &meta, token) < 0 ||
        deneb_print_job_file_check_build_volume(&meta, NULL, 0) || fsync(stage))
        return PRINT_SAVE_FAILED;
    if (deneb_print_spool_space(lease->volume, 0) != 1)
        return PRINT_SAVE_NO_SPACE;
    struct stat named;
    if (!source_current(job, private_root) || !spool_current(spool, lease, &job->approval) ||
        fstatat(folder, STAGE_FILE, &named, AT_SYMLINK_NOFOLLOW) ||
        !S_ISREG(named.st_mode) || named.st_nlink != 1 || named.st_size != (off_t)size ||
        named.st_dev != validated.st_dev || named.st_ino != validated.st_ino ||
        !deneb_print_job_identity_current(stage, &validated) || atomic_load(&job->cancel))
        return PRINT_SAVE_CHANGED;

    /* A successful rename commits the copy. Never unlink a published job
     * on a later error or navigate to it after the operator went back. */
    if (renameat2(folder, STAGE_FILE, spool, job->saved.filename, RENAME_NOREPLACE))
        return errno == EEXIST ? PRINT_SAVE_EXISTS : PRINT_SAVE_FAILED;
    if (fsync(spool) || fstat(stage, &job->published) ||
        !spool_current(spool, lease, &job->approval))
        return PRINT_SAVE_FAILED;
    return PRINT_SAVE_OK;
}

/* One private, non-printable file on the spool's volume. No full archive
 * copy or temporary job on flash. The caller holds the spool lock, so a
 * file already here was left by a copy that was forced to stop: reclaim
 * its space. Anything that is not a plain file is left alone. */
static int open_stage(int volume, int *folder)
{
    *folder = -1;
    if (mkdirat(volume, STAGE_FOLDER, 0700) && errno != EEXIST)
        return -1;
    *folder = deneb_print_job_open_at(volume, STAGE_FOLDER, O_DIRECTORY);
    if (*folder < 0)
        return -1;
    struct stat abandoned;
    if (!fstatat(*folder, STAGE_FILE, &abandoned, AT_SYMLINK_NOFOLLOW) && S_ISREG(abandoned.st_mode))
        unlinkat(*folder, STAGE_FILE, 0);
    return openat(*folder, STAGE_FILE, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
}

bool print_import_plan(const char *leaf, deneb_print_job_upload_storage_plan_t *plan)
{
    char model[sizeof(plan->filename)];
    return print_usb_job_name(leaf, model, sizeof(model)) && print_saved_leaf(model) &&
           !deneb_print_job_file_upload_storage_plan(model, plan) && !strcmp(model, plan->filename);
}

print_save_result_t print_import_save(print_import_t *job, int private_root, int queue)
{
    const char *leaf = strrchr(job->relative, '/');
    leaf = leaf ? leaf + 1 : job->relative;
    bool ufp = deneb_print_job_file_has_extension(leaf, ".ufp");
    if (!print_import_plan(leaf, &job->saved) ||
        (!ufp && (job->listed.st_size <= 0 || (uintmax_t)job->listed.st_size > SIZE_MAX)))
        return PRINT_SAVE_FAILED;
    if (atomic_load(&job->cancel) || !source_current(job, private_root))
        return PRINT_SAVE_CHANGED;

    const deneb_sd_lease_t *lease = &job->card;
    int spool = -1, own = queue < 0 ? deneb_pending_job_file_lock_empty_default() : -1;
    if (queue < 0)
        queue = own;
    print_save_result_t error = PRINT_SAVE_BUSY;
    if (queue < 0)
        goto done;
    error = PRINT_SAVE_CHANGED;
    if (!print_card_current(lease, &job->approval) ||
        (mkdirat(lease->volume, DENEB_PRINT_JOB_SPOOL_NAME, 0755) && errno != EEXIST))
        goto done;
    spool = deneb_print_job_open_at(lease->volume, DENEB_PRINT_JOB_SPOOL_NAME, O_DIRECTORY);
    if (spool < 0 || !spool_current(spool, lease, &job->approval))
        goto done;
    error = PRINT_SAVE_BUSY;
    if (flock(spool, LOCK_EX | LOCK_NB))
        goto done;
    int folder, stage = open_stage(lease->volume, &folder);
    error = PRINT_SAVE_FAILED;
    if (stage >= 0) {
        error = stage_model(job, private_root, spool, folder, stage, ufp);
        struct stat leftover;
        if (!fstatat(folder, STAGE_FILE, &leftover, AT_SYMLINK_NOFOLLOW) &&
            deneb_print_job_identity_current(stage, &leftover))
            unlinkat(folder, STAGE_FILE, 0);
        close(stage);
    }
    if (folder >= 0) {
        close(folder);
        unlinkat(lease->volume, STAGE_FOLDER, AT_REMOVEDIR);
    }
done:
    if (spool >= 0)
        close(spool);
    if (own >= 0)
        close(own);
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
    static const char *const messages[] = {
        [PRINT_SAVE_OK] = NULL, [PRINT_SAVE_FAILED] = "print.import_failed",
        [PRINT_SAVE_NO_USB] = "print.changed", [PRINT_SAVE_BUSY] = "material.busy",
        [PRINT_SAVE_CHANGED] = "print.changed", [PRINT_SAVE_EXISTS] = "print.exists",
        [PRINT_SAVE_NO_SPACE] = "print.space"
    };
    job->error = deneb_sd_acquire_ready(&job->card) ? "print.changed" : messages[print_import_save(job, -1, -1)];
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
