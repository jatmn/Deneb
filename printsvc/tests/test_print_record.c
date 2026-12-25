/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#define _GNU_SOURCE
#include "ipc_zmq.h"
#include "print_record.h"
#include "print_record_tracker.h"
#include "print_state_rules.h"
#include "record_file.h"
#include "service.h"
#include "status_state.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool card_missing;

#ifdef DENEB_IMAGE_STORAGE
/* The host has no card. Lease the test directory, as the image leases the
 * card volume, so the history writer and record share one directory. */
int __wrap_deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    if (card_missing)
        return DENEB_SD_LEASE_ABSENT;
    lease->volume = open(".", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    lease->lock = lease->volume >= 0 ? fcntl(lease->volume, F_DUPFD_CLOEXEC, 0) : -1;
    if (lease->lock < 0) {
        deneb_sd_release(lease);
        return DENEB_SD_LEASE_UNAVAILABLE;
    }
    return 0;
}

bool __wrap_deneb_sd_lease_current(const deneb_sd_lease_t *lease)
{
    return lease->lock >= 0 && lease->volume >= 0;
}
#endif

static int exists(const char *name)
{
    return access(name, F_OK) == 0;
}

static void put(const char *name, const char *text)
{
    FILE *f = fopen(name, "w");
    assert(f && fputs(text, f) >= 0 && fclose(f) == 0);
}

static int count(const char *name, const char *needle)
{
    char text[16384] = "";
    FILE *f = fopen(name, "r");
    if (!f)
        return 0;
    size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = '\0';
    int found = 0;
    for (const char *p = text; (p = strstr(p, needle)); p += strlen(needle))
        found++;
    return found;
}

static void printing(deneb_status_t *status, const char *file, const char *uuid,
                     int total, int left)
{
    deneb_status_init(status);
    status->state = DENEB_PRINT_STATE_PRINTING;
    snprintf(status->file, sizeof(status->file), "%s", file);
    snprintf(status->uuid, sizeof(status->uuid), "%s", uuid);
    snprintf(status->source, sizeof(status->source), "%s", "USB");
    status->time_total = total;
    status->time_left = left;
}

static void tracker(deneb_print_record_tracker_t *t)
{
    deneb_print_record_tracker_init(t);
    t->dir = ".";
}

static void remove_card(deneb_print_record_tracker_t *t, bool missing)
{
    card_missing = missing;
    t->dir = missing ? "missing" : ".";
}

static void reset_dir(void)
{
    static const char *names[] = {
        DENEB_PRINT_RECORD_ACTIVE, DENEB_PRINT_RECORD_INTERRUPTED,
        "." DENEB_PRINT_RECORD_ACTIVE ".tmp", "." DENEB_PRINT_RECORD_INTERRUPTED ".tmp",
        DENEB_HISTORY_NAME,
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        unlink(names[i]);
}

/* Start, progress, completion. The record exists only while the job does. */
static void test_lifecycle(void)
{
    static const deneb_print_state_t endings[] = {
        DENEB_PRINT_STATE_COMPLETE, DENEB_PRINT_STATE_IDLE, DENEB_PRINT_STATE_ERROR,
    };
    for (size_t i = 0; i < sizeof(endings) / sizeof(endings[0]); ++i) {
        reset_dir();
        deneb_print_record_tracker_t t;
        deneb_status_t status;
        tracker(&t);
        deneb_status_init(&status);
        deneb_print_record_tracker_poll(&t, &status, 1000, 1700000000);
        assert(t.moved && !t.notice && !exists(DENEB_PRINT_RECORD_ACTIVE));

        printing(&status, "cube.gcode", "11111111-2222-4333-8aaa-bbbbbbbbbbbb", 1000, 1000);
        deneb_print_record_tracker_poll(&t, &status, 2000, 1700000001);
        deneb_print_record_t r;
        assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1);
        assert(!strcmp(r.file, "cube.gcode") && r.progress_tenths == 0 &&
               r.started_at == 1700000001 && !strcmp(r.source, "USB"));

        /* Small steps are not written. Five percent is. */
        status.time_left = 990;
        deneb_print_record_tracker_poll(&t, &status, 3000, 1700000002);
        assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1 &&
               r.progress_tenths == 0);
        status.time_left = 900;
        deneb_print_record_tracker_poll(&t, &status, 4000, 1700000003);
        assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1 &&
               r.progress_tenths == 100 && r.elapsed == 100 && r.time_total == 1000 &&
               r.updated_at == 1700000003);
        /* A slow job is still saved after the interval. */
        status.time_left = 899;
        deneb_print_record_tracker_poll(&t, &status, 4000 + DENEB_PRINT_RECORD_SAVE_MS, 1700000400);
        assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1 &&
               r.progress_tenths == 101);

        status.state = endings[i];
        if (endings[i] != DENEB_PRINT_STATE_ERROR)
            strcpy(status.file, DENEB_PRINT_NONE_VALUE);
        deneb_print_record_tracker_poll(&t, &status, 6000 + DENEB_PRINT_RECORD_SAVE_MS, 1700000500);
        assert(!exists(DENEB_PRINT_RECORD_ACTIVE) && !t.tracking && !t.notice);
        /* A normal end adds no interrupted entry. The API logs the outcome. */
        assert(!count(DENEB_HISTORY_NAME, DENEB_PRINT_RECORD_STATE));
    }
}

