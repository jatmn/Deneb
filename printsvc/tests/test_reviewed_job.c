/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "admin_settings.h"
#include "command_format.h"
#include "ipc_zmq.h"
#include "job_control.h"
#include "job_lifecycle.h"
#include "job_streamer.h"
#include "plate.h"
#include <inttypes.h>
#include "pending_job.h"
#include "print_job_review.h"
#include "print_state_rules.h"
#include "record_file.h"
#include "status_state.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Hold only the submitting thread's short admission deadline. The real
 * worker still reads and parses the job, and CTest bounds the fixture. */
static _Thread_local int hold_deadline, fail_start, fail_digest_read, fail_digest_write;
int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*fn)(void *), void *arg)
{
    if (fail_start)
        return EAGAIN;
    return __real_pthread_create(thread, attr, fn, arg);
}

int __real_clock_gettime(clockid_t clock, struct timespec *now);
int __wrap_clock_gettime(clockid_t clock, struct timespec *now)
{
    if (hold_deadline && clock == CLOCK_MONOTONIC) {
        *now = (struct timespec){.tv_sec = 1};
        return 0;
    }
    return __real_clock_gettime(clock, now);
}

/* Hold a real preflight read until the service has processed Stop. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t retiring = PTHREAD_MUTEX_INITIALIZER;

static void wait_for_retirement(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&retiring);
    pthread_mutex_unlock(&retiring);
}

static int block_read, entered, stalled[2], change_review;
static int lease_error;
int __real_deneb_gcode_stream_lease(int fd);
int __wrap_deneb_gcode_stream_lease(int fd)
{
    if (!lease_error)
        return __real_deneb_gcode_stream_lease(fd);
    errno = lease_error;
    return -1;
}

/* Keep the active name private to this fixture. Exercise the real rename. */
static const char active[] = "active.rgb565";
int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to)
{
    return __real_rename(from, !strcmp(to, DENEB_ACTIVE_THUMB_PATH) ? active : to);
}

void __wrap_deneb_print_job_file_clear_active_thumbnail(void)
{
    unlink(active);
}

/* Only stand in for the ZIP decoder. Admission still parses real G-code. */
static char staged[256];
static int extracts, block_decode, no_thumbnail;
int __real_deneb_print_job_file_extract_ufp_thumbnail_fd(int, int);
int __wrap_deneb_print_job_file_extract_ufp_thumbnail_fd(int source, int output)
{
    struct stat job, input;
    assert(!stat("sample.ufp", &job) && !fstat(source, &input));
    assert(job.st_dev == input.st_dev && job.st_ino == input.st_ino);
    char target[48];
    snprintf(target, sizeof(target), "/proc/self/fd/%d", output);
    ssize_t n = readlink(target, staged, sizeof(staged));
    assert(n > 0 && (size_t)n < sizeof(staged));
    staged[n] = 0;
    assert(strcmp(staged, DENEB_ACTIVE_THUMB_PATH));
    if (no_thumbnail)
        return __real_deneb_print_job_file_extract_ufp_thumbnail_fd(source, output);
    assert(write(output, "pixels", 6) == 6);
    pthread_mutex_lock(&lock);
    ++extracts;
    pthread_cond_signal(&gate);
    int block = block_decode;
    pthread_mutex_unlock(&lock);
    if (block) {
        char byte;
        read(stalled[0], &byte, 1);
        assert(0 && "Stop should cancel the blocked thumbnail");
    }
    return 0;
}

ssize_t __real_pwrite(int fd, const void *buf, size_t n, off_t pos);
ssize_t __wrap_pwrite(int fd, const void *buf, size_t n, off_t pos)
{
    if (fail_digest_write && n == 32) {
        fail_digest_write = 0;
        errno = EIO;
        return -1;
    }
    return __real_pwrite(fd, buf, n, pos);
}

ssize_t __real_pread(int fd, void *buf, size_t n, off_t pos);
ssize_t __wrap_pread(int fd, void *buf, size_t n, off_t pos)
{
    pthread_mutex_lock(&lock);
    if (fail_digest_read && n == 32 && --fail_digest_read == 0) {
        pthread_mutex_unlock(&lock);
        errno = EIO;
        return -1;
    }
    if (block_read && n != 4096) {
        block_read = 0;
        entered = 1;
        pthread_cond_signal(&gate);
        pthread_mutex_unlock(&lock);
        /* No writer supplies data. Stop must interrupt this read. */
        ssize_t result;
        pthread_cleanup_push(wait_for_retirement, NULL);
        result = read(stalled[0], buf, n);
        pthread_cleanup_pop(0);
        return result;
    }
    pthread_mutex_unlock(&lock);
    ssize_t got = __real_pread(fd, buf, n, pos);
    if (change_review && !pos && n > 4096 && got >= 8) {
        /* Only alter the parser's read, leaving the preview and metadata
         * intact. The changed bytes are still syntactically valid. */
        ((char *)buf)[7] = '3';
        change_review = 0;
    }
    return got;
}

/* A future rewrite refusal must be caught even when the opcode is legal. */
int __real_deneb_gcode_rewrite_special(const char *line, float nozzle, deneb_gcode_rewrite_t *rewrite);
int __wrap_deneb_gcode_rewrite_special(const char *line, float nozzle, deneb_gcode_rewrite_t *rewrite)
{
    assert(nozzle == 1); /* the check sees the same prime as the print */
    return !strcmp(line, "G280 S777") ? -1 : __real_deneb_gcode_rewrite_special(line, nozzle, rewrite);
}

/* Simulate a filesystem whose timestamp granularity misses an edit. */
static struct stat original;
static int mask_times, contend_after_stat;
int __real_fstat(int fd, struct stat *s);
int __wrap_fstat(int fd, struct stat *s)
{
    int rc = __real_fstat(fd, s);
    if (!rc && contend_after_stat) {
        contend_after_stat = 0;
        assert(open("sample.gcode", O_WRONLY | O_NONBLOCK) < 0 && errno == EAGAIN);
    }
    if (!rc && mask_times) {
        s->st_mtim = original.st_mtim;
        s->st_ctim = original.st_ctim;
    }
    return rc;
}

static void fixture(int value)
{
    FILE *f = fopen("sample.gcode", "w");
    assert(f);
    assert(fprintf(f, ";TIME:42\nM105 ;%d\n", value) > 0);
    assert(!fclose(f));
}

static deneb_print_service_t svc;
static int finish_check(void);
static void refuse(const char *frame)
{
    char reply[256];
    int rc = deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply));
    if (svc.job_check)
        rc = finish_check();
    assert(rc < 0);
    assert(!svc.job_active && svc.job_stream.fd < 0);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
}

/* End a long comment just before a chunk boundary, then split a command
 * across it. The job must stay interruptible without starting preparation. */
static void long_fixture(const char *tail)
{
    FILE *f = fopen("sample.gcode", "w");
    assert(f && fputs("G1 X1\n;", f) >= 0);
    for (int i = 7; i < 65533; ++i)
        assert(fputc('x', f) != EOF);
    assert(fputc('\n', f) != EOF && fputs(tail, f) >= 0);
    assert(!fclose(f));
}

static int finish_check(void)
{
    int result = 0;
    while (svc.job_check) {
        result = deneb_print_service_poll_job(&svc);
        if (svc.job_check)
            usleep(1000);
    }
    return result;
}

static void check_ack_reply(uint64_t id, int expected)
{
    char request[64], reply[128];
    snprintf(request, sizeof(request), "ACK_FILE_REJECT<%llu", (unsigned long long)id);
    int rc = deneb_printsvc_ipc_handle_frame(&svc, request, reply, sizeof(reply));
    assert((rc == 0) == (expected == 0));
    assert(deneb_command_reply_result(reply, strlen(reply)) == expected);
}

static void acknowledge(uint64_t id, int expected)
{
    check_ack_reply(id, expected);
    assert(!svc.flow.sent_count && !svc.job_active && !svc.job_prepare_stage);
}

/* The record is written on its own thread. */
static void settle_record(long long now_ms, long long wall_s)
{
    do {
        deneb_print_service_poll_record(&svc, now_ms, wall_s);
        usleep(200);
    } while (svc.record.pass);
}

static deneb_backend_status_state_t observe(void)
{
    char frame[1536], retained[128] = "";
    deneb_backend_status_state_t state;
    deneb_status_state_init(&state);
    deneb_print_service_refresh_diagnostics(&svc);
    assert(deneb_status_serialize_frame(&svc.status, frame, sizeof(frame)) > 0);
    assert(!deneb_status_state_apply_json(&state, NULL, frame + 6, retained,
                                         sizeof(retained), NULL, 42));
    return state;
}

