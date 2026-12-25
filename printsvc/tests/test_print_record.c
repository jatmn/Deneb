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
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool card_missing;

/* A card that takes its time: while it is slow, a confirmation waits, and the
 * test knows that one does. */
static pthread_mutex_t card_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t card_answers = PTHREAD_COND_INITIALIZER;
static atomic_bool slow_card;
static atomic_int confirming, confirmed;
static atomic_bool fail_next;
int __real_fsync(int fd);
int __wrap_fsync(int fd)
{
    /* One pass at a time, or an older record could replace a newer one. */
    assert(atomic_fetch_add(&confirming, 1) == 0);
    assert(!pthread_mutex_lock(&card_lock));
    while (atomic_load(&slow_card))
        assert(!pthread_cond_wait(&card_answers, &card_lock));
    assert(!pthread_mutex_unlock(&card_lock));
    int rc = __real_fsync(fd);
    atomic_fetch_add(&confirmed, 1);
    if (atomic_exchange(&fail_next, false)) {
        errno = EIO;
        rc = -1;
    }
    atomic_fetch_sub(&confirming, 1);
    return rc;
}

static bool no_threads;
int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*fn)(void *), void *arg)
{
    return no_threads ? EAGAIN : __real_pthread_create(thread, attr, fn, arg);
}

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

/* Polls at one point in time until the card work is done. */
static void settle(deneb_print_record_tracker_t *t, const deneb_status_t *status,
                   long long now_ms, long long wall_s)
{
    do {
        deneb_print_record_tracker_poll(t, status, now_ms, wall_s);
        usleep(200);
    } while (t->pass);
}

static void settle_service(deneb_print_service_t *svc, long long now_ms, long long wall_s)
{
    do {
        deneb_print_service_poll_record(svc, now_ms, wall_s);
        usleep(200);
    } while (svc->record.pass);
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
        settle(&t, &status, 1000, 1700000000);
        assert(t.moved && !t.notice && !exists(DENEB_PRINT_RECORD_ACTIVE));

        printing(&status, "cube.gcode", "11111111-2222-4333-8aaa-bbbbbbbbbbbb", 1000, 1000);
        settle(&t, &status, 2000, 1700000001);
        deneb_print_record_t r;
        assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1);
        assert(!strcmp(r.file, "cube.gcode") && r.progress_tenths == 0 &&
               r.started_at == 1700000001 && !strcmp(r.source, "USB"));

        /* Small steps are not written. Five percent is. */
        status.time_left = 990;
        settle(&t, &status, 3000, 1700000002);
        assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1 &&
               r.progress_tenths == 0);
        status.time_left = 900;
        settle(&t, &status, 4000, 1700000003);
        assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1 &&
               r.progress_tenths == 100 && r.elapsed == 100 && r.time_total == 1000 &&
               r.updated_at == 1700000003);
        /* A slow job is still saved after the interval. */
        status.time_left = 899;
        settle(&t, &status, 4000 + DENEB_PRINT_RECORD_SAVE_MS, 1700000400);
        assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1 &&
               r.progress_tenths == 101);

        status.state = endings[i];
        if (endings[i] != DENEB_PRINT_STATE_ERROR)
            strcpy(status.file, DENEB_PRINT_NONE_VALUE);
        settle(&t, &status, 6000 + DENEB_PRINT_RECORD_SAVE_MS, 1700000500);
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
    settle(&t, &status, 1000, 1700000100);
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
    settle(&t, &idle, 1000, 1700001000);
    assert(t.notice && !t.history_pending && !exists(DENEB_PRINT_RECORD_ACTIVE));
    assert(!strcmp(t.interrupted.file, "boat \"v2\".gcode") &&
           t.interrupted.progress_tenths == 600 && t.interrupted.history_saved);
    assert(count(DENEB_HISTORY_NAME, "\"state\":\"interrupted\"") == 1);
    assert(count(DENEB_HISTORY_NAME, "boat \\\"v2\\\".gcode") == 1);

    /* A second restart before dismissal keeps the notice and the single entry. */
    tracker(&t);
    settle(&t, &idle, 1000, 1700002000);
    assert(t.notice && count(DENEB_HISTORY_NAME, "\"state\":\"interrupted\"") == 1);
    deneb_print_record_t shown;
    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_INTERRUPTED, &shown) == 1);