static void leave_interrupted_job(void)
{
    deneb_print_record_tracker_t t;
    deneb_status_t status;
    tracker(&t);
    printing(&status, "boat \"v2\".gcode", "11111111-2222-4333-8aaa-bbbbbbbbbbbb", 1000, 400);
    deneb_print_record_tracker_poll(&t, &status, 1000, 1700000100);
    assert(exists(DENEB_PRINT_RECORD_ACTIVE));
    /* Power is lost here: no completion is ever observed. */
}

static void test_interrupted_notice(void)
{
    reset_dir();
    leave_interrupted_job();

    deneb_print_record_tracker_t t;
    deneb_status_t idle;
    tracker(&t);
    deneb_status_init(&idle);
    deneb_print_record_tracker_poll(&t, &idle, 1000, 1700001000);
    assert(t.notice && !t.history_pending && !exists(DENEB_PRINT_RECORD_ACTIVE));
    assert(!strcmp(t.interrupted.file, "boat \"v2\".gcode") &&
           t.interrupted.progress_tenths == 600 && t.interrupted.history_saved);
    assert(count(DENEB_HISTORY_NAME, "\"state\":\"interrupted\"") == 1);
    assert(count(DENEB_HISTORY_NAME, "boat \\\"v2\\\".gcode") == 1);

    /* A second restart before dismissal keeps the notice and the single entry. */
    tracker(&t);
    deneb_print_record_tracker_poll(&t, &idle, 1000, 1700002000);
    assert(t.notice && count(DENEB_HISTORY_NAME, "\"state\":\"interrupted\"") == 1);
    deneb_print_record_t shown;
    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_INTERRUPTED, &shown) == 1);
#ifdef DENEB_IMAGE_STORAGE
    /* Readers in other processes use their own card lease. */
    assert(deneb_print_record_read_notice(&shown) == 1 && shown.progress_tenths == 600);
#endif

    /* Dismissal removes the notice once. Nothing else changes. */
    assert(deneb_print_record_tracker_dismiss(&t) == 0 && !t.notice);
    deneb_print_record_tracker_poll(&t, &idle, 1100, 1700002001);
    assert(!exists(DENEB_PRINT_RECORD_INTERRUPTED) && !t.notice);
    assert(deneb_print_record_tracker_dismiss(&t) == -1);
    tracker(&t);
    deneb_print_record_tracker_poll(&t, &idle, 1000, 1700003000);
    assert(!t.notice && count(DENEB_HISTORY_NAME, "\"state\":\"interrupted\"") == 1);
}