static void check_file_refusal(const char *job)
{
    char frame[1536], reply[128];
    const char *invalid[] = {"", "0", "01", "-1", "+1", "1 ", " 1", "1<2", "\"1\"",
                             "{}", "18446744073709551616"};
    uint64_t first = observe().file_refusal_id;
    assert(first && first == svc.status.error.file_refusal_id);
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        snprintf(frame, sizeof(frame), "ACK_FILE_REJECT<%s", invalid[i]);
        assert(deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)) < 0);
        assert(strstr(reply, "bad command") && svc.status.error.file_refusal_id == first);
    }
    /* An identical rejection, even on the same clock tick, supersedes it. */
    refuse(job);
    uint64_t id = observe().file_refusal_id;
    assert(id && id != first);
    acknowledge(first, DENEB_COMMAND_STALE);
    int n = deneb_status_serialize_frame(&svc.status, frame, sizeof(frame));
    assert(n > 0 && strstr(frame, "\"fileRefusalId\":\""));
    char *field = strstr(frame, "\"fileRefusalId\":");
    const char *bad_values[] = {"0", "1", "\"0\"", "\"01\"", "\"+1\"", "\"1x\"", "\"1",
                                "\"18446744073709551616\"", "\"1\",\"fileRefusalId\":\"2\""};
    for (size_t i = 0; i < sizeof(bad_values) / sizeof(*bad_values); ++i) {
        snprintf(field, sizeof(frame) - (field - frame), "\"fileRefusalId\":%s}", bad_values[i]);
        deneb_status_payload_t payload;
        assert(!deneb_status_payload_parse(frame + 6, &payload));
        assert(payload.has_error && !payload.file_refusal_id);
    }
    assert(deneb_status_serialize_frame(&svc.status, frame, n) > 0);
    assert(!strstr(frame, "fileRefusalId") && strstr(frame, "command_fault"));

    svc.status.fault = true;
    assert(!observe().file_refusal_id);
    acknowledge(id, DENEB_COMMAND_STALE);
    assert(svc.status.fault);
    svc.status.fault = false;
    svc.status.head_t_set = 175;
    assert(!observe().file_refusal_id);
    acknowledge(id, DENEB_COMMAND_STALE);
    assert(svc.status.head_t_set == 175);
    svc.status.head_t_set = 0;
    svc.status.manual_state = DENEB_MANUAL_RUNNING;
    assert(!observe().file_refusal_id);
    acknowledge(id, DENEB_COMMAND_STALE);
    assert(svc.status.manual_state == DENEB_MANUAL_RUNNING);
    svc.status.manual_state = DENEB_MANUAL_NONE;
    svc.heater_wait.active = 1;
    acknowledge(id, DENEB_COMMAND_STALE);
    assert(svc.heater_wait.active);
    svc.heater_wait.active = 0;
    svc.status.state = DENEB_PRINT_STATE_COMPLETE;
    strcpy(svc.status.req, DENEB_PRINT_REQ_COMPLETE);
    svc.record.notice = svc.status.print_interrupted = true;
    assert(observe().file_refusal_id == id);
    acknowledge(id, 0);
    assert(svc.status.state == DENEB_PRINT_STATE_COMPLETE && svc.record.notice &&
           svc.status.print_interrupted && !observe().has_error && !observe().file_refusal_id);
    acknowledge(id, DENEB_COMMAND_STALE);
    svc.record.notice = svc.status.print_interrupted = false;
    svc.status.state = DENEB_PRINT_STATE_IDLE;
    strcpy(svc.status.req, DENEB_PRINT_REQ_IDLE);

    refuse(job);
    id = observe().file_refusal_id;
    assert(id);
    /* Neither matching words nor a matching error class grant permission. */
    svc.status.error = deneb_error_make(DENEB_ERROR_COMMAND, svc.status.error.detail);
    acknowledge(id, DENEB_COMMAND_STALE);
    assert(!observe().file_refusal_id && svc.status.error.code == DENEB_ERROR_COMMAND);
    fail_start = 1;
    refuse(job);
    fail_start = 0;
    assert(!observe().file_refusal_id && svc.status.error.code == DENEB_ERROR_STORAGE);
    acknowledge(id, DENEB_COMMAND_STALE);
    assert(svc.status.error.code == DENEB_ERROR_STORAGE);
}

static int published_start_allowed(const deneb_status_t *status)
{
    char frame[1536], retained[128] = "";
    deneb_backend_status_state_t state;
    deneb_status_state_init(&state);
    assert(deneb_status_serialize_frame(status, frame, sizeof(frame)) > 0);
    assert(!deneb_status_state_apply_json(&state, NULL, frame + 6, retained,
                                         sizeof(retained), NULL, 42));
    assert(state.has_error && !strcmp(state.error_detail, status->error.detail));
    return deneb_status_state_print_start_allowed(&state);
}

static int dispatch_upload(const deneb_pending_job_t *upload, deneb_start_attempt_t attempt,
                           const char *error)
{
    deneb_print_job_start_plan_t plan = {
        .path = upload->path, .uuid = upload->uuid, .source = upload->source,
        .tracker = upload->tracker, .attempt = attempt
    };
    char frame[512], reply[256];
    assert(attempt.high && deneb_command_format_job(&plan, frame, sizeof(frame)) > 0);
    int rc = deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply));
    if (error) {
        assert(rc < 0 && strstr(reply, error) && !svc.job_check && !svc.job_active);
        assert(!svc.upload.attempt.high);
        return rc;
    }
    assert(svc.upload.attempt.high == attempt.high && svc.upload.attempt.low == attempt.low);
    assert(svc.upload.tracker == upload->tracker);
    assert(!strcmp(svc.upload.uuid, upload->uuid) && !strcmp(svc.upload.path, upload->path));
    if (svc.job_check)
        assert(strstr(reply, "checking job file"));
    else if (rc < 0)
        assert(svc.status.error.detail[0] && strstr(reply, svc.status.error.detail));
    return rc;
}

static int submit_upload(const deneb_pending_job_t *upload, deneb_start_attempt_t attempt)
{
    return dispatch_upload(upload, attempt, NULL);
}

static int confirm_idle(void)
{
    return svc.job_active || svc.job_check ? -1 : 0;
}

static void check_upload_fields(const deneb_pending_job_t *upload)
{
    int fd;
    deneb_start_attempt_t attempt;
    deneb_pending_job_t job = *upload;
    memset(job.uuid, 'a', sizeof(job.uuid));
    assert(deneb_pending_job_publish_start(&job, &fd, &attempt) == -1);
    assert(fd == -1 && !attempt.high && !attempt.low);
    assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_ABSENT);

    job = *upload;
    memset(job.path, 'a', sizeof(job.path));
    assert(deneb_pending_job_publish_start(&job, &fd, &attempt) == -1);
    assert(fd == -1 && !attempt.high && !attempt.low);
    assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_ABSENT);

    /* The longest terminated path must match through dispatch and cleanup. */
    memcpy(job.path + sizeof(job.path) - sizeof(".gcode"), ".gcode", sizeof(".gcode"));
    assert(!deneb_pending_job_publish_start(&job, &fd, &attempt));
    deneb_pending_job_key_t key = {.tracker = job.tracker, .attempt = attempt};
    memcpy(key.uuid, job.uuid, sizeof(key.uuid));
    memcpy(key.path, job.path, sizeof(key.path));
    assert(!deneb_pending_job_file_consume_start(&key));
    assert(!close(fd) && !deneb_pending_job_file_clear_key(&key));
    assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_ABSENT);
}

