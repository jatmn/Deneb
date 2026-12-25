/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "print_record_tracker.h"

#include "print_state_rules.h"
#include "record_file.h"
#include "sd_card.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef DENEB_IMAGE_STORAGE
#include <sys/file.h>
#endif

#define RETRY_ACTIVE_MS 2000
#define RETRY_IDLE_MS 15000
/* History retries double from RETRY_IDLE_MS up to 16 minutes. */
#define RETRY_HISTORY_MAX_MS 960000

/* A card can take seconds to confirm a write, and the controller needs its
 * next lines in the meantime. So a pass works on a copy of the tracker, and
 * the live one takes over only what the pass has done. */
struct deneb_print_record_pass {
    atomic_bool released; /* set by the first of both owners, the last one frees */
    deneb_print_record_tracker_t t;
    long long now_ms, wall_s;
    bool history_due, history_was_pending;
    bool ran, ok;
    int notice; /* DENEB_PRINT_RECORD_..., or -1 without an answer */
    bool dismissed, cleared, saved;
};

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
    t->changes++;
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
    /* A new print means the owner has seen the plate. Retire the notice, also
     * one that the card has yet to return. */
    if (t->notice || t->history_pending || !t->moved)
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
    t->notice = rc == DENEB_PRINT_RECORD_NOTICE && !t->dismiss_pending;
    /* Even a dismissed notice keeps its file until history has the entry. */
    t->history_pending = rc == DENEB_PRINT_RECORD_NOTICE && !record->history_saved;
    if (rc == DENEB_PRINT_RECORD_NOTICE)
        t->interrupted = *record;
}

/* False when a job record or a dismissal still has to be written. The
 * history entry is retried on its own, slower schedule. */
static bool flush(struct deneb_print_record_pass *pass, int dir, void *history_ctx)
{
    deneb_print_record_tracker_t *t = &pass->t;
    deneb_print_record_t record;
    if (!t->moved) {
        pass->notice = deneb_print_record_recover(dir, &record, append_history, history_ctx);
        if (pass->notice < 0)
            return false;
    } else if (t->history_pending && pass->history_due) {
        pass->notice = deneb_print_record_log_notice(dir, &record, append_history, history_ctx,
                                                     &t->interrupted);
    }
    if (pass->notice >= 0)
        take_notice(t, pass->notice, &record);
    /* Without a notice on the card there is nothing to dismiss. */
    pass->dismissed = pass->notice == DENEB_PRINT_RECORD_NONE;

    bool ok = true;
    /* Dismissal waits for the history entry, so a dismissed or superseded
     * notice still reaches history. */
    if (t->dismiss_pending && !t->history_pending && !pass->dismissed) {
        pass->dismissed = deneb_print_record_dismiss(dir) == 0;
        ok = pass->dismissed;
    }
    if (t->clear_pending) {
        pass->cleared = deneb_record_file_remove(dir, DENEB_PRINT_RECORD_ACTIVE) == 0;
        ok = ok && pass->cleared;
    } else if (t->tracking && t->dirty) {
        t->job.updated_at = pass->wall_s > 0 ? pass->wall_s : t->job.started_at;
        pass->saved = deneb_print_record_save(dir, DENEB_PRINT_RECORD_ACTIVE, &t->job) == 0;
        ok = ok && pass->saved;
    }
    return ok;
}

static void *run_pass(void *arg)
{
    struct deneb_print_record_pass *pass = arg;
#ifdef DENEB_IMAGE_STORAGE
    /* The same volume lease and writer lock as the print history. */
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    if (!deneb_sd_acquire_ready(&lease)) {
        if (!flock(lease.volume, LOCK_EX | LOCK_NB)) {
            pass->ok = flush(pass, lease.volume, &lease);
            pass->ran = true;
        }
        deneb_sd_release(&lease);
    }
#else
    int dir = open(pass->t.dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir >= 0) {
        pass->ok = flush(pass, dir, (void *)pass->t.dir);
        pass->ran = true;
        close(dir);
    }
#endif
    if (atomic_exchange(&pass->released, true))
        free(pass);
    return NULL;
}