/* A crash while writing leaves only the staging file. It is never read. */
static void test_partial_and_corrupt_records(void)
{
    deneb_print_record_tracker_t t;
    deneb_status_t idle;
    deneb_status_init(&idle);

    reset_dir();
    put("." DENEB_PRINT_RECORD_ACTIVE ".tmp", "deneb-print-record 1\nuuid=x\nfile=half");
    tracker(&t);
    deneb_print_record_tracker_poll(&t, &idle, 1000, 1700000000);
    assert(t.moved && !t.notice && !exists("." DENEB_PRINT_RECORD_ACTIVE ".tmp"));
    assert(!count(DENEB_HISTORY_NAME, DENEB_PRINT_RECORD_STATE));

    /* A staging file beside a committed record changes nothing. */
    reset_dir();
    leave_interrupted_job();
    put("." DENEB_PRINT_RECORD_ACTIVE ".tmp", "garbage");
    tracker(&t);
    deneb_print_record_tracker_poll(&t, &idle, 1000, 1700000000);
    assert(t.notice && t.interrupted.progress_tenths == 600);

    static const char *corrupt[] = {
        "",
        "deneb-print-record 1\nuuid=u\nfile=a.gcode\n", /* torn: no end */
        "deneb-print-record 2\nuuid=u\nfile=a.gcode\nsource=USB\nstarted_at=1\n"
        "updated_at=1\nprogress_tenths=1\nelapsed=1\ntime_total=1\nhistory=pending\nend=1\n",
        "deneb-print-record 1\nuuid=u\nfile=a.gcode\nsource=USB\nstarted_at=1\n"
        "updated_at=1\nprogress_tenths=1001\nelapsed=1\ntime_total=1\nhistory=pending\nend=1\n",
        "deneb-print-record 1\nuuid=u\nfile=\nsource=USB\nstarted_at=1\n"
        "updated_at=1\nprogress_tenths=1\nelapsed=1\ntime_total=1\nhistory=pending\nend=1\n",
        "deneb-print-record 1\nuuid=u\nfile=a.gcode\nsource=USB\nstarted_at=x\n"
        "updated_at=1\nprogress_tenths=1\nelapsed=1\ntime_total=1\nhistory=pending\nend=1\n",
    };
    for (size_t i = 0; i < sizeof(corrupt) / sizeof(corrupt[0]); ++i) {
        reset_dir();
        put(DENEB_PRINT_RECORD_ACTIVE, corrupt[i]);
        tracker(&t);
        deneb_print_record_tracker_poll(&t, &idle, 1000, 1700000000);
        assert(t.moved && !t.notice && !exists(DENEB_PRINT_RECORD_ACTIVE));
        assert(!count(DENEB_HISTORY_NAME, DENEB_PRINT_RECORD_STATE));
        /* An unreadable notice is discarded the same way. */
        put(DENEB_PRINT_RECORD_INTERRUPTED, corrupt[i]);
        tracker(&t);
        deneb_print_record_tracker_poll(&t, &idle, 1000, 1700000000);
        assert(!t.notice && !exists(DENEB_PRINT_RECORD_INTERRUPTED));
    }

    /* The valid form, written by hand, is accepted. */
    reset_dir();
    put(DENEB_PRINT_RECORD_ACTIVE,
        "deneb-print-record 1\nuuid=u\nfile=a.gcode\nsource=USB\nstarted_at=0\n"
        "updated_at=0\nprogress_tenths=1000\nelapsed=0\ntime_total=0\nhistory=saved\nend=1\n");
    tracker(&t);
    deneb_print_record_tracker_poll(&t, &idle, 1000, 1700000000);
    assert(t.notice && !t.interrupted.started_at);
    assert(count(DENEB_HISTORY_NAME, "\"state\":\"interrupted\"") == 1);
}