static void check_queued_upload(void)
{
    deneb_pending_job_t upload;
    deneb_pending_job_init(&upload, "sample.gcode");
    strcpy(upload.uuid, "86ab818f-15e4-42e8-9dc7-16e18d2c2880");
    upload.tracker = 42;
    check_upload_fields(&upload);
    deneb_start_attempt_t attempt;
    /* A Connect quick stop split across reads must reject the entire
     * job, even after the submitter received its checking reply. */
    long_fixture("M401\n");

    /* No status subscriber. Reject once before and once after the uploader
     * releases the dispatch lock. Reuse the same tracker to check claim reset. */
    int fd;
    for (int busy = 1; busy >= 0; --busy) {
        assert(!deneb_pending_job_publish_start(&upload, &fd, &attempt));
        assert(!submit_upload(&upload, attempt) && svc.job_check);
        deneb_backend_status_state_t checking = observe();
        assert(checking.is_printing && !checking.file_refusal_id);
#ifndef DENEB_IMAGE_STORAGE
        svc.record.dir = ".";
        settle_record(1000, 1700000000);
        assert(svc.record.tracking && !access(DENEB_PRINT_RECORD_ACTIVE, F_OK));
#endif
        if (!busy)
            assert(!close(fd));
        assert(finish_check() < 0 && !svc.job_active && !svc.flow.sent_count);
        if (busy) {
            assert(deneb_pending_job_file_has_pending_default());
            assert(!close(fd));
            deneb_print_service_poll_job(&svc);
        }
        assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_ABSENT);
        struct stat st;
        assert(!stat(DENEB_PENDING_JOB_PATH ".lock", &st) && !st.st_size);
        assert(!strcmp(svc.status.error.detail, "unsupported G-code M401 on line 3"));
        assert(!svc.heater_wait.active && !svc.job_prepare_stage);
        assert(!svc.status.bed_t_set && !svc.status.head_t_set);
        deneb_backend_status_state_t state = observe();
        assert(!strcmp(state.error_detail, svc.status.error.detail) && !state.job_warning[0]);
        assert(state.file_refusal_id && state.has_error && !state.is_printing);
#ifndef DENEB_IMAGE_STORAGE
        acknowledge(state.file_refusal_id, DENEB_COMMAND_STALE);
        settle_record(2000, 1700000001);
        assert(!svc.record.tracking && access(DENEB_PRINT_RECORD_ACTIVE, F_OK));
#endif
        acknowledge(state.file_refusal_id, 0);
        deneb_backend_status_state_t cleared = observe();
        deneb_status_transition_t transition;
        assert(!deneb_status_state_transition_from_pair(&transition, &checking, &state));
        assert(transition.print_ended && !strcmp(transition.completion_label, "error"));
        assert(!deneb_status_state_transition_from_pair(&transition, &state, &cleared));
        assert(!transition.print_started && !transition.print_ended);
        assert(!cleared.has_error && !cleared.file_refusal_id);
        assert(deneb_status_state_expire(&state, 42 + DENEB_STATUS_STALE_MS));
        assert(!state.file_refusal_id);
    }

    /* Continue rewrites the conflict record after the RPC. The same
     * rejection must clear that rewritten record and its original claim. */
    deneb_pending_job_file_t current;
    deneb_pending_job_action_plan_t start;
    upload.print_core_change_required = 1;
    strcpy(upload.origin_nozzle_id, "0.8 mm");
    assert(!deneb_pending_job_write_default(&upload));
    fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
    assert(fd >= 0 && !deneb_pending_job_file_load_conflict_default(&current));
    assert(!deneb_pending_job_file_plan_action(&current, DENEB_PRINT_REQ_PREPARE, &start));
    assert(!deneb_pending_job_file_claim(fd, &start));
    /* A failed verifier read, receipt read or receipt write must neither
     * consume a valid dispatch nor report that its identity expired. */
    for (int read_number = 1; read_number <= 2; ++read_number) {
        fail_digest_read = read_number;
        dispatch_upload(&upload, start.attempt, "queue storage unavailable");
        assert(!fail_digest_read);
    }
    fail_digest_write = 1;
    dispatch_upload(&upload, start.attempt, "queue storage unavailable");
    assert(!fail_digest_write);
    deneb_start_attempt_t wrong = start.attempt;
    wrong.low ^= 1;
    dispatch_upload(&upload, wrong, "invalid or expired queue start");
    deneb_pending_job_t other = upload;
    strcpy(other.path, "other.gcode");
    dispatch_upload(&other, start.attempt, "invalid or expired queue start");
    fail_start = 1;
    dispatch_upload(&upload, start.attempt, "cannot start print file check");
    assert(published_start_allowed(&svc.status));
    fail_start = 0;
    dispatch_upload(&upload, start.attempt, "invalid or expired queue start");
    deneb_pending_job_file_release_claim(fd, &start);
    assert(!close(fd));
    deneb_print_service_poll_job(&svc);
    assert(deneb_pending_job_file_has_conflict_default());
    fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
    assert(fd >= 0 && !deneb_pending_job_file_claim(fd, &start));
    assert(!submit_upload(&upload, start.attempt));
    assert(!deneb_pending_job_file_finish_locked(DENEB_PENDING_JOB_PATH, &current, &start));
    assert(!close(fd) && !deneb_pending_job_file_has_conflict_default());
    assert(finish_check() < 0);
    assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_ABSENT);
    /* A small job can be refused before the reply. Releasing the
     * Continue claim does not erase the identity needed for cleanup. */
    FILE *small = fopen(upload.path, "w");
    assert(small && fputs("M290 Z0.1\n", small) >= 0 && !fclose(small));
    assert(!deneb_pending_job_write_default(&upload));
    fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
    assert(fd >= 0 && !deneb_pending_job_file_claim(fd, &start));
    hold_deadline = 1;
    assert(submit_upload(&upload, start.attempt) < 0 && !svc.job_check);
    hold_deadline = 0;
    deneb_pending_job_file_release_claim(fd, &start);
    assert(!close(fd));
    deneb_print_service_poll_job(&svc);
    assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_ABSENT);
    assert(!strcmp(svc.status.error.detail, "unsupported G-code M290 on line 1"));
    assert(!svc.heater_wait.active && !svc.job_prepare_stage && !svc.flow.sent_count);
    upload.print_core_change_required = 0;

    /* An immediate upload rolls back under the original dispatch lock.
     * A later service poll must leave a fresh claim in place. */
    assert(!deneb_pending_job_publish_start(&upload, &fd, &attempt));
    hold_deadline = 1;
    assert(submit_upload(&upload, attempt) < 0 && !svc.job_check);
    hold_deadline = 0;
    assert(!deneb_pending_job_file_rollback_locked(fd, upload.uuid) && !close(fd));
    assert(!deneb_pending_job_publish_start(&upload, &fd, &attempt) && !close(fd));
    deneb_print_service_poll_job(&svc);
    assert(!svc.upload.attempt.high && deneb_pending_job_file_has_pending_default());
    assert(!deneb_pending_job_file_clear_default());
    long_fixture("G11\n");

    /* Even the same clock sample, UUID, filename and tracker are insufficient. */
    hold_deadline = 1;
    assert(!deneb_pending_job_publish_start(&upload, &fd, &attempt));
    assert(!submit_upload(&upload, attempt));
    assert(finish_check() < 0 && !close(fd));
    assert(!deneb_pending_job_publish_start(&upload, &fd, &attempt) && !close(fd));
    hold_deadline = 0;
    assert(svc.upload.attempt.high != attempt.high || svc.upload.attempt.low != attempt.low);
    deneb_print_service_poll_job(&svc);
    assert(!deneb_pending_job_file_load_pending_default(&current));
    assert(current.tracker == upload.tracker && !strcmp(current.uuid, upload.uuid));
    deneb_pending_job_key_t key = {.tracker = upload.tracker, .attempt = attempt};
    strcpy(key.uuid, upload.uuid);
    strcpy(key.path, upload.path);
    ++key.tracker;
    assert(deneb_pending_job_file_clear_key(&key) == DENEB_COMMAND_STALE);
    --key.tracker;
    strcpy(key.path, "other.gcode");
    assert(deneb_pending_job_file_clear_key(&key) == DENEB_COMMAND_STALE);
    strcpy(key.path, upload.path);
    key.uuid[0] = '9';
    assert(deneb_pending_job_file_clear_key(&key) == DENEB_COMMAND_STALE);
    fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
    assert(fd >= 0 && deneb_pending_job_file_claim(fd, &start) == 1 && !close(fd));

    long_fixture("G1 X3\n");
    /* Two successful starts with the same identity and no API observer.
     * Simulate the final drain, including a lock held past completion. */
    for (int busy = 1; busy >= 0; --busy) {
        if (!busy)
            assert(!deneb_pending_job_publish_start(&upload, &fd, &attempt) && !close(fd));
        assert(!submit_upload(&upload, attempt));
        assert(!finish_check() && svc.job_active && deneb_pending_job_file_has_pending_default());
        if (busy) {
            fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
            assert(fd >= 0);
        }
        deneb_gcode_stream_close(&svc.job_stream);
        svc.finish_cleanup_pending = DENEB_FINISH_MOVE;
        assert(deneb_job_control_poll_finish_cleanup(&svc) == 1);
        if (!busy) {
            fail_digest_read = 1;
            deneb_print_service_poll_job(&svc);
            assert(!fail_digest_read && svc.upload.attempt.high && svc.upload_cleanup_warned);
            assert(deneb_pending_job_file_has_pending_default());
        }
        deneb_print_service_poll_job(&svc);
        if (busy) {
            assert(deneb_pending_job_file_has_pending_default() && !close(fd));
            deneb_print_service_poll_job(&svc);
        }
        assert(!svc.upload.attempt.high && !svc.job_active);
        assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_ABSENT);
    }
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    /* A restarted service cannot infer the outcome of an earlier dispatch
     * that left no print record. */
    assert(!deneb_pending_job_publish_start(&upload, &fd, &attempt));
    assert(!submit_upload(&upload, attempt) && !close(fd));
    assert(!finish_check() && svc.job_active);
    assert(deneb_pending_job_file_clear_if_idle(upload.uuid, confirm_idle) != 0);
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    deneb_print_service_poll_job(&svc);
    assert(deneb_pending_job_file_has_pending_default());
    dispatch_upload(&upload, attempt, "invalid or expired queue start");
    assert(!deneb_pending_job_file_clear_if_idle(upload.uuid, confirm_idle));
    assert(!unlink(DENEB_PENDING_JOB_PATH ".lock"));
}

