/* SPDX-License-Identifier: MPL-2.0 */
/* A heater that stays short of its target ends the job, over the serial link.
 * So does a file that can no longer be read. */
#include "fake_connect.h"
#include "plate.h"
#include "status_state.h"

#include <fcntl.h>
#include <inttypes.h>
#include <sys/stat.h>

enum { MINUTE = 60000, STEP = 1000, LAST = 5 };
#define JOB_UUID "12345678-1234-4123-8123-123456789abc"

static const char path[] = "heat.gcode", settings[] = "settings";
static fake_connect_t f;
static deneb_print_service_t svc;
static deneb_backend_status_state_t seen;

/* What the touchscreen and the Web API read from the service. */
static const char *report(void)
{
    char frame[2048];
    static deneb_status_transition_t change;
    deneb_backend_status_state_t before = seen;
    assert(deneb_status_serialize_payload(&svc.status, frame, sizeof(frame)) > 0);
    assert(!deneb_status_state_apply_json(&seen, &before, frame, NULL, 0, NULL, 1));
    assert(!deneb_status_state_transition_from_pair(&change, &before, &seen));
    return change.completion_label;
}

static void start(const char *text, const char *targets)
{
    char frame[192], reply[256];
    FILE *file = fopen(path, "w");
    assert(file && fputs(text, file) >= 0 && !fclose(file));
    fake_start(&f, &svc);
    assert(!mkdir(settings, 0700) && deneb_plate_restore(&svc, settings));
    deneb_status_state_init(&seen);
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\",\"uuid\":\"" JOB_UUID "\"%s}", path, targets);
    assert(!fake_send(&svc, frame, reply, sizeof(reply)));
    (void)report();
}

static void stop(void)
{
    fake_stop(&f, &svc);
    (void)unlink("settings/plate-occupied");
    assert(!rmdir(settings) && !unlink(path));
}

static bool sent(const char *command)
{
    return fake_find(&f, 0, command) < f.count;
}

static void send_ok(const char *frame)
{
    char reply[256];
    assert(!fake_send(&svc, frame, reply, sizeof(reply)));
}

/* Print until the controller has this command. */
static void until(const char *command)
{
    for (int i = 0; i < 100 && !sent(command); ++i)
        fake_turn(&f, &svc, 50);
    assert(sent(command));
}

/* Print until the job waits for this heater. */
static void until_wait(int heater)
{
    const deneb_heater_wait_t *wait = &svc.heater_wait;
    for (int i = 0; i < 100 && !(wait->active && (heater ? wait->wait_bed : wait->wait_head)); ++i)
        fake_turn(&f, &svc, 50);
    assert(wait->active);
}

static void hold(long long ms, int state)
{
    for (; ms > 0; ms -= STEP) {
        fake_turn(&f, &svc, STEP);
        assert((int)svc.status.state == state);
    }
}

/* The normal Stop, then Idle with the reason. */
static void expect_reason(const char *key, const char *category, const char *detail)
{
    const char *result = "";
    for (int i = 0; i < 20 && svc.status.state != DENEB_PRINT_STATE_IDLE; ++i) {
        fake_turn(&f, &svc, STEP);
        const char *label = report();
        if (*label)
            result = label;
    }
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE && !svc.status.fault && !svc.job_active);
    assert(sent("M401") && !strcmp(f.log[f.count - 1], "M84"));
    assert(!f.target[0] && !f.target[1] && !sent("G1 X10 Y10"));
    assert(seen.has_error && !strcmp(seen.error_key, key) && !strcmp(seen.error_detail, detail));
    assert(!strcmp(seen.error_category, category) && !strcmp(result, key));

    /* The reason stays until the operator has looked at the plate. */
    char clear[64];
    assert(seen.plate_id && !deneb_status_state_print_start_allowed(&seen));
    snprintf(clear, sizeof(clear), "PLATE_CLEAR<{\"id\":\"%" PRIu64 "\"}", seen.plate_id);
    send_ok(clear);
    (void)report();
    assert(!seen.has_error && deneb_status_state_print_start_allowed(&seen) &&
           deneb_status_state_heater_allowed(&seen));
    stop();
}

static void expect_stop(const char *key, const char *detail)
{
    expect_reason(key, "heating", detail);
}

static void test_plate(void)
{
    start("M190 S110\nG1 X10 Y10\n", "");
    until_wait(FAKE_BED);
    f.current[FAKE_BED] = 108.5;
    hold(30 * MINUTE - 5 * STEP, DENEB_PRINT_STATE_PREPARING);
    expect_stop("bed_timeout", "build plate did not reach 110 C within 30 minutes");
}