#ifdef DENEB_IMAGE_STORAGE
    /* Readers in other processes use their own card lease. */
    assert(deneb_print_record_read_notice(&shown) == 1 && shown.progress_tenths == 600);
#endif

    /* Dismissal removes the notice once. Nothing else changes. */
    assert(deneb_print_record_tracker_dismiss(&t) == 0 && !t.notice);
    settle(&t, &idle, 1100, 1700002001);
    assert(!exists(DENEB_PRINT_RECORD_INTERRUPTED) && !t.notice);
    assert(deneb_print_record_tracker_dismiss(&t) == -1);
    tracker(&t);
    settle(&t, &idle, 1000, 1700003000);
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
    settle(&t, &idle, 1000, 1700000000);
    assert(t.moved && !t.notice && !exists("." DENEB_PRINT_RECORD_ACTIVE ".tmp"));
    assert(!count(DENEB_HISTORY_NAME, DENEB_PRINT_RECORD_STATE));

    /* A staging file beside a committed record changes nothing. */
    reset_dir();
    leave_interrupted_job();
    put("." DENEB_PRINT_RECORD_ACTIVE ".tmp", "garbage");
    tracker(&t);
    settle(&t, &idle, 1000, 1700000000);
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
        settle(&t, &idle, 1000, 1700000000);
        assert(t.moved && !t.notice && !exists(DENEB_PRINT_RECORD_ACTIVE));
        assert(!count(DENEB_HISTORY_NAME, DENEB_PRINT_RECORD_STATE));
        /* An unreadable notice is discarded the same way. */
        put(DENEB_PRINT_RECORD_INTERRUPTED, corrupt[i]);
        tracker(&t);
        settle(&t, &idle, 1000, 1700000000);
        assert(!t.notice && !exists(DENEB_PRINT_RECORD_INTERRUPTED));
    }

    /* The valid form, written by hand, is accepted. */
    reset_dir();
    put(DENEB_PRINT_RECORD_ACTIVE,
        "deneb-print-record 1\nuuid=u\nfile=a.gcode\nsource=USB\nstarted_at=0\n"
        "updated_at=0\nprogress_tenths=1000\nelapsed=0\ntime_total=0\nhistory=saved\nend=1\n");
    tracker(&t);
    settle(&t, &idle, 1000, 1700000000);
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
    settle(&t, &status, 1000, 1700001000);
    assert(t.notice);
    printing(&status, "next.gcode", "33333333-2222-4333-8aaa-bbbbbbbbbbbb", 100, 100);
    settle(&t, &status, 2000, 1700001001);
    assert(!t.notice && !exists(DENEB_PRINT_RECORD_INTERRUPTED));
    deneb_print_record_t r;
    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1 &&
           !strcmp(r.file, "next.gcode"));

    /* A different job replacing this one without an idle report is new. */
    printing(&status, "other.gcode", "44444444-2222-4333-8aaa-bbbbbbbbbbbb", 100, 50);
    settle(&t, &status, 3000, 1700001002);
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
    settle(&t, &status, 1000, 1700001000);
    assert(t.notice && t.history_pending && !exists(DENEB_PRINT_RECORD_ACTIVE));
    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_INTERRUPTED, &r) == 1 &&
           !r.history_saved);

    /* A new print retires the notice but not its file. */
    printing(&status, "next.gcode", "33333333-2222-4333-8aaa-bbbbbbbbbbbb", 100, 100);
    settle(&t, &status, 2000, 1700001001);
    assert(!t.notice && t.history_pending && exists(DENEB_PRINT_RECORD_INTERRUPTED));
    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1);

    /* Retries back off: none before 15 s, then 30 s after the next failure. */
    settle(&t, &status, 15999, 1700001015);
    assert(t.history_next_ms == 16000 && exists(DENEB_PRINT_RECORD_INTERRUPTED));
    settle(&t, &status, 16000, 1700001016);
    assert(t.history_next_ms == 46000 && t.history_pending);
    /* Without the card no attempt is made, so the delay does not grow. */
    remove_card(&t, true);
    settle(&t, &status, 46000, 1700001046);
    assert(t.history_retry_ms == 30000 && t.history_next_ms == 48000);
    remove_card(&t, false);

    assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_INTERRUPTED, &r) == 1 &&
           !r.history_saved);

    assert(!rmdir(DENEB_HISTORY_NAME));
    settle(&t, &status, 47999, 1700001047);
    assert(t.history_pending && !count(DENEB_HISTORY_NAME, DENEB_PRINT_RECORD_STATE));
    settle(&t, &status, 48000, 1700001048);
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
    settle(&t, &idle, 1000, 1700001000);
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
    settle(&t, &status, 1000, 1700001000);
    assert(t.notice && t.history_pending);
    printing(&status, "next.gcode", "33333333-2222-4333-8aaa-bbbbbbbbbbbb", 100, 50);
    settle(&t, &status, 2000, 1700001001);
    assert(exists(DENEB_PRINT_RECORD_ACTIVE) && exists(DENEB_PRINT_RECORD_INTERRUPTED));

    /* Power is lost again. History works after the restart. */
    assert(!rmdir(DENEB_HISTORY_NAME));
    deneb_status_init(&status);
    tracker(&t);
    settle(&t, &status, 1000, 1700002000);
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
    settle(&t, &status, 1000, 1700000000);
    assert(count(DENEB_PRINT_RECORD_ACTIVE, "/home/3D/deneb-uploads/part.gcode") == 1);

    deneb_status_init(&status);
    tracker(&t);
    settle(&t, &status, 1000, 1700001000);
    assert(t.notice && !strcmp(t.interrupted.file, "part.gcode"));
    assert(count(DENEB_HISTORY_NAME, "\"name\":\"part.gcode\"") == 1);
    assert(!count(DENEB_HISTORY_NAME, "deneb-uploads"));
}