static void restart_service(void)
{
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    svc.record.dir = "."; /* image storage uses the leased directory */
}

static void start_recorded(deneb_pending_job_t *upload)
{
    int fd;
    deneb_start_attempt_t attempt;
    ++upload->tracker;
    assert(!deneb_pending_job_publish_start(upload, &fd, &attempt));
    assert(!submit_upload(upload, attempt) && !close(fd));
    assert(!finish_check() && svc.job_active);
    settle_record(1000, 1700000000);
    assert(svc.record.tracking && !access(DENEB_PRINT_RECORD_ACTIVE, F_OK));
}

/* The record of an interrupted print releases its queue entry and no other. */
static void check_interrupted_upload(void)
{
    enum { RELEASED, BUSY, REPLACED, WAITING, RUNNING, CASES };
    deneb_pending_job_t upload, other;
    deneb_pending_job_file_t current;
    deneb_start_attempt_t attempt;
    int fd;
    deneb_pending_job_init(&upload, "sample.gcode");
    strcpy(upload.uuid, "5b0c2f5e-7c1d-4c64-9d7a-0a8c1e6f2b31");
    upload.tracker = 100;
    long_fixture("G1 X3\n");
    restart_service();
    for (int kind = 0; kind < CASES; ++kind) {
        start_recorded(&upload);
        restart_service();
        assert(deneb_pending_job_file_has_pending_default());
        other = upload;
        ++other.tracker;
        if (kind == BUSY) {
            fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
            assert(fd >= 0);
        } else if (kind == REPLACED) {
            other.uuid[0] = '6';
            assert(!deneb_pending_job_publish_start(&other, &fd, &attempt) && !close(fd));
        } else if (kind == WAITING) {
            assert(!deneb_pending_job_write_default(&other));
        } else if (kind == RUNNING) {
            assert(!deneb_pending_job_publish_start(&other, &fd, &attempt));
            assert(!submit_upload(&other, attempt) && !close(fd));
            assert(!finish_check() && svc.job_active);
        }
        for (int poll = 0; poll < 3; ++poll) {
            settle_record(2000 + poll, 1700000060);
            assert(access(DENEB_PRINT_RECORD_INTERRUPTED, F_OK) == (kind == RUNNING ? -1 : 0));
            assert(svc.status.print_interrupted == (kind != RUNNING));
            if (kind == BUSY && poll == 1) {
                assert(deneb_pending_job_file_has_pending_default() && !close(fd));
            } else if (kind == RELEASED || (kind == BUSY && poll == 2)) {
                assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_ABSENT);
            } else {
                assert(!deneb_pending_job_file_load_pending_default(&current));
            }
        }
        if (kind == RELEASED || kind == BUSY) {
            /* Only once: a later entry with the same UUID is a new job. */
            assert(!deneb_pending_job_publish_start(&other, &fd, &attempt) && !close(fd));
            settle_record(3000, 1700000120);
            assert(deneb_pending_job_file_has_pending_default());
        }
        upload.tracker = other.tracker;
        assert(!deneb_pending_job_file_clear_default());
        restart_service();
    }
    assert(!unlink(DENEB_PENDING_JOB_PATH ".lock"));
    unlink(DENEB_PRINT_RECORD_INTERRUPTED);
    unlink(DENEB_PRINT_RECORD_ACTIVE);
    unlink("deneb-print-history.json");
}

static void restart(const char *job)
{
    char reply[256];
    while (deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply))) {
        assert(strstr(reply, "previous file check still stopping"));
        usleep(1000);
    }
}

static void check_thumbnails(void)
{
    const char *job = "JOB<{\"file\":\"sample.ufp\",\"uuid\":\"thumbnail\"}";
    char reply[256], pixels[16];
    long_fixture("G11\n");
    assert(!rename("sample.gcode", "sample.ufp"));
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(svc.job_check && finish_check() < 0);
    assert(!extracts && access(active, F_OK) && errno == ENOENT);

    long_fixture("G1 X3\n");
    assert(!rename("sample.gcode", "sample.ufp"));
    block_decode = 1;
    assert(!pipe(stalled));
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    pthread_mutex_lock(&lock);
    while (!extracts)
        pthread_cond_wait(&gate, &lock);
    assert(svc.job_check && !access(staged, F_OK));
    assert(!deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply, sizeof(reply)));
    assert(!svc.job_active && access(active, F_OK) && errno == ENOENT);
    char cancelled[sizeof(staged)];
    strcpy(cancelled, staged);
    block_decode = 0;
    pthread_mutex_unlock(&lock);

    restart(job);
    assert(!close(stalled[0]) && !close(stalled[1]));
    assert(access(cancelled, F_OK) && errno == ENOENT);
    assert(svc.job_check && access(active, F_OK) && errno == ENOENT);
    assert(!finish_check() && svc.job_active && extracts == 2);
    assert(access(staged, F_OK) && errno == ENOENT);
    FILE *f = fopen(active, "rb");
    assert(f && fread(pixels, 1, sizeof(pixels), f) == 6 && !fclose(f));
    assert(!memcmp(pixels, "pixels", 6));
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(svc.job_check && access(active, F_OK) && errno == ENOENT);
    svc.status.head_t_set = 175;
    assert(finish_check() < 0 && !svc.job_active && extracts == 3);
    assert(access(staged, F_OK) && errno == ENOENT);
    assert(access(active, F_OK) && errno == ENOENT);
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);

    /* A small file without an image still starts and leaves no stage. */
    fixture(1);
    assert(!rename("sample.gcode", "sample.ufp"));
    no_thumbnail = 1;
    staged[0] = 0;
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(!finish_check() && svc.job_active && svc.status.time_total == 42);
    assert(staged[0] && access(staged, F_OK) && errno == ENOENT);
    assert(access(active, F_OK) && errno == ENOENT);
    no_thumbnail = 0;
    assert(!unlink("sample.ufp"));
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
}

