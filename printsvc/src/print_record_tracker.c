/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "print_record_tracker.h"

#include "print_state_rules.h"
#include "record_file.h"
#include "sd_card.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#ifdef DENEB_IMAGE_STORAGE
#include <sys/file.h>
#endif

#define RETRY_ACTIVE_MS 2000
#define RETRY_IDLE_MS 15000
/* History retries double from RETRY_IDLE_MS up to 16 minutes. */
#define RETRY_HISTORY_MAX_MS 960000

void deneb_print_record_tracker_init(deneb_print_record_tracker_t *t)
{
    if (!t)
        return;
    memset(t, 0, sizeof(*t));
    t->dir = DENEB_PRINT_RECORD_DIR;
    t->saved_tenths = -1;
}

static bool job_present(const deneb_status_t *status)
{
    return deneb_status_has_active_print(status) && status->file[0] &&
           strcmp(status->file, DENEB_PRINT_NONE_VALUE);
}

static void begin_job(deneb_print_record_tracker_t *t, const deneb_status_t *status,
                      long long wall_s)
{
    memset(&t->job, 0, sizeof(t->job));
    snprintf(t->job.uuid, sizeof(t->job.uuid), "%s", status->uuid);
    snprintf(t->job.file, sizeof(t->job.file), "%s", status->file);
    snprintf(t->job.source, sizeof(t->job.source), "%s", status->source);
    t->job.started_at = wall_s > 0 ? wall_s : 0;
    t->tracking = true;
    t->dirty = true;
    t->clear_pending = false;
    t->saved_tenths = -1;
    t->next_try_ms = 0;
    /* A new print means the owner has seen the plate. Retire the notice. */
    if (t->notice || t->history_pending)
        t->dismiss_pending = true;
    t->notice = false;
}

static void update_job(deneb_print_record_tracker_t *t, const deneb_status_t *status,
                       long long now_ms)
{
    float percent = deneb_print_progress_percent(status->time_total, status->time_left);
    int tenths = (int)(percent * 10.0f + 0.5f);
    t->job.progress_tenths = tenths < 0 ? 0 : tenths > 1000 ? 1000 : tenths;
    int elapsed = deneb_print_elapsed_seconds(status->time_total, status->time_left);
    t->job.elapsed = elapsed > 0 ? elapsed : 0;
    t->job.time_total = status->time_total > 0 ? status->time_total : 0;
    if (t->dirty || t->job.progress_tenths == t->saved_tenths)
        return;
    if (t->job.progress_tenths - t->saved_tenths >= DENEB_PRINT_RECORD_SAVE_TENTHS ||
        now_ms - t->last_save_ms >= DENEB_PRINT_RECORD_SAVE_MS)
        t->dirty = true;
}

#ifdef DENEB_IMAGE_STORAGE
static int append_history(void *ctx, const deneb_print_history_entry_t *entry)
{
    return deneb_print_history_append_leased(ctx, entry);
}
#else
static int append_history(void *ctx, const deneb_print_history_entry_t *entry)
{
    char path[512];
    int n = snprintf(path, sizeof(path), "%s/%s", (const char *)ctx, DENEB_HISTORY_NAME);
    if (n < 0 || (size_t)n >= sizeof(path))
        return -1;
    return deneb_print_history_append_entry(path, entry);
}
#endif

static void take_notice(deneb_print_record_tracker_t *t, int rc,
                        const deneb_print_record_t *record)
{
    /* A print started before the card was readable supersedes the notice. */
    if (rc == DENEB_PRINT_RECORD_NOTICE && t->tracking)
        t->dismiss_pending = true;
    t->notice = rc == DENEB_PRINT_RECORD_NOTICE && !t->dismiss_pending;
    /* Even a dismissed notice keeps its file until history has the entry. */
    t->history_pending = rc == DENEB_PRINT_RECORD_NOTICE && !record->history_saved;
    if (rc == DENEB_PRINT_RECORD_NOTICE)
        t->interrupted = *record;
}

/* False when a job record or a dismissal still has to be written. The
 * history entry is retried on its own, slower schedule. */