/* A new print retires an old notice, which is then stale. */
static void test_stale_notice(void)
{
    reset_dir();
    leave_interrupted_job();
    deneb_print_record_tracker_t t;
    deneb_status_t status;
    tracker(&t);
    deneb_status_init(&status);
    deneb_print_record_tracker_poll(&t, &status, 1000, 1700001000);
    assert(t.notice);
    printing(&status, "next.gcode", "33333333-2222-4333-8aaa-bbbbbbbbbbbb", 100, 100);
    deneb_print_record_tracker_poll(&t, &status, 2000, 1700001001);
    assert(!t.notice && !exists(DENEB_PRINT_RECORD_INTERRUPTED));
    deneb_print_record_t r;
    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1 &&
           !strcmp(r.file, "next.gcode"));

    /* A different job replacing this one without an idle report is new. */
    printing(&status, "other.gcode", "44444444-2222-4333-8aaa-bbbbbbbbbbbb", 100, 50);
    deneb_print_record_tracker_poll(&t, &status, 3000, 1700001002);
    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1 &&
           !strcmp(r.file, "other.gcode") && r.started_at == 1700001002);
}

/* History refuses the entry. The notice keeps its file, even after a new
 * print retires it, until history accepts the entry once. */
static void test_history_failure(void)
{
    reset_dir();
    leave_interrupted_job();
    assert(!mkdir(DENEB_HISTORY_NAME, 0700)); /* Appends now fail. */
    deneb_print_record_tracker_t t;
    deneb_status_t status;
    deneb_print_record_t r;
    tracker(&t);
    deneb_status_init(&status);
    deneb_print_record_tracker_poll(&t, &status, 1000, 1700001000);
    assert(t.notice && t.history_pending && !exists(DENEB_PRINT_RECORD_ACTIVE));
    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_INTERRUPTED, &r) == 1 &&
           !r.history_saved);

    /* A new print retires the notice but not its file. */
    printing(&status, "next.gcode", "33333333-2222-4333-8aaa-bbbbbbbbbbbb", 100, 100);
    deneb_print_record_tracker_poll(&t, &status, 2000, 1700001001);
    assert(!t.notice && t.history_pending && exists(DENEB_PRINT_RECORD_INTERRUPTED));
    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1);

    /* Retries back off: none before 15 s, then 30 s after the next failure. */
    deneb_print_record_tracker_poll(&t, &status, 15999, 1700001015);
    assert(t.history_next_ms == 16000 && exists(DENEB_PRINT_RECORD_INTERRUPTED));
    deneb_print_record_tracker_poll(&t, &status, 16000, 1700001016);
    assert(t.history_next_ms == 46000 && t.history_pending);
    /* Without the card no attempt is made, so the delay does not grow. */
    remove_card(&t, true);
    deneb_print_record_tracker_poll(&t, &status, 46000, 1700001046);
    assert(t.history_retry_ms == 30000 && t.history_next_ms == 48000);
    remove_card(&t, false);

    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_INTERRUPTED, &r) == 1 &&
           !r.history_saved);

    assert(!rmdir(DENEB_HISTORY_NAME));
    deneb_print_record_tracker_poll(&t, &status, 47999, 1700001047);
    assert(t.history_pending && !count(DENEB_HISTORY_NAME, DENEB_PRINT_RECORD_STATE));
    deneb_print_record_tracker_poll(&t, &status, 48000, 1700001048);
    assert(!t.history_pending && !t.notice && !exists(DENEB_PRINT_RECORD_INTERRUPTED));
    assert(count(DENEB_HISTORY_NAME, "\"state\":\"interrupted\"") == 1);
    assert(count(DENEB_HISTORY_NAME, "boat \\\"v2\\\".gcode") == 1);
    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1 &&
           !strcmp(r.file, "next.gcode"));
}

static int appends;
static int append_result;

/* The entry is marked saved on the card before history sees it. */
static int claimed_append(void *ctx, const deneb_print_history_entry_t *entry)
{
    (void)ctx;
    deneb_print_record_t r;
    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_INTERRUPTED, &r) == 1);
    assert(r.history_saved && !strcmp(entry->state, DENEB_PRINT_RECORD_STATE));
    appends++;
    return append_result;
}