static void test_nozzle(void)
{
    start("M109 S210\nG1 X10 Y10\n", "");
    until_wait(FAKE_NOZZLE);
    f.current[FAKE_NOZZLE] = 208.5;
    hold(3 * MINUTE - 5 * STEP, DENEB_PRINT_STATE_PREPARING);
    expect_stop("nozzle_timeout", "nozzle did not reach 210 C within 3 minutes");
}

/* Each wait has a time of its own, and the last one can still be in time. */
static void test_slow_heaters(void)
{
    start("M140 S110\nM104 S210\nM190 S110\nM109 S210\nM190 S110\nG1 X10 Y10\n", "");
    until_wait(FAKE_BED);
    f.current[FAKE_BED] = 60;
    hold(29 * MINUTE, DENEB_PRINT_STATE_PREPARING);
    f.current[FAKE_BED] = 110;
    until_wait(FAKE_NOZZLE);
    hold(3 * MINUTE - 10 * STEP, DENEB_PRINT_STATE_PREPARING);
    f.current[FAKE_BED] = 60;
    f.current[FAKE_NOZZLE] = 210;
    until_wait(FAKE_BED);
    hold(29 * MINUTE, DENEB_PRINT_STATE_PREPARING);
    assert(!sent("G1 X10 Y10"));
    f.current[FAKE_BED] = 110;
    until("G1 X10 Y10");
    stop();
}

/* Both targets come with the job: the nozzle's time starts after the plate's. */
static void test_job_targets(void)
{
    start("G1 X10 Y10\n", ",\"bedTset\":110,\"headTset\":210");
    until("G28 X Y Z");
    hold(20 * MINUTE, DENEB_PRINT_STATE_PREPARING);
    f.current[FAKE_BED] = 110;
    hold(3 * MINUTE - 5 * STEP, DENEB_PRINT_STATE_PREPARING);
    expect_stop("nozzle_timeout", "nozzle did not reach 210 C within 3 minutes");
}

/* Paused time is not heating time. Resume heats the nozzle again, and the
 * plate keeps what was left of its own 30 minutes. */
static void test_pause(bool warm)
{
    start("M104 S210\nM190 S110\nG1 X10 Y10\n", "");
    until_wait(FAKE_BED);
    f.current[FAKE_NOZZLE] = 210;
    f.current[FAKE_BED] = 60;
    hold(5 * MINUTE, DENEB_PRINT_STATE_PREPARING);
    send_ok("PAUSE<{}");
    for (int i = 0; i < 50 && svc.status.state != DENEB_PRINT_STATE_PAUSED; ++i)
        fake_turn(&f, &svc, STEP);
    f.current[FAKE_NOZZLE] = 30;
    hold(180 * MINUTE, DENEB_PRINT_STATE_PAUSED);
    send_ok("RESUME<{}");
    for (int i = 0; i < 60; ++i)
        fake_turn(&f, &svc, STEP);
    f.current[FAKE_NOZZLE] = 210;
    for (int i = 0; i < 23 * 60; ++i)
        fake_turn(&f, &svc, STEP);
    assert(svc.job_active && !svc.status.fault && !sent("G1 X10 Y10"));
    if (warm) {
        f.current[FAKE_BED] = 110;
        for (int i = 0; i < 20 && !sent("G1 X10 Y10"); ++i)
            fake_turn(&f, &svc, STEP);
        assert(sent("G1 X10 Y10"));
        stop();
        return;
    }
    for (int i = 0; i < 90 && svc.job_active; ++i)
        fake_turn(&f, &svc, STEP);
    expect_stop("bed_timeout", "build plate did not reach 110 C within 30 minutes");
}

/* A plate that is ready costs nothing while Resume heats the nozzle. */
static void test_resume_dip(void)
{
    start("M104 S210\nM190 S110\nG1 X10 Y10\n", "");
    until_wait(FAKE_BED);
    f.current[FAKE_NOZZLE] = 210;
    f.current[FAKE_BED] = 60;
    hold(30 * MINUTE - 30 * STEP, DENEB_PRINT_STATE_PREPARING);
    send_ok("PAUSE<{}");
    for (int i = 0; i < 50 && svc.status.state != DENEB_PRINT_STATE_PAUSED; ++i)
        fake_turn(&f, &svc, STEP);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED);
    f.current[FAKE_NOZZLE] = 30;
    send_ok("RESUME<{}");
    for (int i = 0; i < 80; ++i) {
        f.current[FAKE_BED] = i < 5 || (i >= 65 && i < 70) ? 108.5 : 110;
        fake_turn(&f, &svc, STEP);
        assert(svc.job_active && !svc.abort_requested && !svc.status.fault);
    }
    f.current[FAKE_NOZZLE] = 210;
    until("G1 X10 Y10");
    stop();
}

