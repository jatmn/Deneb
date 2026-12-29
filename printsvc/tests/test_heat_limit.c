/* SPDX-License-Identifier: MPL-2.0 */
/* A heater that stays short of its target ends the job, over the serial link.
 * So does a file that can no longer be read. */
#include "fake_connect.h"
#include "plate.h"

enum { MINUTE = 60000, STEP = 1000, LAST = 5 };
#define JOB_UUID "12345678-1234-4123-8123-123456789abc"

static const char path[] = "heat.gcode", settings[] = "settings";
static deneb_backend_status_state_t seen;

/* What the touchscreen and the Web API read from the service. */
FIXTURE_MEASUREMENT(const char *report(void),
    static deneb_status_transition_t change,
    fake_observe(&svc, &seen, &change),
    change.completion_label)

FIXTURE_SEQUENCE(void start(const char *text, const char *targets), text && targets,
    char frame[192],
    put(path, text);
    fake_start();
    CHECK_THEN(!mkdir(settings, 0700) && deneb_plate_restore(&svc, settings), deneb_status_state_init(&seen));
    fake_send_ok(&svc, fixture_format(frame, "JOB<{\"file\":\"%s\",\"uuid\":\"" JOB_UUID "\"%s}", path, targets));
    assert(!*report()))

FIXTURE_SEQUENCE(void stop(void), fake_link_open(),
    fake_stop(),
    (void)unlink("settings/plate-occupied");
    assert(!rmdir(settings) && !unlink(path)))

/* Print until the controller has this command. */
FIXTURE_ACTION(void until(const char *command), command,
    EXPECT_AFTER(STEP_WHILE(100, !fake_sent(&f, command), fake_turn(50)), fake_sent(&f, command)))

/* Print until the job waits for this heater. */
FIXTURE_SEQUENCE(void until_wait(int heater), heater == FAKE_BED || heater == FAKE_NOZZLE,
    const deneb_heater_wait_t *wait = &svc.heater_wait,
    STEP_WHILE(100, !(wait->active && (heater == FAKE_BED ? wait->wait_bed : wait->wait_head)), fake_turn(50));
    assert(wait->active && (heater == FAKE_BED ? wait->wait_bed : wait->wait_head)))

FIXTURE_SEQUENCE(void start_and_wait(int heater, const char *text), text,
    start(text, ""),
    until_wait(heater))

FIXTURE_ACTION(void hold(long long ms, int state), ms > 0 && ms % STEP == 0 && ms / STEP <= INT_MAX,
    RUN_STEPS(ms / STEP, EXPECT_AFTER(fake_turn(STEP), (int)svc.status.state == state)))

/* The normal Stop, then Idle with the reason. */
FIXTURE_SEQUENCE(void expect_reason(const char *key, const char *category, const char *detail),
    key && category && detail,
    const char *result = "",
    for (int i = 0; i < 20 && svc.status.state != DENEB_PRINT_STATE_IDLE; ++i) {
        fake_turn(STEP);
        const char *label = report();
        if (*label)
            result = label;
    }
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE && !svc.status.fault && !svc.job_active);
    assert(fake_sent(&f, "M401") && !strcmp(fake_last(), "M84"));
    assert(!f.target[0] && !f.target[1] && !fake_sent(&f, "G1 X10 Y10"));
    assert(seen.has_error && !strcmp(seen.error_key, key) && !strcmp(seen.error_detail, detail));
    assert(!strcmp(seen.error_category, category) && !strcmp(result, key));

    /* The reason stays until the operator has looked at the plate. */
    char clear[64];
    assert(seen.plate_id && !deneb_status_state_print_start_allowed(&seen));
    fake_send_ok(&svc, fixture_format(clear, "PLATE_CLEAR<{\"id\":\"%" PRIu64 "\"}", seen.plate_id));
    assert(!*report());
    assert(!seen.has_error && deneb_status_state_print_start_allowed(&seen) &&
           deneb_status_state_heater_allowed(&seen));
    stop())