static void wait_for_card(void)
{
    while (!atomic_load(&confirming))
        usleep(200);
}

static void end_slow_card(void)
{
    assert(!pthread_mutex_lock(&card_lock));
    atomic_store(&slow_card, false);
    assert(!pthread_cond_broadcast(&card_answers));
    assert(!pthread_mutex_unlock(&card_lock));
}

/* The end of the service waits in short sleeps. While the card has not
 * answered, let that time pass at once, and count it. */
static long card_answers_ms, waited_ms;
int __real_nanosleep(const struct timespec *, struct timespec *);
int __wrap_nanosleep(const struct timespec *wait, struct timespec *left)
{
    if (!card_answers_ms)
        return __real_nanosleep(wait, left);
    waited_ms += wait->tv_nsec / 1000000;
    if (waited_ms >= card_answers_ms) {
        card_answers_ms = 0;
        end_slow_card();
    }
    return 0;
}

/* While the card confirms a record, the print goes on. What happens in the
 * meantime is not lost, and the older result does not cover it. */
static void test_slow_card(void)
{
    static const char *const uuid = "11111111-2222-4333-8aaa-bbbbbbbbbbbb";
    deneb_print_record_tracker_t t;
    deneb_status_t status;
    deneb_print_record_t r;

    /* The job goes on, ends, or makes place for another one. */
    for (int event = 0; event < 3; ++event) {
        reset_dir();
        tracker(&t);
        deneb_status_init(&status);
        settle(&t, &status, 1000, 1700000000);
        atomic_store(&slow_card, true);
        printing(&status, "cube.gcode", uuid, 1000, 1000);
        deneb_print_record_tracker_poll(&t, &status, 2000, 1700000001);
        assert(t.tracking && t.pass);
        wait_for_card();
        for (int i = 0; i < 20; ++i) {
            status.time_left -= 10;
            deneb_print_record_tracker_poll(&t, &status, 3000 + i, 1700000002);
            assert(t.tracking && t.pass && t.job.progress_tenths == 10 * (i + 1));
        }
        if (event == 1)
            deneb_status_init(&status);
        else if (event == 2)
            printing(&status, "next.gcode", "33333333-2222-4333-8aaa-bbbbbbbbbbbb", 1000, 990);
        deneb_print_record_tracker_poll(&t, &status, 4000, 1700000003);
        assert(t.tracking == (event != 1) && t.pass && !exists(DENEB_PRINT_RECORD_ACTIVE));
        end_slow_card();
        settle(&t, &status, 5000, 1700000004);
        assert(!t.dirty && !t.clear_pending);
        if (event == 1) {
            assert(!exists(DENEB_PRINT_RECORD_ACTIVE));
            continue;
        }
        assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1);
        assert(!strcmp(r.file, event ? "next.gcode" : "cube.gcode") &&
               r.progress_tenths == (event ? 10 : 200) && t.saved_tenths == r.progress_tenths);
    }

    /* A new print can begin, and the operator can dismiss the notice, before
     * the card has answered. Neither brings the notice back. */
    for (int event = 0; event < 2; ++event) {
        reset_dir();
        leave_interrupted_job();
        tracker(&t);
        deneb_status_init(&status);
        if (event)
            assert(!mkdir(DENEB_HISTORY_NAME, 0700)); /* a retry follows */
        else
            atomic_store(&slow_card, true);
        if (event) {
            settle(&t, &status, 1000, 1700001000);
            assert(t.notice && t.history_pending && !rmdir(DENEB_HISTORY_NAME));
            atomic_store(&slow_card, true);
            deneb_print_record_tracker_poll(&t, &status, 17000, 1700001016);
        } else {
            deneb_print_record_tracker_poll(&t, &status, 1000, 1700001000);
        }
        assert(t.pass);
        wait_for_card();
        assert(t.notice == (event == 1) && t.moved == (event == 1));
        if (event)
            assert(deneb_print_record_tracker_dismiss(&t) == 0);
        else
            printing(&status, "next.gcode", uuid, 1000, 1000);
        deneb_print_record_tracker_poll(&t, &status, 17500, 1700001017);
        assert(t.pass && !t.notice);
        end_slow_card();
        settle(&t, &status, 18000, 1700001018);
        assert(!t.notice && !t.history_pending && !t.dismiss_pending);
        assert(!exists(DENEB_PRINT_RECORD_INTERRUPTED));
        assert(exists(DENEB_PRINT_RECORD_ACTIVE) == !event);
        assert(count(DENEB_HISTORY_NAME, "\"state\":\"interrupted\"") == 1);
    }
}