/* Resume has its own limit for the nozzle, and it names the nozzle too. */
static void resume_until_late(double reached, int turns)
{
    start("M109 S210\nG1 X1 Y1\nM400\nG1 X2 Y2\nM400\nG1 X3 Y3\nM400\nG1 X10 Y10\n", "");
    until_wait(FAKE_NOZZLE);
    f.current[FAKE_NOZZLE] = 210;
    until("G1 X1 Y1");
    send_ok("PAUSE<{}");
    for (int i = 0; i < 50 && svc.status.state != DENEB_PRINT_STATE_PAUSED; ++i)
        fake_turn(&f, &svc, STEP);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED);
    f.current[FAKE_NOZZLE] = 30;
    /* The time of Resume decides when the readings come. */
    while (turns-- > 0)
        fake_turn(&f, &svc, STEP / 4);
    send_ok("RESUME<{}");
    f.current[FAKE_NOZZLE] = reached;
    hold(10 * MINUTE - LAST * STEP, DENEB_PRINT_STATE_PREPARING);
}

static void test_resume_nozzle(double reached)
{
    resume_until_late(reached, 0);
    expect_stop("nozzle_timeout", "nozzle did not reach 210 C within 10 minutes");
}

/* A nozzle that gets hot in the last seconds, or a controller that loses the
 * target then: the reason follows the last reading that the service has, also
 * one that arrives when the time is up. */
static void test_resume_last_reading(bool loses_target)
{
    unsigned cold = 0, unconfirmed = 0, resumed = 0;
    for (int turn = 0; turn < 8 * (LAST + 1); ++turn) {
        int late = turn / 8;
        resume_until_late(30, turn % 8);
        for (int i = 0; i < 2 * LAST && svc.status.state == DENEB_PRINT_STATE_PREPARING; ++i) {
            if (i == late && loses_target)
                f.target[FAKE_NOZZLE] = 0;
            else if (i == late)
                f.current[FAKE_NOZZLE] = 210;
            fake_turn(&f, &svc, STEP);
        }
        bool stopped = svc.status.state == DENEB_PRINT_STATE_ABORTING;
        assert(stopped == (svc.status.head_t_cur < 209 && svc.status.head_report_target > 209));
        cold += stopped;
        unconfirmed += svc.status.state == DENEB_PRINT_STATE_ERROR;
        resumed += svc.status.state == DENEB_PRINT_STATE_PRINTING;
        stop();
    }
    assert(cold && unconfirmed && !resumed == loses_target);
    assert(cold + unconfirmed + resumed == 8 * (LAST + 1));
}

/* A USB drive that is pulled out in the middle of a print. The service has read
 * ahead, so the print goes on until the next block of the file. */
static void test_lost_file(void)
{
    static char text[200000];
    size_t used = (size_t)sprintf(text, "M140 S60\nM109 S210\n");
    for (int x = 1; used < sizeof(text) - 1100; ++x)
        used += (size_t)sprintf(text + used, "G1 X%d Y20\n;%01000d\n", x, 0);
    strcpy(text + used, "G1 X10 Y10\n");
    start(text, "");
    /* The check of a longer file takes real time. */
    for (int i = 0; i < 10000 && svc.job_check; ++i) {
        usleep(1000);
        fake_turn(&f, &svc, 0);
    }
    until_wait(FAKE_NOZZLE);
    f.current[FAKE_NOZZLE] = 210;
    until("G1 X5 Y20");
    assert(svc.status.state == DENEB_PRINT_STATE_PRINTING && f.target[FAKE_NOZZLE] == 210);

    int gone = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(gone >= 0 && dup2(gone, svc.job_stream.fd) == svc.job_stream.fd && !close(gone));
    for (int i = 0; i < 20000 && svc.status.state == DENEB_PRINT_STATE_PRINTING; ++i)
        fake_turn(&f, &svc, 50);
    assert(svc.status.state == DENEB_PRINT_STATE_ABORTING);
    assert(sent("G1 X50 Y20") && !sent("G1 X100 Y20"));
    expect_reason("job_unreadable", "storage", "job stream read failed");
}

int main(void)
{
    char dir[] = "./heat-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    test_plate();
    test_nozzle();
    test_slow_heaters();
    test_job_targets();
    test_pause(true);
    test_pause(false);
    test_resume_dip();
    test_resume_nozzle(30);
    test_resume_nozzle(208.5);
    test_resume_last_reading(false);
    test_resume_last_reading(true);
    test_lost_file();
    assert(!chdir("..") && !rmdir(dir));
    return 0;
}