FIXTURE_ACTION(void expect_cold_heater(int heater), heater == FAKE_BED || heater == FAKE_NOZZLE,
    if (heater == FAKE_BED)
        expect_reason("bed_timeout", "heating", "build plate did not reach 110 C within 30 minutes");
    else
        expect_reason("nozzle_timeout", "heating", "nozzle did not reach 210 C within 3 minutes"))

FIXTURE_SEQUENCE(void test_cold_heater(int heater), heater == FAKE_BED || heater == FAKE_NOZZLE,
    bool bed = heater == FAKE_BED,
    start_and_wait(heater, bed ? "M190 S110\nG1 X10 Y10\n" : "M109 S210\nG1 X10 Y10\n");
    f.current[heater] = bed ? 108.5 : 208.5;
    hold((bed ? 30 : 3) * MINUTE - 5 * STEP, DENEB_PRINT_STATE_PREPARING);
    expect_cold_heater(heater))

/* Each wait has a time of its own, and the last one can still be in time. */
static void test_slow_heaters(void)
{
    start_and_wait(FAKE_BED, "M140 S110\nM104 S210\nM190 S110\nM109 S210\nM190 S110\nG1 X10 Y10\n");
    DRIVE_VALUE(f.current[FAKE_BED], 60, hold(29 * MINUTE, DENEB_PRINT_STATE_PREPARING));
    DRIVE_VALUE(f.current[FAKE_BED], 110, until_wait(FAKE_NOZZLE));
    hold(3 * MINUTE - 10 * STEP, DENEB_PRINT_STATE_PREPARING);
    DRIVE_PAIR(f.current[FAKE_BED], 60, f.current[FAKE_NOZZLE], 210, until_wait(FAKE_BED));
    EXPECT_AFTER(hold(29 * MINUTE, DENEB_PRINT_STATE_PREPARING), !fake_sent(&f, "G1 X10 Y10"));
    DRIVE_VALUE(f.current[FAKE_BED], 110, until("G1 X10 Y10"));
    stop();
}

/* Both targets come with the job: the nozzle's time starts after the plate's. */
static void test_job_targets(void)
{
    start("G1 X10 Y10\n", ",\"bedTset\":110,\"headTset\":210");
    until("G28 X Y Z");
    hold(20 * MINUTE, DENEB_PRINT_STATE_PREPARING);
    DRIVE_VALUE(f.current[FAKE_BED], 110, hold(3 * MINUTE - 5 * STEP, DENEB_PRINT_STATE_PREPARING));
    expect_cold_heater(FAKE_NOZZLE);
}

FIXTURE_SEQUENCE(void pause_and_cool(void), fake_link_open(),
    fake_send_ok(&svc, "PAUSE<{}"),
    STEP_WHILE(50, svc.status.state != DENEB_PRINT_STATE_PAUSED, fake_turn(STEP));
    CHECK_THEN(svc.status.state == DENEB_PRINT_STATE_PAUSED, f.current[FAKE_NOZZLE] = 30))

FIXTURE_SEQUENCE(void pause_bed_wait(long long elapsed), elapsed > 0,
    start_and_wait(FAKE_BED, "M104 S210\nM190 S110\nG1 X10 Y10\n"),
    f.current[FAKE_NOZZLE] = 210;
    DRIVE_VALUE(f.current[FAKE_BED], 60, hold(elapsed, DENEB_PRINT_STATE_PREPARING));
    pause_and_cool())

/* Paused time is not heating time. Resume heats the nozzle again, and the
 * plate keeps what was left of its own 30 minutes. */
static void test_pause(bool warm)
{
    pause_bed_wait(5 * MINUTE);
    hold(180 * MINUTE, DENEB_PRINT_STATE_PAUSED);
    fake_send_ok(&svc, "RESUME<{}");
    RUN_STEPS(60, fake_turn(STEP));
    DRIVE_VALUE(f.current[FAKE_NOZZLE], 210, RUN_STEPS(23 * 60, fake_turn(STEP)));
    assert(svc.job_active && !svc.status.fault && !fake_sent(&f, "G1 X10 Y10"));
    if (warm) {
        f.current[FAKE_BED] = 110;
        EXPECT_AFTER(STEP_WHILE(20, !fake_sent(&f, "G1 X10 Y10"), fake_turn(STEP)),
                     fake_sent(&f, "G1 X10 Y10"));
        stop();
        return;
    }
    STEP_WHILE(90, svc.job_active, fake_turn(STEP));
    expect_cold_heater(FAKE_BED);
}