static bool flush(deneb_print_record_tracker_t *t, int dir, void *history_ctx, long long now_ms,
                  long long wall_s, bool history_due)
{
    deneb_print_record_t record;
    if (!t->moved) {
        int rc = deneb_print_record_recover(dir, &record, append_history, history_ctx);
        if (rc < 0)
            return false;
        t->moved = true;
        take_notice(t, rc, &record);
    } else if (t->history_pending && history_due) {
        int rc = deneb_print_record_log_notice(dir, &record, append_history, history_ctx,
                                               &t->interrupted);
        if (rc >= 0)
            take_notice(t, rc, &record);
    }

    bool ok = true;
    /* Dismissal waits for the history entry, so a dismissed or superseded
     * notice still reaches history. */
    if (t->dismiss_pending && !t->history_pending) {
        if (deneb_print_record_dismiss(dir) == 0)
            t->dismiss_pending = false;
        else
            ok = false;
    }
    if (t->clear_pending) {
        if (deneb_record_file_remove(dir, DENEB_PRINT_RECORD_ACTIVE) == 0)
            t->clear_pending = false;
        else
            ok = false;
    } else if (t->tracking && t->dirty) {
        t->job.updated_at = wall_s > 0 ? wall_s : t->job.started_at;
        if (deneb_print_record_save(dir, DENEB_PRINT_RECORD_ACTIVE, &t->job) == 0) {
            t->dirty = false;
            t->saved_tenths = t->job.progress_tenths;
            t->last_save_ms = now_ms;
        } else {
            ok = false;
        }
    }
    return ok;
}

void deneb_print_record_tracker_poll(deneb_print_record_tracker_t *t,
                                     const deneb_status_t *status,
                                     long long now_ms, long long wall_s)
{
    if (!t || !status)
        return;
    if (job_present(status)) {
        if (!t->tracking || strcmp(t->job.uuid, status->uuid) ||
            strcmp(t->job.file, status->file))
            begin_job(t, status, wall_s);
        update_job(t, status, now_ms);
    } else if (t->tracking) {
        /* Completion, Stop and failure all end here. History records how. */
        t->tracking = false;
        t->dirty = false;
        t->clear_pending = true;
        t->next_try_ms = 0;
    }

    bool files_due = !t->moved || t->dirty || t->clear_pending ||
                     (t->dismiss_pending && !t->history_pending);
    bool history_due = t->history_pending && now_ms >= t->history_next_ms;
    if (!(files_due && now_ms >= t->next_try_ms) && !history_due)
        return;

    bool ok = false, ran = false;
    bool history_was_pending = t->history_pending;
#ifdef DENEB_IMAGE_STORAGE
    /* The same volume lease and writer lock as the print history. */
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    if (!deneb_sd_acquire_ready(&lease)) {
        if (!flock(lease.volume, LOCK_EX | LOCK_NB)) {
            ok = flush(t, lease.volume, &lease, now_ms, wall_s, history_due);
            ran = true;
        }
        deneb_sd_release(&lease);
    }
#else
    int dir = open(t->dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir >= 0) {
        ok = flush(t, dir, (void *)t->dir, now_ms, wall_s, history_due);
        ran = true;
        close(dir);
    }
#endif
    t->next_try_ms = ok ? 0 : now_ms + (t->tracking ? RETRY_ACTIVE_MS : RETRY_IDLE_MS);
    if (!t->history_pending) {
        t->history_retry_ms = 0;
        t->history_next_ms = 0;
    } else if (!ran) {
        /* No card or lock: no attempt was made. Wait like the files do. */
        t->history_next_ms = t->next_try_ms;
    } else if (history_due || !history_was_pending) {
        /* An attempt writes the card twice. Back off while it fails. */
        if (t->history_retry_ms < RETRY_IDLE_MS)
            t->history_retry_ms = RETRY_IDLE_MS;
        else if (t->history_retry_ms < RETRY_HISTORY_MAX_MS / 2)
            t->history_retry_ms *= 2;
        else
            t->history_retry_ms = RETRY_HISTORY_MAX_MS;
        t->history_next_ms = now_ms + t->history_retry_ms;
    }
}

int deneb_print_record_tracker_dismiss(deneb_print_record_tracker_t *t)
{
    if (!t || (!t->notice && !t->history_pending))
        return -1;
    t->notice = false;
    t->dismiss_pending = true;
    t->next_try_ms = 0;
    return 0;
}