/* A print that ends before the card has answered has still retired the notice
 * of the one before it, also while history refuses the entry, and also when it
 * began after the card had been asked. */
static void test_slow_recovery(void)
{
    static const char *const uuid = "33333333-2222-4333-8aaa-bbbbbbbbbbbb";
    for (int variant = 0; variant < 4; ++variant) {
        const int refused = variant & 1, asked_first = variant & 2;
        deneb_print_record_tracker_t t;
        deneb_status_t status;
        reset_dir();
        leave_interrupted_job();
        if (refused)
            assert(!mkdir(DENEB_HISTORY_NAME, 0700));
        tracker(&t);
        atomic_store(&slow_card, true);
        if (asked_first) {
            deneb_status_init(&status);
            deneb_print_record_tracker_poll(&t, &status, 500, 1700000999);
            wait_for_card();
        }
        printing(&status, "next.gcode", uuid, 1000, 1000);
        deneb_print_record_tracker_poll(&t, &status, 1000, 1700001000);
        wait_for_card();
        deneb_status_init(&status);
        deneb_print_record_tracker_poll(&t, &status, 2000, 1700001001);
        assert(t.pass && !t.moved && !t.tracking);
        end_slow_card();
        do {
            deneb_print_record_tracker_poll(&t, &status, 3000, 1700001002);
            assert(!t.notice);
            usleep(200);
        } while (t.pass);
        assert(t.moved && !exists(DENEB_PRINT_RECORD_ACTIVE));
        assert(t.history_pending == refused && exists(DENEB_PRINT_RECORD_INTERRUPTED) == refused);
        if (refused) {
            assert(!rmdir(DENEB_HISTORY_NAME));
            settle(&t, &status, t.history_next_ms, 1700001020);
        }
        assert(!t.notice && !t.history_pending && !t.dismiss_pending);
        assert(!exists(DENEB_PRINT_RECORD_INTERRUPTED));
        assert(count(DENEB_HISTORY_NAME, "\"state\":\"interrupted\"") == 1);
    }
}