static void check_plate(void)
{
    const char *job = "JOB<{\"file\":\"sample.gcode\","
                      "\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"}";
    char reply[256], clear[64], payload[1536], retained[128] = "";
    deneb_backend_status_state_t state;
    deneb_status_state_init(&state);
    assert(!deneb_plate_restore(&svc, "settings"));
    assert(!mkdir("settings", 0700));
    assert(!deneb_plate_claim(&svc));
    assert(!mkdir("settings/plate-occupied", 0700));
    assert(!deneb_plate_restore(&svc, "settings"));
    assert(!rmdir("settings/plate-occupied"));
    assert(!deneb_plate_claim(&svc));
    assert(!deneb_plate_clear(&svc, 1));
    assert(deneb_plate_restore(&svc, "settings") && !svc.status.plate_id);
    long_fixture("G11\n");
    refuse(job);
    assert(!svc.status.plate_id && access("settings/plate-occupied", F_OK));
    /* A valid file with no writable settings must not reach preparation. */
    assert(!rmdir("settings"));
    fixture(1);
    refuse(job);
    assert(svc.status.error.code == DENEB_ERROR_STORAGE && !svc.flow.sent_count);
    assert(!mkdir("settings", 0700));
    long_fixture("M105\n");
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(svc.job_check && !svc.status.plate_id && !finish_check());
    uint64_t token = svc.status.plate_id;
    assert(token && !access("settings/plate-occupied", F_OK));
    snprintf(clear, sizeof(clear), "PLATE_CLEAR<{\"id\":\"%" PRIu64 "\"}", token);
    assert(deneb_status_serialize_payload(&svc.status, payload, sizeof(payload)) > 0);
    assert(!strstr(payload, "plateId") && !strstr(payload, "plateJobUuid"));
    deneb_status_t completed = svc.status;
    deneb_job_lifecycle_complete(&completed);
    assert(!completed.uuid[0] && !strcmp(completed.plate_job_uuid, svc.status.uuid));
    assert(deneb_status_serialize_payload(&completed, payload, sizeof(payload)) > 0);
    assert(!deneb_status_state_apply_json(&state, NULL, payload, retained,
                                          sizeof(retained), NULL, 40));
    assert(state.plate_id == token && !strcmp(state.plate_job_uuid, svc.status.uuid));
    assert(!state.uuid[0]);
    assert(deneb_printsvc_ipc_handle_frame(&svc, clear, reply, sizeof(reply)) < 0);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply, sizeof(reply)));
    assert(!svc.job_active && svc.status.plate_id == token);
    assert(!svc.status.uuid[0] && !strcmp(svc.status.plate_job_uuid, state.plate_job_uuid));
    refuse(job);
    /* Simulate a separate service that has lost all in-memory state. */
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    assert(deneb_plate_restore(&svc, "settings"));
    assert(svc.status.plate_id && svc.status.plate_id != token);
    refuse(clear);
    refuse("PLATE_CLEAR<{}");
    refuse("PLATE_CLEAR<{\"id\":\"18446744073709551616\"}");
    refuse("PLATE_CLEAR<{\"id\":\"01\"}");
    refuse(job);
    assert(deneb_status_serialize_payload(&svc.status, payload, sizeof(payload)) > 0);
    assert(!deneb_status_state_apply_json(&state, NULL, payload, retained,
                                          sizeof(retained), NULL, 42));
    assert(state.plate_id == svc.status.plate_id && state.plate_id);
    assert(!state.plate_job_uuid[0]);
    snprintf(clear, sizeof(clear), "PLATE_CLEAR<{\"id\":\"%" PRIu64 "\"}", state.plate_id);
    svc.status.fault = true;
    refuse(clear);
    svc.status.fault = false;
    svc.status.bed_t_set = 60;
    refuse(clear);
    svc.status.bed_t_set = 0;
    svc.finish_cleanup_pending = 1;
    refuse(clear);
    svc.finish_cleanup_pending = 0;
    svc.status.state = DENEB_PRINT_STATE_COMPLETE;
    assert(!deneb_printsvc_ipc_handle_frame(&svc, clear, reply, sizeof(reply)));
    assert(!svc.status.plate_id && access("settings/plate-occupied", F_OK));
    assert(!svc.flow.sent_count);
    assert(deneb_status_serialize_payload(&svc.status, payload, sizeof(payload)) > 0);
    assert(!deneb_status_state_apply_json(&state, NULL, payload, retained,
                                          sizeof(retained), NULL, 43));
    assert(!state.plate_id);
    fixture(1);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(!finish_check() && svc.status.plate_id);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply, sizeof(reply)));
    refuse(clear);
    deneb_print_service_close(&svc);
    assert(!unlink("settings/plate-occupied") && !rmdir("settings"));
    assert(!unlink("sample.gcode"));
    deneb_print_service_init(&svc);
}

static void check_policy_retry(int deferred)
{
    svc.job_policy_dir = ".";
    int root = open(".", O_DIRECTORY | O_RDONLY);
    assert(root >= 0 && !deneb_record_file_write(root, "reject-job-warnings", "1\n", 2));
    const char *job = "JOB<{\"file\":\"sample.gcode\",\"uuid\":\"retry\"}";
    char result[256];
    if (deferred) {
        long_fixture("M204 S600\n");
        assert(!deneb_printsvc_ipc_handle_frame(&svc, job, result, sizeof(result)) && svc.job_check);
        assert(finish_check() < 0);
        assert(!strcmp(svc.status.error.detail, "job policy refused M204 on line 3"));
    } else {
        fixture(1);
        hold_deadline = 1;
        assert(deneb_printsvc_ipc_handle_frame(&svc, job, result, sizeof(result)) < 0);
        hold_deadline = 0;
        assert(!strcmp(svc.status.error.detail, "job policy refused M105 on line 2"));
    }
    assert(published_start_allowed(&svc.status));
    uint64_t previous = observe().file_refusal_id;
    assert(previous);
    deneb_status_t blocked = svc.status;
    blocked.fault = 1;
    assert(!published_start_allowed(&blocked));
    blocked = svc.status;
    blocked.state = DENEB_PRINT_STATE_ERROR;
    assert(!published_start_allowed(&blocked));
    blocked = svc.status;
    blocked.error = deneb_error_make(DENEB_ERROR_COMMAND, svc.status.error.detail);
    assert(!published_start_allowed(&blocked));

    FILE *file = fopen("sample.gcode", "w");
    assert(file && fputs("G1 X1\n", file) >= 0 && !fclose(file));
    int fd = open("sample.gcode", O_RDONLY);
    deneb_print_job_file_metadata_t meta;
    char token[65], frame[512], reply[256];
    assert(fd >= 0 && deneb_print_job_review(fd, &meta, token) >= 0 && !close(fd));
    assert(deneb_command_format_reviewed_job("sample.gcode", token, frame, sizeof(frame)) > 0);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)));
    assert(!finish_check() && svc.job_active && svc.status.error.code == DENEB_ERROR_NONE);
    /* A corrected file may start before the old notice is dismissed. */
    assert(!observe().file_refusal_id);
    check_ack_reply(previous, DENEB_COMMAND_STALE);
    assert(svc.job_active && svc.status.error.code == DENEB_ERROR_NONE);
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    assert(!unlinkat(root, "reject-job-warnings", 0) && !close(root));
}