/* When the next pass may start, after one that did what it says. */
static void schedule(deneb_print_record_tracker_t *t, const struct deneb_print_record_pass *pass,
                     long long now_ms)
{
    t->next_try_ms = pass->ok ? 0 : now_ms + (t->tracking ? RETRY_ACTIVE_MS : RETRY_IDLE_MS);
    if (!t->history_pending) {
        t->history_retry_ms = 0;
        t->history_next_ms = 0;
    } else if (!pass->ran) {
        /* No card or lock: no attempt was made. Wait like the files do. */
        t->history_next_ms = t->next_try_ms;
    } else if (pass->history_due || !pass->history_was_pending) {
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

/* False while a pass still runs. Its result can be older than the live state:
 * the job can have ended, or another one can have begun. */
static bool collect(deneb_print_record_tracker_t *t, long long now_ms)
{
    struct deneb_print_record_pass *pass = t->pass;
    if (!pass)
        return true;
    if (!atomic_load(&pass->released))
        return false;
    t->pass = NULL;
    /* The pass has retired the notice for a print that may be over by now. */
    if (pass->t.dismiss_pending)
        t->dismiss_pending = true;
    if (pass->notice >= 0) {
        t->moved = true;
        take_notice(t, pass->notice, &pass->t.interrupted);
    }
    if (pass->dismissed)
        t->dismiss_pending = false;
    if (pass->cleared)
        t->clear_pending = false;
    if (pass->saved && pass->t.changes == t->changes) {
        t->dirty = false;
        t->saved_tenths = pass->t.job.progress_tenths;
        t->last_save_ms = pass->now_ms;
    }
    schedule(t, pass, now_ms);
    /* What came up in the meantime has not failed yet, so it does not wait. */
    if (pass->t.changes != t->changes)
        t->next_try_ms = 0;
    free(pass);
    return true;
}

static void start(deneb_print_record_tracker_t *t, long long now_ms, long long wall_s,
                  bool history_due)
{
    struct deneb_print_record_pass *pass = calloc(1, sizeof(*pass));
    if (!pass) {
        t->next_try_ms = t->history_next_ms = now_ms + RETRY_ACTIVE_MS;
        return;
    }
    pass->t = *t;
    pass->now_ms = now_ms;
    pass->wall_s = wall_s;
    pass->history_due = history_due;
    pass->history_was_pending = t->history_pending;
    pass->notice = -1;
    pthread_t worker;
    if (pthread_create(&worker, NULL, run_pass, pass)) {
        schedule(t, pass, now_ms);
        free(pass);
        return;
    }
    pthread_detach(worker);
    t->pass = pass;
}

static bool files_due(const deneb_print_record_tracker_t *t, long long now_ms)
{
    return now_ms >= t->next_try_ms &&
           (!t->moved || t->dirty || t->clear_pending ||
            (t->dismiss_pending && !t->history_pending));
}

static void observe(deneb_print_record_tracker_t *t, const deneb_status_t *status,
                    long long now_ms, long long wall_s)
{
    if (job_present(status)) {
        if (!t->tracking || strcmp(t->job.uuid, status->uuid) ||
            strcmp(t->job.file, status->file))
            begin_job(t, status, wall_s);
        update_job(t, status, now_ms);
    } else if (t->tracking) {
        /* Completion, Stop and failure all end here. History records how. */
        t->changes++;
        t->tracking = false;
        t->dirty = false;
        t->clear_pending = true;
        t->next_try_ms = 0;
    }
}

void deneb_print_record_tracker_poll(deneb_print_record_tracker_t *t,
                                     const deneb_status_t *status,
                                     long long now_ms, long long wall_s)
{
    if (!t || !status)
        return;
    bool free_to_start = collect(t, now_ms);
    observe(t, status, now_ms, wall_s);

    bool history_due = t->history_pending && now_ms >= t->history_next_ms;
    if (free_to_start && (files_due(t, now_ms) || history_due))
        start(t, now_ms, wall_s, history_due);
}

void deneb_print_record_tracker_close(deneb_print_record_tracker_t *t,
                                      const deneb_status_t *status,
                                      long long now_ms, long long wall_s)
{
    if (!t || !status)
        return;
    /* The job can have ended after the last poll. */
    observe(t, status, now_ms, wall_s);
    const struct timespec step = {.tv_nsec = 10000000};
    int steps = DENEB_PRINT_RECORD_CLOSE_MS / 10;
    for (bool started = false;; started = true) {
        while (!collect(t, now_ms)) {
            if (!steps--) {
                fputs("deneb-print-record: the card did not confirm in time\n", stderr);
                struct deneb_print_record_pass *pass = t->pass;
                t->pass = NULL;
                if (atomic_exchange(&pass->released, true))
                    free(pass);
                return;
            }
            nanosleep(&step, NULL);
        }
        t->next_try_ms = 0; /* there is no later try */
        /* A service that has never looked at the card leaves it alone. */
        if (started || !t->moved || !files_due(t, now_ms))
            return;
        start(t, now_ms, wall_s, false);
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