/* The first print can start before the card was looked at. With no notice there,
 * only its record asks for a confirmation, once for the file and once for the
 * folder. */
static void test_first_save(void)
{
    deneb_print_record_tracker_t t;
    deneb_status_t status;
    reset_dir();
    tracker(&t);
    atomic_store(&confirmed, 0);
    printing(&status, "cube.gcode", "11111111-2222-4333-8aaa-bbbbbbbbbbbb", 1000, 1000);
    settle(&t, &status, 1000, 1700000000);
    assert(atomic_load(&confirmed) == 2 && !t.dirty && !t.dismiss_pending);
    assert(exists(DENEB_PRINT_RECORD_ACTIVE));
}

/* The card refuses a record while something newer already waits. That has not
 * failed yet, so it does not wait for the next try of the record. */
static void test_failure_before_change(void)
{
    static const char *const uuid = "11111111-2222-4333-8aaa-bbbbbbbbbbbb";
    enum { END, CLOSE, NEXT_JOB, REMOVAL, EVENTS };
    for (int event = 0; event < EVENTS; ++event) {
        deneb_print_record_tracker_t t;
        deneb_status_t status;
        deneb_print_record_t r;
        reset_dir();
        tracker(&t);
        printing(&status, "cube.gcode", uuid, 1000, 1000);
        settle(&t, &status, 1000, 1700000000);
        assert(exists(DENEB_PRINT_RECORD_ACTIVE));
        if (event == REMOVAL) {
            /* The removal has failed. The end of the service is its last try. */
            deneb_status_init(&status);
            remove_card(&t, true);
            settle(&t, &status, 2000, 1700000001);
            remove_card(&t, false);
            assert(t.clear_pending && t.next_try_ms == 17000);
            deneb_print_record_tracker_close(&t, &status, 2100, 1700000001);
            assert(!t.clear_pending && !exists(DENEB_PRINT_RECORD_ACTIVE));
            continue;
        }
        status.time_left = 900;
        atomic_store(&slow_card, true);
        deneb_print_record_tracker_poll(&t, &status, 17000, 1700000016);
        assert(t.pass);
        wait_for_card();
        if (event == NEXT_JOB)
            printing(&status, "next.gcode", "33333333-2222-4333-8aaa-bbbbbbbbbbbb", 1000, 1000);
        else
            deneb_status_init(&status);
        deneb_print_record_tracker_poll(&t, &status, 17100, 1700000016);
        assert(t.pass);
        atomic_store(&fail_next, true);
        end_slow_card();
        if (event == CLOSE)
            deneb_print_record_tracker_close(&t, &status, 17200, 1700000016);
        else
            settle(&t, &status, 17200, 1700000016);
        assert(!atomic_load(&fail_next));
        assert(!t.pass && !t.dirty && !t.clear_pending);
        assert(exists(DENEB_PRINT_RECORD_ACTIVE) == (event == NEXT_JOB));
        if (event == NEXT_JOB)
            assert(deneb_print_record_load(AT_FDCWD, DENEB_PRINT_RECORD_ACTIVE, &r) == 1 &&
                   !strcmp(r.file, "next.gcode"));
    }
}

/* Without a thread the record waits, and nothing else does. */
static void test_no_thread(void)
{
    deneb_print_record_tracker_t t;
    deneb_status_t status;
    reset_dir();
    tracker(&t);
    printing(&status, "cube.gcode", "11111111-2222-4333-8aaa-bbbbbbbbbbbb", 1000, 1000);
    no_threads = true;
    settle(&t, &status, 1000, 1700000000);
    no_threads = false;
    assert(t.dirty && t.next_try_ms == 3000);
    settle(&t, &status, 2999, 1700000001);
    assert(!exists(DENEB_PRINT_RECORD_ACTIVE));
    settle(&t, &status, 3000, 1700000002);
    assert(!t.dirty && exists(DENEB_PRINT_RECORD_ACTIVE));
}