/* Crashes and uncertain appends never add the entry twice. */
static void test_history_never_replayed(void)
{
    reset_dir();
    leave_interrupted_job();
    int dir = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    deneb_print_record_t r;
    assert(dir >= 0);

    /* Published nothing: marked pending again and retried. */
    append_result = -1;
    assert(deneb_print_record_recover(dir, &r, claimed_append, NULL) == DENEB_PRINT_RECORD_NOTICE);
    assert(appends == 1 && !r.history_saved);
    assert(deneb_print_record_load(dir, DENEB_PRINT_RECORD_INTERRUPTED, &r) == 1 &&
           !r.history_saved);

    /* Published without confirmation: kept as saved. */
    append_result = DENEB_HISTORY_UNCERTAIN;
    assert(deneb_print_record_log_notice(dir, &r, claimed_append, NULL, NULL) ==
           DENEB_PRINT_RECORD_NOTICE);
    assert(appends == 2 && r.history_saved);
    assert(deneb_print_record_log_notice(dir, &r, claimed_append, NULL, NULL) ==
           DENEB_PRINT_RECORD_NOTICE);
    assert(appends == 2 && r.history_saved);

    /* A crash right after the mark looks the same: no second append. */
    deneb_print_record_tracker_t t;
    deneb_status_t idle;
    tracker(&t);
    deneb_status_init(&idle);
    deneb_print_record_tracker_poll(&t, &idle, 1000, 1700001000);
    assert(t.notice && !t.history_pending && !count(DENEB_HISTORY_NAME, DENEB_PRINT_RECORD_STATE));
    assert(!close(dir));
}

/* The append published nothing and the card refused to mark it pending
 * again. The caller's memory still gets the entry retried. */
static int refused_append(void *ctx, const deneb_print_history_entry_t *entry)
{
    (void)ctx;
    (void)entry;
    appends++;
    /* A directory in the staging slot makes the next record write fail. */
    assert(!mkdir("." DENEB_PRINT_RECORD_INTERRUPTED ".tmp", 0700));
    return -1;
}

static void test_failed_revert_retried(void)
{
    reset_dir();
    leave_interrupted_job();
    int dir = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    deneb_print_record_t first, r;
    assert(dir >= 0);
    appends = 0;
    assert(deneb_print_record_recover(dir, &first, refused_append, NULL) ==
           DENEB_PRINT_RECORD_NOTICE);
    assert(appends == 1 && !first.history_saved);
    assert(!rmdir("." DENEB_PRINT_RECORD_INTERRUPTED ".tmp"));
    /* The card says saved. */
    assert(deneb_print_record_load(dir, DENEB_PRINT_RECORD_INTERRUPTED, &r) == 1 &&
           r.history_saved);

    append_result = 0;
    assert(deneb_print_record_log_notice(dir, &r, claimed_append, NULL, &first) ==
           DENEB_PRINT_RECORD_NOTICE);
    assert(appends == 2 && r.history_saved);
    /* Once saved, memory no longer overrides the card. */
    assert(deneb_print_record_log_notice(dir, &r, claimed_append, NULL, &r) ==
           DENEB_PRINT_RECORD_NOTICE);
    assert(appends == 2);
    /* Another notice's memory never forces an append. */
    deneb_print_record_t other = first;
    snprintf(other.uuid, sizeof(other.uuid), "%s", "other");
    assert(!deneb_print_record_save(dir, DENEB_PRINT_RECORD_INTERRUPTED, &r));
    assert(deneb_print_record_log_notice(dir, &r, claimed_append, NULL, &other) ==
           DENEB_PRINT_RECORD_NOTICE);
    assert(appends == 2);
    assert(!close(dir));
}

/* A second interruption gives the older notice one more chance at history
 * before replacing it. */