/* A plate that is ready costs nothing while Resume heats the nozzle. */
static void test_resume_dip(void)
{
    pause_bed_wait(30 * MINUTE - 30 * STEP);
    fake_send_ok(&svc, "RESUME<{}");
    for (int i = 0; i < 80; ++i) {
        f.current[FAKE_BED] = i < 5 || (i >= 65 && i < 70) ? 108.5 : 110;
        EXPECT_AFTER(fake_turn(STEP), svc.job_active && !svc.abort_requested && !svc.status.fault);
    }
    DRIVE_VALUE(f.current[FAKE_NOZZLE], 210, until("G1 X10 Y10"));
    stop();
}

/* Resume has its own limit for the nozzle, and it names the nozzle too. */
FIXTURE_SEQUENCE(void resume_until_late(double reached, int turns), isfinite(reached) && turns >= 0,
    start_and_wait(FAKE_NOZZLE, "M109 S210\nG1 X1 Y1\nM400\nG1 X2 Y2\nM400\nG1 X3 Y3\nM400\nG1 X10 Y10\n"),
    DRIVE_VALUE(f.current[FAKE_NOZZLE], 210, until("G1 X1 Y1"));
    pause_and_cool();
    /* The time of Resume decides when the readings come. */
    RUN_STEPS(turns, fake_turn(STEP / 4));
    fake_send_ok(&svc, "RESUME<{}");
    DRIVE_VALUE(f.current[FAKE_NOZZLE], reached, hold(10 * MINUTE - LAST * STEP, DENEB_PRINT_STATE_PREPARING)))

FIXTURE_SEQUENCE(void test_resume_nozzle(double reached), isfinite(reached),
    resume_until_late(reached, 0),
    expect_reason("nozzle_timeout", "heating", "nozzle did not reach 210 C within 10 minutes"))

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
            else SAMPLE_WHEN(i == late, f.current[FAKE_NOZZLE], 210);
            fake_turn(STEP);
        }
        bool stopped = svc.status.state == DENEB_PRINT_STATE_ABORTING;
        CHECK_THEN(stopped == (svc.status.head_t_cur < 209 && svc.status.head_report_target > 209), cold += stopped);
        unconfirmed += svc.status.state == DENEB_PRINT_STATE_ERROR;
        ADVANCE_THEN(resumed, svc.status.state == DENEB_PRINT_STATE_PRINTING, stop());
    }
    EXPECT_FLAG(cold && unconfirmed && !resumed == loses_target, true, cold + unconfirmed + resumed == 8 * (LAST + 1));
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
        fake_turn(0);
    }
    until_wait(FAKE_NOZZLE);
    f.current[FAKE_NOZZLE] = 210;
    EXPECT_AFTER(until("G1 X5 Y20"), svc.status.state == DENEB_PRINT_STATE_PRINTING && f.target[FAKE_NOZZLE] == 210);

    replace_fixture_fd(open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC), svc.job_stream.fd);
    STEP_WHILE(20000, svc.status.state == DENEB_PRINT_STATE_PRINTING, fake_turn(50));
    EXPECT_RESULT(svc.status.state, DENEB_PRINT_STATE_ABORTING,
                  fake_sent(&f, "G1 X50 Y20") && !fake_sent(&f, "G1 X100 Y20"));
    expect_reason("job_unreadable", "storage", "job stream read failed");
}

int main(void)
{
    char *dir = fixture_workdir("./heat");
    test_cold_heater(FAKE_BED);
    test_cold_heater(FAKE_NOZZLE);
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
    return finish_workdir("..", dir, NULL);
}
