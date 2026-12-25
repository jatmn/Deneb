/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "print_record.h"
#include "record_file.h"
#include "sd_card.h"
#include "sha256.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define RECORD_HEADER "deneb-print-record 1\n"

void deneb_print_record_review(const deneb_print_record_t *r, char out[65])
{
    /* Strings in the on-card format are single lines. Exclude history_saved
     * since a background history append doesn't change the interruption. */
    char text[384];
    int n = snprintf(text, sizeof(text), "%s\n%s\n%s\n%lld\n%lld\n%d\n%d\n%d",
                     r->uuid, r->file, r->source, r->started_at, r->updated_at,
                     r->progress_tenths, r->elapsed, r->time_total);
    if (n < 0 || (size_t)n >= sizeof(text)) {
        out[0] = '\0';
        return;
    }
    deneb_sha256_t hash;
    uint8_t digest[32];
    deneb_sha256_init(&hash);
    deneb_sha256_update(&hash, (const uint8_t *)text, (size_t)n);
    deneb_sha256_final(&hash, digest);
    deneb_sha256_hex(digest, out);
}

int deneb_print_record_save(int dir, const char *name, const deneb_print_record_t *r)
{
    char text[DENEB_RECORD_FILE_MAX];
    char number[128];
    size_t used = sizeof(RECORD_HEADER) - 1;
    if (!r || !r->file[0] || r->progress_tenths < 0 || r->progress_tenths > 1000 ||
        r->elapsed < 0 || r->time_total < 0)
        return -1;
    memcpy(text, RECORD_HEADER, used + 1);
    snprintf(number, sizeof(number), "%lld", r->started_at);
    int ok = !deneb_record_file_put(text, sizeof(text), &used, "uuid", r->uuid) &&
             !deneb_record_file_put(text, sizeof(text), &used, "file", r->file) &&
             !deneb_record_file_put(text, sizeof(text), &used, "source", r->source) &&
             !deneb_record_file_put(text, sizeof(text), &used, "started_at", number);
    snprintf(number, sizeof(number), "%lld", r->updated_at);
    ok = ok && !deneb_record_file_put(text, sizeof(text), &used, "updated_at", number);
    snprintf(number, sizeof(number), "%d", r->progress_tenths);
    ok = ok && !deneb_record_file_put(text, sizeof(text), &used, "progress_tenths", number);
    snprintf(number, sizeof(number), "%d", r->elapsed);
    ok = ok && !deneb_record_file_put(text, sizeof(text), &used, "elapsed", number);
    snprintf(number, sizeof(number), "%d", r->time_total);
    ok = ok && !deneb_record_file_put(text, sizeof(text), &used, "time_total", number) &&
         !deneb_record_file_put(text, sizeof(text), &used, "history",
                                r->history_saved ? "saved" : "pending");
    /* The final line marks a complete record even on a filesystem
     * that could expose a short write after a crash. */
    ok = ok && !deneb_record_file_put(text, sizeof(text), &used, "end", "1");
    return ok ? deneb_record_file_write(dir, name, text, used) : -1;
}

static int bounded_int(const char *text, const char *key, long long low, long long high,
                       int *out)
{
    long long value;
    if (deneb_record_file_ll(text, key, &value) || value < low || value > high)
        return -1;
    *out = (int)value;
    return 0;
}

int deneb_print_record_load(int dir, const char *name, deneb_print_record_t *r)
{
    char text[DENEB_RECORD_FILE_MAX + 1];
    char value[16];
    int n = deneb_record_file_read(dir, name, text, sizeof(text));
    if (n <= 0)
        return n == DENEB_RECORD_FILE_ABSENT ? DENEB_PRINT_RECORD_ABSENT :
               n == DENEB_RECORD_FILE_IO ? DENEB_PRINT_RECORD_IO : DENEB_PRINT_RECORD_INVALID;
    deneb_print_record_t record = {0};
    if (strncmp(text, RECORD_HEADER, sizeof(RECORD_HEADER) - 1) ||
        deneb_record_file_field(text, "end", value, sizeof(value)) || strcmp(value, "1") ||
        deneb_record_file_field(text, "uuid", record.uuid, sizeof(record.uuid)) ||
        deneb_record_file_field(text, "file", record.file, sizeof(record.file)) ||
        !record.file[0] ||
        deneb_record_file_field(text, "source", record.source, sizeof(record.source)) ||
        deneb_record_file_ll(text, "started_at", &record.started_at) || record.started_at < 0 ||
        deneb_record_file_ll(text, "updated_at", &record.updated_at) || record.updated_at < 0 ||
        bounded_int(text, "progress_tenths", 0, 1000, &record.progress_tenths) ||
        bounded_int(text, "elapsed", 0, 0x7fffffff, &record.elapsed) ||
        bounded_int(text, "time_total", 0, 0x7fffffff, &record.time_total) ||
        deneb_record_file_field(text, "history", value, sizeof(value)) ||
        (strcmp(value, "saved") && strcmp(value, "pending")))
        return DENEB_PRINT_RECORD_INVALID;
    record.history_saved = !strcmp(value, "saved");
    /* The service follows a job by its path. A person knows the file name. */
    const char *slash = strrchr(record.file, '/');
    if (slash && slash[1])
        memmove(record.file, slash + 1, strlen(slash + 1) + 1);
    if (r)
        *r = record;
    return DENEB_PRINT_RECORD_LOADED;
}