static void test_older_notice_logged_first(void)
{
    reset_dir();
    leave_interrupted_job();
    assert(!mkdir(DENEB_HISTORY_NAME, 0700));
    deneb_print_record_tracker_t t;
    deneb_status_t status;
    tracker(&t);
    deneb_status_init(&status);
    deneb_print_record_tracker_poll(&t, &status, 1000, 1700001000);
    assert(t.notice && t.history_pending);
    printing(&status, "next.gcode", "33333333-2222-4333-8aaa-bbbbbbbbbbbb", 100, 50);
    deneb_print_record_tracker_poll(&t, &status, 2000, 1700001001);
    assert(exists(DENEB_PRINT_RECORD_ACTIVE) && exists(DENEB_PRINT_RECORD_INTERRUPTED));

    /* Power is lost again. History works after the restart. */
    assert(!rmdir(DENEB_HISTORY_NAME));
    deneb_status_init(&status);
    tracker(&t);
    deneb_print_record_tracker_poll(&t, &status, 1000, 1700002000);
    assert(t.notice && !t.history_pending && !strcmp(t.interrupted.file, "next.gcode"));
    assert(count(DENEB_HISTORY_NAME, "\"state\":\"interrupted\"") == 2);
    assert(count(DENEB_HISTORY_NAME, "boat \\\"v2\\\".gcode") == 1);
    assert(count(DENEB_HISTORY_NAME, "next.gcode") == 1);
}

/* The service knows a job by its path. The notice and the history show the
 * file name, also for a record that an older version left on the card. */
static void test_interrupted_name(void)
{
    reset_dir();
    deneb_print_record_tracker_t t;
    deneb_status_t status;
    tracker(&t);
    printing(&status, "/home/3D/deneb-uploads/part.gcode",
             "11111111-2222-4333-8aaa-bbbbbbbbbbbb", 1000, 400);
    deneb_print_record_tracker_poll(&t, &status, 1000, 1700000000);
    assert(count(DENEB_PRINT_RECORD_ACTIVE, "/home/3D/deneb-uploads/part.gcode") == 1);

    deneb_status_init(&status);
    tracker(&t);
    deneb_print_record_tracker_poll(&t, &status, 1000, 1700001000);
    assert(t.notice && !strcmp(t.interrupted.file, "part.gcode"));
    assert(count(DENEB_HISTORY_NAME, "\"name\":\"part.gcode\"") == 1);
    assert(!count(DENEB_HISTORY_NAME, "deneb-uploads"));
}

/* Manual heating has no file and is not a print. */
static void test_manual_heat_not_recorded(void)
{
    reset_dir();
    deneb_print_record_tracker_t t;
    deneb_status_t status;
    tracker(&t);
    deneb_status_init(&status);
    status.state = DENEB_PRINT_STATE_MANUAL_HEATING;
    status.bed_t_set = 50.0f;
    deneb_print_record_tracker_poll(&t, &status, 1000, 1700000000);
    assert(!t.tracking && !exists(DENEB_PRINT_RECORD_ACTIVE));
}