/* The service ends right after a job, while the card still confirms its last
 * record. The next start must not report an interrupted print, also when the
 * card takes 1.5 s for each of the two confirmations, and when the job ends
 * after the last poll. A job that still runs keeps its record. */
static void test_close(void)
{
    deneb_print_record_tracker_t t;
    deneb_status_t status;
    enum { ANSWERED, LATE, UNSEEN, RUNNING, STUCK };
    for (int card = ANSWERED; card <= STUCK; ++card) {
        reset_dir();
        tracker(&t);
        deneb_status_init(&status);
        settle(&t, &status, 1000, 1700000000);
        atomic_store(&slow_card, true);
        printing(&status, "cube.gcode", "11111111-2222-4333-8aaa-bbbbbbbbbbbb", 1000, 1000);
        deneb_print_record_tracker_poll(&t, &status, 2000, 1700000001);
        wait_for_card();
        if (card != RUNNING)
            deneb_status_init(&status);
        if (card != RUNNING && card != UNSEEN) {
            deneb_print_record_tracker_poll(&t, &status, 3000, 1700000002);
            assert(t.clear_pending && t.pass);
        }
        if (card == ANSWERED)
            end_slow_card();
        else
            card_answers_ms = card == STUCK ? 1000000 : 3000;
        waited_ms = 0;
        deneb_print_record_tracker_close(&t, &status, 3000, 1700000002);
        assert(!t.pass);
        assert(card == STUCK || !t.clear_pending);
        assert(card == STUCK || exists(DENEB_PRINT_RECORD_ACTIVE) == (card == RUNNING));
        /* A card that never answers holds up the end for a limited time. */
        assert(card != STUCK || (waited_ms > 3000 && waited_ms < 5000));
    }
    card_answers_ms = 0;
    end_slow_card();
    while (atomic_load(&confirming) || !exists(DENEB_PRINT_RECORD_ACTIVE))
        usleep(200);
    usleep(20000);

    /* The end of the service includes this. */
    deneb_print_service_t svc;
    reset_dir();
    deneb_print_service_init(&svc);
    svc.record.dir = ".";
    printing(&svc.status, "cube.gcode", "11111111-2222-4333-8aaa-bbbbbbbbbbbb", 1000, 1000);
    settle_service(&svc, 1000, 1700000000);
    assert(exists(DENEB_PRINT_RECORD_ACTIVE));
    deneb_status_init(&svc.status);
    deneb_print_service_close(&svc);
    assert(!exists(DENEB_PRINT_RECORD_ACTIVE));

    /* Without a job, nothing is touched. */
    reset_dir();
    put(DENEB_PRINT_RECORD_ACTIVE, "kept");
    tracker(&t);
    deneb_status_init(&status);
    deneb_print_record_tracker_close(&t, &status, 1000, 1700000000);
    assert(!t.pass && exists(DENEB_PRINT_RECORD_ACTIVE));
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
    settle(&t, &status, 1000, 1700000000);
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
    settle_service(&svc, 1000, 1700001000);
    char frame[1536], retained[128] = "";
    deneb_backend_status_state_t screen = {0};
    assert(deneb_status_serialize_frame(&svc.status, frame, sizeof(frame)) > 0);
    assert(!strstr(frame, "printInterrupted"));
    assert(deneb_status_state_apply_json(&screen, NULL, frame + 6, retained,
                                         sizeof(retained), NULL, 0) == 0);
    assert(screen.connected && !screen.print_interrupted_known);

    remove_card(&svc.record, false);
    long long polled_ms = svc.record.next_try_ms;
    settle_service(&svc, polled_ms, 1700001015);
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
    settle_service(&svc, 17000, 1700001016);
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
    test_slow_card();
    test_slow_recovery();
    test_first_save();
    test_failure_before_change();
    test_no_thread();
    test_close();
    test_manual_heat_not_recorded();
    test_service_sends_nothing(false);
    test_service_sends_nothing(true);
    reset_dir();
    assert(chdir("..") == 0 && rmdir(dir) == 0);
    puts("print record tests passed");
    return 0;
}