static void check_admission(void)
{
    const char *job = "JOB<{\"file\":\"sample.gcode\",\"uuid\":\"check\","
                      "\"bedTset\":40,\"headTset\":175}";
    char reply[256], frame[512], token[65], line[256];
    deneb_print_job_file_metadata_t meta;
    /* Name a refused opcode. A second opcode, parenthesis, bad line number
     * or rewrite refusal is not named, even beside a refused opcode. */
    const char *bad[][2] = {
        {"G10", "unsupported G-code G10 on line 3"},
        {"g011", "unsupported G-code G11 on line 3"},
        {"N3G10*4", "unsupported G-code G10 on line 3"},
        {"G1 X1G11", "unsupported or malformed G-code on line 3"},
        {"G11 M11", "unsupported or malformed G-code on line 3"},
        {"G11 (x)", "unsupported or malformed G-code on line 3"},
        {"N G10", "unsupported or malformed G-code on line 3"},
        {"G11 ;(x) M11", "unsupported G-code G11 on line 3"},
        /* Admission refuses "G 1" too: a blank after the letter is the fault. */
        {"G 11", "unsupported or malformed G-code on line 3"},
        {"M302 S0", "unsupported G-code M302 on line 3"},
        {"M92 X40", "unsupported G-code M92 on line 3"},
        {"N7m0092Z800*9", "unsupported G-code M92 on line 3"},
        {"M920e-1 X40", "unsupported or malformed G-code on line 3"},
        {"N7m00290Z0.1*9", "unsupported G-code M290 on line 3"},
        {"M401", "unsupported G-code M401 on line 3"},
        {"m0405S1", "unsupported G-code M405 on line 3"},
        {"M406 ; comment", "unsupported G-code M406 on line 3"},
        {"N42 M407 S0", "unsupported G-code M407 on line 3"},
        {"M401 G1", "unsupported or malformed G-code on line 3"},
        {"M4011e-1", "unsupported or malformed G-code on line 3"},
        {" G280 S777 ;test", "unsupported or malformed G-code on line 3"}
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        const char *expected = bad[i][1];
        FILE *f = fopen("sample.gcode", "w");
        assert(f && fprintf(f, "; test\r\nG1 X1\r\n%s", bad[i][0]) > 0 && !fclose(f));
        int fd = open("sample.gcode", O_RDONLY);
        assert(fd >= 0 && deneb_print_job_review(fd, &meta, token) >= 0 && !close(fd));
        assert(deneb_command_format_reviewed_job("sample.gcode", token, frame, sizeof(frame)) > 0);
        refuse(frame);
        assert(!strcmp(svc.status.error.detail, expected));
        refuse(job);
        assert(!strcmp(svc.status.error.detail, expected));
        assert(!svc.heater_wait.active && !svc.job_prepare_stage && !svc.flow.sent_count);
    }

    const char *empty[] = {"", ";TIME:42\n  ;ignored\r\n", "  M117 G11\n"};
    for (size_t i = 0; i < sizeof(empty) / sizeof(empty[0]); ++i) {
        FILE *f = fopen("sample.gcode", "w");
        assert(f && fputs(empty[i], f) >= 0 && !fclose(f));
        refuse(job);
        assert(strstr(svc.status.error.detail, "no commands"));
        assert(!svc.heater_wait.active && !svc.job_prepare_stage && !svc.flow.sent_count);
    }
    FILE *broken = fopen("sample.gcode", "w");
    assert(broken && fputs("G1 X2\rG1 X3\n", broken) >= 0 && !fclose(broken));
    refuse(job);
    assert(!strcmp(svc.status.error.detail, "unsupported or malformed G-code on line 1"));

    /* Save and confirm Reject through the installed Settings API. The next
     * check must refuse before preparation, even when inspection defers. */
    const char *settings = "etc/deneb";
    const char *setting = "reject-job-warnings";
    assert(!mkdir("tmp", 0700) && !mkdir("etc", 0700) && !mkdir(settings, 0700));
    svc.job_policy_dir = settings;
    assert(deneb_set_reject_job_warnings(true) && deneb_reject_job_warnings() == 1);
    FILE *policy = fopen("sample.gcode", "w");
    assert(policy && fputs("; private\nM104 S175\nG28\nM204 S600\n", policy) >= 0 && !fclose(policy));
    int reviewed = open("sample.gcode", O_RDONLY);
    assert(reviewed >= 0 && deneb_print_job_review(reviewed, &meta, token) >= 0 && !close(reviewed));
    assert(deneb_command_format_reviewed_job("sample.gcode", token, frame, sizeof(frame)) > 0);
    hold_deadline = 1;
    refuse(frame);
    assert(!strcmp(svc.status.error.detail, "job policy refused G28 on line 3"));
    check_file_refusal(frame);
    hold_deadline = 0;
    assert(!svc.status.job_warning[0] && !svc.heater_wait.active && !svc.flow.sent_count);
    long_fixture("M204 S600 ; private\n");
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)) && svc.job_check);
    assert(!svc.status.bed_t_set && !svc.status.head_t_set && !svc.flow.sent_count);
    assert(finish_check() < 0 && !svc.job_active && svc.job_stream.fd < 0);
    assert(!strcmp(svc.status.error.detail, "job policy refused M204 on line 3"));
    assert(!svc.job_prepare_stage && !svc.heater_wait.active && !svc.flow.sent_count);
    uint64_t refused = observe().file_refusal_id;
    assert(refused);
    acknowledge(refused, 0);
    assert(!observe().has_error && !svc.job_active && !svc.heater_wait.active);
    long_fixture("G100\nM401\n");
    refuse(job);
    assert(!strcmp(svc.status.error.detail, "unsupported G-code M401 on line 4"));
    assert(!svc.heater_wait.active && !svc.flow.sent_count);

    fixture(1);
    int root = open(settings, O_DIRECTORY | O_RDONLY);
    assert(root >= 0 && !deneb_record_file_write(root, setting, "0", 1));
    assert(deneb_reject_job_warnings() == -1);
    refuse(job);
    assert(!strcmp(svc.status.error.detail, "job policy refused M105 on line 2"));
    /* Following the link would admit the job. Keep the Warn bytes valid. */
    assert(deneb_set_reject_job_warnings(false) && deneb_reject_job_warnings() == 0);
    assert(!renameat(root, setting, root, "warn"));
    assert(!symlinkat("warn", root, setting));
    assert(deneb_reject_job_warnings() == -1);
    refuse(job);
    assert(!strcmp(svc.status.error.detail, "job policy refused M105 on line 2"));
    assert(!unlinkat(root, setting, 0) && !svc.flow.sent_count);
    assert(!renameat(root, "warn", root, setting));
    assert(!linkat(root, setting, AT_FDCWD, "alias", 0));
    refuse(job);
    assert(!unlink("alias") && !unlinkat(root, setting, 0) && !svc.flow.sent_count);
    for (int explicit_off = 0; explicit_off <= 1; ++explicit_off) {
        if (explicit_off)
            assert(deneb_set_reject_job_warnings(false));
        assert(deneb_reject_job_warnings() == 0);
        svc.job_policy_dir = settings;
        assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
        assert(!finish_check() && svc.job_active && strstr(svc.status.job_warning, "M105"));
        deneb_print_service_close(&svc);
        deneb_print_service_init(&svc);
    }
    svc.job_policy_dir = settings;
    assert(deneb_set_reject_job_warnings(true) && deneb_reject_job_warnings() == 1);

    /* Split the first CRLF across 64 KiB reads, then stream two commands. */
    FILE *crlf = fopen("sample.gcode", "w");
    assert(crlf && fprintf(crlf, ";%65534s\r\nG1 X1\r\nG1 X2\r\n", "") > 0 && !fclose(crlf));
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(!finish_check() && svc.job_active);
    assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) == 1);
    assert(!strcmp(line, "G1 X1") && svc.job_stream.line_number == 2);
    assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) == 1);
    assert(!strcmp(line, "G1 X2") && svc.job_stream.line_number == 3);
    assert(!unlinkat(root, setting, 0) && !close(root));
    assert(!unlink("tmp/deneb-maintenance.lock") && !unlink("tmp/deneb-admin.lock"));
    assert(!rmdir(settings) && !rmdir("etc") && !rmdir("tmp"));
    assert(!svc.status.job_warning[0]);
    assert(!deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)));
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);

    long_fixture("G11");
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(svc.job_active && !svc.flow.sent_count);
    assert(!svc.heater_wait.active && !svc.status.bed_t_set && !svc.status.head_t_set);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "PAUSE<{}", reply, sizeof(reply)) < 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M104 S100\"]", reply, sizeof(reply)) < 0);
    assert(finish_check() < 0);
    assert(!svc.job_active && svc.job_stream.fd < 0 && !svc.flow.sent_count);
    assert(!svc.status.fault && svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(!svc.heater_wait.active && !svc.job_prepare_stage);
    assert(!strcmp(svc.status.error.detail, "unsupported G-code G11 on line 3"));

    fixture(1);
    int writer = open("sample.gcode", O_WRONLY | O_NONBLOCK);
    assert(writer >= 0);
    refuse(job);
    assert(!svc.flow.sent_count && !close(writer));
    assert(!pipe(stalled));
    pthread_mutex_lock(&lock);
    block_read = 1;
    pthread_mutex_unlock(&lock);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    pthread_mutex_lock(&lock);
    while (!entered)
        pthread_cond_wait(&gate, &lock);
    pthread_mutex_unlock(&lock);
    assert(svc.job_check && !deneb_print_service_poll_job(&svc));
    pthread_mutex_lock(&retiring);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply, sizeof(reply)));
    assert(!svc.job_active && !svc.abort_cleanup_pending && !svc.flow.sent_count);
    assert(svc.job_stream.fd < 0 && svc.status.state == DENEB_PRINT_STATE_IDLE);

    /* Keep the cancelled reader in cleanup until a real Continue has
     * been refused, released its claim and survived the idle poll. */
    deneb_pending_job_t queued;
    deneb_pending_job_init(&queued, "sample.gcode");
    strcpy(queued.uuid, "86ab818f-15e4-42e8-9dc7-16e18d2c2880");
    queued.tracker = 123;
    queued.print_core_change_required = 1;
    strcpy(queued.origin_nozzle_id, "0.8 mm");
    assert(!deneb_pending_job_write_default(&queued));
    int fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
    deneb_pending_job_file_t current;
    deneb_pending_job_action_plan_t plan;
    assert(fd >= 0 && !deneb_pending_job_file_load_conflict_default(&current));
    assert(!deneb_pending_job_file_plan_action(&current, DENEB_PRINT_REQ_PREPARE, &plan));
    assert(!deneb_pending_job_file_claim(fd, &plan));
    dispatch_upload(&queued, plan.attempt, "previous file check still stopping");
    assert(published_start_allowed(&svc.status));
    deneb_pending_job_file_release_claim(fd, &plan);
    assert(!close(fd));
    deneb_print_service_poll_job(&svc);
    assert(deneb_pending_job_file_has_conflict_default());
    assert(!deneb_pending_job_file_clear_default());
    assert(!unlink(DENEB_PENDING_JOB_PATH ".lock"));
    pthread_mutex_unlock(&retiring);

    /* A fresh check can start while the pipe is still open and empty. Nothing
     * is sent for a job refused then, so its plate needs no confirmation. */
    assert(!mkdir("settings", 0700) && deneb_plate_restore(&svc, "settings"));
    restart(job);
    assert(!finish_check());
    assert(svc.status.plate_id && !access("settings/plate-occupied", F_OK));
    assert(!close(stalled[0]) && !close(stalled[1]));
    contend_after_stat = 1;
    assert(deneb_print_service_poll_job(&svc) < 0);
    assert(!contend_after_stat && !svc.job_active && !svc.flow.sent_count && svc.job_stream.fd < 0);
    assert(svc.status.error.code == DENEB_ERROR_STORAGE && published_start_allowed(&svc.status));
    assert(!svc.status.plate_id && !rmdir("settings"));
    svc.plate_directory = NULL;
    assert(!truncate("sample.gcode", 5));

    /* Losing the lease must fail closed even without a competing open. */
    fixture(1);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(!finish_check() && deneb_gcode_stream_end_prepare(&svc.job_stream));
    assert(!truncate("sample.gcode", 5));
    assert(deneb_print_service_poll_job(&svc) < 0);
    assert(!svc.job_active && !svc.flow.sent_count && svc.job_stream.fd < 0);

    /* Identical file size and timestamps do not authorize changed bytes.
     * The second command straddles the block boundary after the long comment. */
    long_fixture("G1 X3\n");
    assert(!stat("sample.gcode", &original));
    mask_times = 1;
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(!finish_check());
    /* Once preparation ends, streamed block hashes guard later edits. */
    assert(deneb_gcode_stream_end_prepare(&svc.job_stream));
    int changed = open("sample.gcode", O_WRONLY);
    assert(changed >= 0 && pwrite(changed, "9", 1, original.st_size - 2) == 1);
    assert(!close(changed));
    assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) == 1);
    assert(!strcmp(line, "G1 X1"));
    assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) < 0);
    mask_times = 0;
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);

    long_fixture("G100 ;private comment\r\n  M117 G11 M401\n;G10 M290\nG280\nM73 P5\n"
                 ";EXTRUDER_TRAIN.0.MATERIAL.GUID:1cbfaeb3-1906-4b26-b2e7-6f777a8c197a\n"
                 ";TIME:7200\n");
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(!finish_check());
    char status_frame[1536];
    svc.status.frame_light_pct = 90;
    assert(deneb_status_serialize_frame(&svc.status, status_frame, sizeof(status_frame)) > 0);
    assert(!strstr(status_frame, "private comment"));
    deneb_backend_status_state_t state;
    deneb_status_state_init(&state);
    char retained[128] = "";
    assert(!deneb_status_state_apply_json(&state, NULL, status_frame + 6, retained,
                                         sizeof(retained), NULL, 42));
    assert(!strcmp(state.job_warning, "G100 on line 3: outside the reviewed command set; "
                                      "2 lines outside the reviewed command set"));
    assert(!state.has_error && state.frame_light_pct == 90);
    assert(!strcmp(state.job_material, "PETG") && state.time_total == 7200);
    /* A smaller receiver still gets a complete status. Absent advice
     * clears the previous snapshot, including on mixed-version systems.
     * The run ID is the last optional field, so it gives way first. */
    assert(state.job_run && state.job_run == svc.status.job_run);
    int n = deneb_status_serialize_frame(&svc.status, status_frame, strlen(status_frame));
    assert(n > 0 && !strstr(status_frame, "jobRun") && strstr(status_frame, "\"jobMaterial\":\"PETG\""));
    n = deneb_status_serialize_frame(&svc.status, status_frame, (size_t)n);
    assert(n > 0 && !strstr(status_frame, "jobMaterial"));
    assert(!deneb_status_state_apply_json(&state, NULL, status_frame + 6, retained,
                                         sizeof(retained), NULL, 43));
    assert(!state.job_material[0] && !strcmp(state.job_warning, svc.status.job_warning));
    assert(state.frame_light_pct == 90 && state.time_total == 7200);
    n = deneb_status_serialize_frame(&svc.status, status_frame, (size_t)n);
    assert(n > 0 && status_frame[n - 1] == '}' && !strstr(status_frame, "jobWarning"));
    assert(!deneb_status_state_apply_json(&state, NULL, status_frame + 6, retained,
                                         sizeof(retained), NULL, 44));
    assert(!state.job_warning[0] && state.frame_light_pct == 90);
    assert(deneb_print_service_poll_job(&svc) >= 0);
    assert(svc.job_active && svc.flow.sent_count && svc.job_stream.line_number == 0);
    assert(svc.heater_wait.active && svc.status.bed_t_set == 40 && svc.status.head_t_set == 175);
    assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) == 1);
    assert(!strcmp(line, "G1 X1"));
    /* A writer after the first preparation command takes the Stop path.
     * Exercise the deferred cleanup, including its final acknowledgement. */
    int wire[2];
    assert(!pipe(wire));
    svc.serial.fd = wire[1];
    svc.serial_ready = 1;
    assert(open("sample.gcode", O_WRONLY | O_NONBLOCK) < 0 && errno == EAGAIN);
    assert(deneb_print_service_poll_job(&svc) < 0 && svc.abort_requested);
    assert(svc.status.error.code == DENEB_ERROR_JOB_UNREADABLE && !svc.status.fault);
    assert(!deneb_print_service_poll_job(&svc));
    assert(!svc.job_active && svc.job_stream.fd < 0 && !svc.heater_wait.active);
    assert(svc.abort_cleanup_pending);
    for (int i = 0; svc.abort_cleanup_pending && i < 32; ++i) {
        uint8_t resend = 0;
        while (deneb_flow_inflight(&svc.flow))
            assert(deneb_flow_handle_response(&svc.flow, "ok", &resend) == 1);
        assert(deneb_job_control_poll_abort_cleanup(&svc) >= 0);
    }
    assert(!svc.abort_cleanup_pending && svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(!svc.status.fault && svc.status.error.code == DENEB_ERROR_JOB_UNREADABLE);
    /* Only the plate question is between this and another start. */
    deneb_status_t stopped = svc.status;
    stopped.plate_id = 1;
    assert(!published_start_allowed(&stopped));
    stopped.plate_id = 0;
    assert(published_start_allowed(&stopped));
    char payload[4096];
    assert(deneb_status_serialize_payload(&svc.status, payload, sizeof(payload)) > 0);
    assert(strstr(payload, "\"denebErrorDetail\":\"print job lost write protection\""));
    assert(!strstr(payload, "jobWarning"));
    assert(!close(wire[0]));
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);

    /* The host's immediate cleanup reports the same cause. Starting a new
     * job clears it, and an operator Stop must not bring it back. */
    fixture(1);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(!finish_check() && deneb_print_service_poll_job(&svc) >= 0);
    assert(open("sample.gcode", O_WRONLY | O_NONBLOCK) < 0 && errno == EAGAIN);
    assert(deneb_print_service_poll_job(&svc) < 0 && svc.abort_requested);
    assert(!deneb_print_service_poll_job(&svc));
    assert(!svc.abort_cleanup_pending && svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(svc.status.error.code == DENEB_ERROR_JOB_UNREADABLE);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(!finish_check() && svc.status.error.code == DENEB_ERROR_NONE);
    assert(svc.job_active && svc.status.state == DENEB_PRINT_STATE_PREPARING);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply, sizeof(reply)));
    assert(!svc.job_active && svc.status.error.code == DENEB_ERROR_NONE);
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
}