/* Recovery and dismissal only touch files. No command, motion or heat. */
static void test_service_sends_nothing(bool reviewed)
{
    reset_dir();
    leave_interrupted_job();
    deneb_print_service_t svc;
    deneb_print_service_init(&svc);
    /* A live service without its card cannot confirm a dismissal. */
    remove_card(&svc.record, true);
    deneb_print_service_poll_record(&svc, 1000, 1700001000);
    char frame[1536], retained[128] = "";
    deneb_backend_status_state_t screen = {0};
    assert(deneb_status_serialize_frame(&svc.status, frame, sizeof(frame)) > 0);
    assert(!strstr(frame, "printInterrupted"));
    assert(deneb_status_state_apply_json(&screen, NULL, frame + 6, retained,
                                         sizeof(retained), NULL, 0) == 0);
    assert(screen.connected && !screen.print_interrupted_known);

    remove_card(&svc.record, false);
    long long polled_ms = svc.record.next_try_ms;
    deneb_print_service_poll_record(&svc, polled_ms, 1700001015);
    assert(svc.status.print_interrupted);
    int size = deneb_status_serialize_frame(&svc.status, frame, sizeof(frame));
    assert(size > 0);
    assert(strstr(frame, "\"printInterrupted\":true,"));
    assert(deneb_status_state_apply_json(&screen, NULL, frame + 6, retained,
                                         sizeof(retained), NULL, 0) == 0);
    assert(screen.print_interrupted_known && screen.print_interrupted);
    assert(polled_ms > 0 && screen.notice_sample_ms == (uint64_t)polled_ms);

    /* One byte short for the optional time still carries the notice. */
    assert(deneb_status_serialize_frame(&svc.status, frame, (size_t)size) > 0);
    assert(!strstr(frame, "noticeSampleMs"));
    assert(deneb_status_state_apply_json(&screen, NULL, frame + 6, retained,
                                         sizeof(retained), NULL, 0) == 0);
    assert(screen.print_interrupted && !screen.notice_sample_ms);

    char reply[256];
    /* Even with an unverified controller, only the dismissal is accepted. */
    svc.status.state = DENEB_PRINT_STATE_ERROR;
    svc.status.error = deneb_error_make(DENEB_ERROR_FIRMWARE_UNVERIFIED, "unverified");
    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"G28\"]", reply, sizeof(reply)) != 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "DISMISS_NOTICE<{\"x\":1}", reply,
                                           sizeof(reply)) != 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "DISMISS_NOTICE<{\"review\":\"\"}", reply,
                                           sizeof(reply)) != 0);
    char id[65];
    deneb_print_record_review(&svc.record.interrupted, id);
    snprintf(frame, sizeof(frame), "DISMISS_NOTICE<{\"review\":\"%s\"}", id);
    /* An action already in flight must not clear a replacement, even
     * with the same file and job UUID. History retries are immaterial. */
    svc.record.interrupted.updated_at++;
    assert(deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)) != 0);
    assert(strstr(reply, "stale") && svc.status.print_interrupted && svc.record.notice);
    svc.record.interrupted.updated_at--;
    svc.record.interrupted.history_saved = !svc.record.interrupted.history_saved;
    const char *dismiss = reviewed ? frame : "DISMISS_NOTICE<{}";
    assert(deneb_printsvc_ipc_handle_frame(&svc, dismiss, reply, sizeof(reply)) == 0);
    assert(strstr(reply, "ok") && !svc.status.print_interrupted);
    assert(!svc.status.notice_sample_ms);
    assert(deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)) != 0);
    deneb_print_service_poll_record(&svc, 17000, 1700001016);
    assert(!exists(DENEB_PRINT_RECORD_INTERRUPTED));
    assert(deneb_printsvc_ipc_handle_frame(&svc, "DISMISS_NOTICE<{}", reply, sizeof(reply)) != 0);
    assert(deneb_status_serialize_frame(&svc.status, frame, sizeof(frame)) > 0);
    assert(strstr(frame, "\"printInterrupted\":false,"));
    assert(deneb_status_state_apply_json(&screen, NULL, frame + 6, retained,
                                         sizeof(retained), NULL, 0) == 0);
    assert(screen.print_interrupted_known && !screen.print_interrupted);

    assert(svc.flow.sent_count == 0 && svc.status.flow_sent == 0);
    assert(!svc.job_active && !svc.gcode_queue_active && !svc.gcode_queue_count);
    assert(!svc.heater_wait.active && !svc.abort_cleanup_pending && !svc.finish_cleanup_pending);
    assert(svc.status.bed_t_set == 0.0f && svc.status.head_t_set == 0.0f);
    assert(svc.serial.fd < 0 && !svc.serial_ready);
    deneb_print_service_close(&svc);
}

int main(void)
{
    char dir[] = "./print-record-XXXXXX";
    assert(mkdtemp(dir) && chdir(dir) == 0);
    test_lifecycle();
    test_interrupted_notice();
    test_interrupted_name();
    test_partial_and_corrupt_records();
    test_stale_notice();
    test_history_failure();
    test_history_never_replayed();
    test_failed_revert_retried();
    test_older_notice_logged_first();
    test_manual_heat_not_recorded();
    test_service_sends_nothing(false);
    test_service_sends_nothing(true);
    reset_dir();
    assert(chdir("..") == 0 && rmdir(dir) == 0);
    puts("print record tests passed");
    return 0;
}