static void history_entry(const deneb_print_record_t *r, deneb_print_history_entry_t *entry)
{
    memset(entry, 0, sizeof(*entry));
    entry->name = r->file;
    entry->uuid = r->uuid;
    entry->source = r->source;
    entry->state = DENEB_PRINT_RECORD_STATE;
    entry->time_total = r->time_total;
    entry->time_elapsed = r->elapsed;
    entry->progress = (float)r->progress_tenths / 10.0f;
    entry->started_at = r->started_at;
    /* The end is unknown. Report the last save of the job record, which
     * can be long before the interruption, for example during a pause. */
    entry->finished_at = r->updated_at;
}

static bool same_job(const deneb_print_record_t *a, const deneb_print_record_t *b)
{
    return !strcmp(a->uuid, b->uuid) && !strcmp(a->file, b->file) &&
           a->started_at == b->started_at && a->updated_at == b->updated_at;
}

int deneb_print_record_recover(int dir, deneb_print_record_t *notice,
                               deneb_print_record_history_fn save_history, void *ctx)
{
    deneb_print_record_t record;
    if (!notice)
        return -1;
    /* Staging files never became records. Their content is ignored. */
    deneb_record_file_discard_staging(dir, DENEB_PRINT_RECORD_ACTIVE);
    deneb_record_file_discard_staging(dir, DENEB_PRINT_RECORD_INTERRUPTED);

    int active = deneb_print_record_load(dir, DENEB_PRINT_RECORD_ACTIVE, &record);
    if (active == DENEB_PRINT_RECORD_IO)
        return -1;
    if (active == DENEB_PRINT_RECORD_INVALID) {
        fputs("deneb-print-record: discarding unreadable job record\n", stderr);
        if (deneb_record_file_remove(dir, DENEB_PRINT_RECORD_ACTIVE))
            return -1;
    } else if (active == DENEB_PRINT_RECORD_LOADED) {
        /* An older notice still waiting for history is replaced below.
         * Give it one more chance first. */
        deneb_print_record_t older;
        if (deneb_print_record_log_notice(dir, &older, save_history, ctx, NULL) ==
                DENEB_PRINT_RECORD_NOTICE && !older.history_saved)
            fputs("deneb-print-record: replacing a notice missing from history\n", stderr);
        /* Publish the notice before the job record goes, so a crash
         * between the two steps repeats this move instead of losing it. */
        record.history_saved = false;
        if (deneb_print_record_save(dir, DENEB_PRINT_RECORD_INTERRUPTED, &record) ||
            deneb_record_file_remove(dir, DENEB_PRINT_RECORD_ACTIVE))
            return -1;
        fprintf(stderr, "deneb-print-record: print was interrupted at %d.%d%%\n",
                record.progress_tenths / 10, record.progress_tenths % 10);
    }

    return deneb_print_record_log_notice(dir, notice, save_history, ctx, NULL);
}

int deneb_print_record_log_notice(int dir, deneb_print_record_t *notice,
                                  deneb_print_record_history_fn save_history, void *ctx,
                                  const deneb_print_record_t *unsaved)
{
    deneb_print_record_t record;
    if (!notice)
        return -1;
    int saved = deneb_print_record_load(dir, DENEB_PRINT_RECORD_INTERRUPTED, &record);
    if (saved == DENEB_PRINT_RECORD_IO)
        return -1;
    if (saved == DENEB_PRINT_RECORD_INVALID) {
        fputs("deneb-print-record: discarding unreadable interrupted notice\n", stderr);
        return deneb_record_file_remove(dir, DENEB_PRINT_RECORD_INTERRUPTED) ? -1 :
               DENEB_PRINT_RECORD_NONE;
    }
    if (saved == DENEB_PRINT_RECORD_ABSENT)
        return DENEB_PRINT_RECORD_NONE;
    /* The caller saw the append publish nothing, but could not mark the
     * notice pending again. Its memory is right, not the card. */
    if (record.history_saved && unsaved && !unsaved->history_saved &&
        same_job(&record, unsaved))
        record.history_saved = false;

    if (!record.history_saved && save_history) {
        deneb_print_history_entry_t entry;
        history_entry(&record, &entry);
        /* Mark the entry saved before appending it. A crash or an uncertain
         * append between the two can lose the entry but never adds it
         * twice. Only an append that published nothing is retried. */
        record.history_saved = true;
        if (deneb_print_record_save(dir, DENEB_PRINT_RECORD_INTERRUPTED, &record)) {
            record.history_saved = false;
        } else if (save_history(ctx, &entry) < 0) {
            record.history_saved = false;
            if (deneb_print_record_save(dir, DENEB_PRINT_RECORD_INTERRUPTED, &record))
                fputs("deneb-print-record: history entry kept pending in memory only\n",
                      stderr);
        }
    }
    *notice = record;
    return DENEB_PRINT_RECORD_NOTICE;
}

int deneb_print_record_dismiss(int dir)
{
    deneb_record_file_discard_staging(dir, DENEB_PRINT_RECORD_INTERRUPTED);
    return deneb_record_file_remove(dir, DENEB_PRINT_RECORD_INTERRUPTED);
}

int deneb_print_record_read_notice(deneb_print_record_t *out)
{
    int rc;
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    int lease_rc = deneb_sd_acquire_ready(&lease);
    if (lease_rc)
        return lease_rc == DENEB_SD_LEASE_ABSENT ? 0 : -1;
    rc = deneb_print_record_load(lease.volume, DENEB_PRINT_RECORD_INTERRUPTED, out);
    deneb_sd_release(&lease);
#else
    int dir = open(DENEB_PRINT_RECORD_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0)
        return 0;
    rc = deneb_print_record_load(dir, DENEB_PRINT_RECORD_INTERRUPTED, out);
    close(dir);
#endif
    if (rc == DENEB_PRINT_RECORD_LOADED)
        return 1;
    return rc == DENEB_PRINT_RECORD_ABSENT || rc == DENEB_PRINT_RECORD_INVALID ? 0 : -1;
}