static void check_snapshot(void)
{
    const char *job = "JOB<{\"file\":\"sample.gcode\"}";
    char frame[512], token[65], reply[256], line[64];
    deneb_print_job_file_metadata_t meta;
    long_fixture("G1 X2\n");
    int fd = open("sample.gcode", O_RDONLY);
    assert(fd >= 0 && deneb_print_job_review(fd, &meta, token) >= 0 && !close(fd));
    assert(deneb_command_format_reviewed_job("sample.gcode", token, frame, sizeof(frame)) > 0);
    lease_error = EACCES;
    refuse(frame);
    lease_error = EAGAIN;
    refuse(frame);
    lease_error = EOPNOTSUPP;
    change_review = 1; /* Alter the copy without changing the source stat. */
    refuse(job);
    assert(!change_review && svc.status.error.code == DENEB_ERROR_STORAGE);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)));
    assert(!finish_check() && svc.job_active && svc.job_stream.sealed);
    assert(pwrite(svc.job_stream.fd, "!", 1, 0) == -1 && errno == EPERM);
    assert(ftruncate(svc.job_stream.fd, 0) == -1 && errno == EPERM);
    long_fixture("G11\n");
    assert(deneb_gcode_stream_current(&svc.job_stream));
    assert(deneb_gcode_stream_protected(&svc.job_stream));
    assert(deneb_gcode_stream_end_prepare(&svc.job_stream));
    assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) == 1);
    assert(!strcmp(line, "G1 X1"));
    assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) == 1);
    assert(!strcmp(line, "G1 X2"));
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    refuse(job);
    assert(!strcmp(svc.status.error.detail, "unsupported G-code G11 on line 3"));
    fixture(1);
    refuse(frame);
    assert(!strcmp(svc.status.error.detail, "reviewed print file changed"));
    assert(!truncate("sample.gcode", 2 * 1024 * 1024 + 1));
    refuse(job);
    assert(strstr(svc.status.error.detail, "require file lease support"));
    assert(!svc.flow.sent_count);
    lease_error = 0;
}

#ifdef DENEB_IMAGE_STORAGE
static bool card_current = true;
extern bool storage_enroll;
int __wrap_deneb_sd_acquire_action(deneb_sd_lease_t *lease, bool enroll);
int __wrap_deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    bool job = storage_enroll; /* the material catalog is no job */
    int result = __wrap_deneb_sd_acquire_action(lease, false);
    storage_enroll = job;
    return result;
}
bool __wrap_deneb_sd_lease_current(const deneb_sd_lease_t *lease)
{
    return card_current && lease->volume >= 0;
}

static void check_saved_job(void)
{
    char name[128], path[256], published[256];
    assert(snprintf(name, sizeof(name), "Macro Lens %0110d.gcode", 1) == 127);
    /* A new upload may accept a first card, a saved start never does. */
    assert(storage_enroll);
    snprintf(path, sizeof(path), DENEB_PRINT_JOB_SPOOL_NAME "/%s", name);
    assert(!deneb_print_job_file_spool_path(name, published, sizeof(published)));
    assert(!mkdir(DENEB_PRINT_JOB_SPOOL_NAME, 0700));
    fixture(1);
    assert(!rename("sample.gcode", path));
    int fd = open(path, O_RDONLY);
    char frame[512], token[65], reply[256], line[64];
    deneb_print_job_file_metadata_t meta;
    assert(fd >= 0 && !deneb_print_job_review(fd, &meta, token) && !close(fd));
    assert(deneb_command_format_reviewed_job(published, token, frame, sizeof(frame)) > 0);
    assert(!rename(DENEB_PRINT_JOB_SPOOL_NAME, "moved"));
    assert(!symlink("moved", DENEB_PRINT_JOB_SPOOL_NAME));
    refuse(frame);
    assert(!unlink(DENEB_PRINT_JOB_SPOOL_NAME));
    assert(!rename("moved", DENEB_PRINT_JOB_SPOOL_NAME));
    card_current = false;
    refuse(frame);
    card_current = true;
    /* The panel gave up waiting, released the queue, and a Web USB copy
     * reserved it before this delivered start was dispatched. */
    int copy = deneb_pending_job_file_lock_empty_default();
    assert(copy >= 0);
    refuse(frame);
    assert(!close(copy));
    /* Dispatched first, the start wins and the copy sees a busy printer. */
    assert(!deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)));
    copy = deneb_pending_job_file_lock_empty_default();
    assert(copy >= 0 && deneb_printsvc_ipc_handle_frame(&svc, "CHECK_IDLE<{}", reply, sizeof(reply)) < 0);
    assert(!close(copy) && !unlink(DENEB_PENDING_JOB_PATH ".lock"));
    assert(!finish_check() && svc.job_active && !strcmp(svc.status.source, "SD"));
    assert(!storage_enroll);
    assert(!strcmp(svc.status.file, name) && !strcmp(svc.job_stream.path, published));
    char packet[4096], retained[128] = "";
    deneb_backend_status_state_t panel = {0};
    assert(deneb_status_serialize_payload(&svc.status, packet, sizeof(packet)) > 0);
    assert(!deneb_status_state_apply_json(&panel, NULL, packet, retained, sizeof(retained), NULL, 1));
    assert(!strcmp(panel.filename, name) && !strcmp(retained, name));
    deneb_status_filename_context_t ctx = deneb_status_state_filename_context(&panel);
    char display[128];
    deneb_status_payload_resolve_filename_value(panel.filename, 1, &ctx, &ctx,
        retained, sizeof(retained), display, sizeof(display));
    assert(!strcmp(display, name));
    assert(deneb_status_state_has_print_name(&panel, display));
    assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) == 1);
    assert(!strcmp(line, "M105"));
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    assert(!unlink(path) && !rmdir(DENEB_PRINT_JOB_SPOOL_NAME));
}
#endif

int main(void)
{
    char directory[] = "/tmp/deneb-reviewed-job-XXXXXX";
    assert(mkdtemp(directory) && !chdir(directory));
    deneb_print_service_init(&svc);
    check_plate();
    check_queued_upload();
    check_interrupted_upload();
    check_thumbnails();
    check_policy_retry(0);
    check_policy_retry(1);
    check_admission();
    check_snapshot();
#ifdef DENEB_IMAGE_STORAGE
    check_saved_job();
#endif
    fixture(1);
    int fd = open("sample.gcode", O_RDONLY);
    assert(fd >= 0 && !fstat(fd, &original));
    char frame[512], token[65], reply[256], line[64];
    deneb_print_job_file_metadata_t meta;
    assert(!deneb_print_job_review(fd, &meta, token) && meta.print_time_seconds == 42);
    assert(deneb_command_format_reviewed_job("sample.gcode", token, frame, sizeof(frame)) > 0);
    refuse("REVIEWED_JOB<{\"file\":\"sample.gcode\"}");
    refuse("REVIEWED_JOB<{\"file\":\"sample.gcode\",\"review\":\"invalid\"}");
    mask_times = 1;
    fixture(2);
    refuse(frame); /* Same inode, size and timestamps. */
    assert(!rename("sample.gcode", "old.gcode"));
    fixture(1);
    refuse(frame); /* New regular file with identical bytes. */
    assert(!unlink("sample.gcode") && !symlink("old.gcode", "sample.gcode"));
    refuse(frame);
    assert(!unlink("sample.gcode") && !mkfifo("sample.gcode", 0600));
    refuse(frame);
    assert(!unlink("sample.gcode") && !close(fd));

    mask_times = 0;
    /* The token ends at the metadata lookahead even for longer jobs. */
    FILE *large = fopen("sample.gcode", "w");
    assert(large && fprintf(large, "G1 X1\n;%*s\n", (int)DENEB_REVIEW_BYTES, "") > 0);
    assert(!fclose(large));
    fd = open("sample.gcode", O_RDONLY);
    assert(fd >= 0 && deneb_print_job_review(fd, &meta, token) >= 0 && !close(fd));
    assert(deneb_command_format_reviewed_job("sample.gcode", token, frame, sizeof(frame)) > 0);
    change_review = 1;
    refuse(frame);
    assert(!change_review && strstr(svc.status.error.detail, "reviewed print file changed"));
    assert(!svc.flow.sent_count && !svc.heater_wait.active);
    strcpy(svc.status.job_warning, "previous job");
    strcpy(svc.status.job_material, "PETG");
    assert(!deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)));
    assert(svc.job_check && !svc.status.job_warning[0] && !svc.status.job_material[0]);
    assert(!finish_check() && svc.job_active && !svc.status.job_material[0]);
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);

    fixture(3);
    fd = open("sample.gcode", O_RDONLY);
    assert(fd >= 0 && !deneb_print_job_review(fd, &meta, token));
    assert(deneb_command_format_reviewed_job("sample.gcode", token, frame, sizeof(frame)) > 0);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)));
    assert(!finish_check());
    assert(svc.job_active && svc.status.time_total == 42);
    assert(!strcmp(svc.status.source, "USB"));
    assert(strstr(svc.status.job_warning, "M105 on line 2:"));
    assert(!unlink("sample.gcode") && !close(fd));
    assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) == 1);
    assert(!strcmp(line, "M105"));
    deneb_print_service_close(&svc);
    assert(!unlink("old.gcode") && !chdir("/") && !rmdir(directory));
    return 0;
}
