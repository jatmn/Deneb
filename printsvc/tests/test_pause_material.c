/* SPDX-License-Identifier: MPL-2.0 */
/* A material change while a print is paused, over the serial link. The measure
 * is the same job with the same pause and no change: the controller has to get
 * the same commands from Resume on, and to be in the same state before it. */
#include "fake_connect.h"
#include "command_format.h"
#include "manual_request.h"
#include "material_workflow.h"
#include "plate.h"
#include "print_profile.h"
#include "status_state.h"

#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <signal.h>
#include <sys/stat.h>

static const char path[] = "change.gcode", settings[] = "change-settings";
#define UUID "12345678-1234-4123-8123-123456789abc"
#define HEAT "M140 S60\nM109 S210\n"
#define UNREADABLE "unreadable"

static fake_connect_t f;
static deneb_print_service_t svc;
static char reply[256];
static bool changing; /* since the first Set, until the change has ended */
static bool opened;   /* from there on until Resume: it can hold anything now */
static bool broken;   /* the nozzle no longer heats */
static size_t first;  /* command of this job in the log */

/* The nozzle needs some time to heat and longer to cool. */
static void turn(long long ms)
{
    double fed = f.fed;
    fake_turn(&f, &svc, ms);
    double aim = f.target[0] > 0 ? f.target[0] : 24, step = f.target[0] > 0 ? ms * 0.1 : ms * 0.002;
    if (!broken)
        f.current[0] = f.current[0] < aim ? fmin(f.current[0] + step, aim) : fmax(f.current[0] - step, aim);
    if (f.target[1] > 0)
        f.current[1] = f.target[1];
    /* Filament moves only in front of the lowered plate. */
    if (changing && f.fed != fed)
        assert(f.at[FAKE_X] == 105 && f.at[FAKE_Y] == 0 && f.at[FAKE_Z] == 205);
    /* The record of the print follows these, and stays as long as they do. */
    if (changing && svc.job_active && !svc.status.fault &&
        svc.status.state != DENEB_PRINT_STATE_ABORTING)
        assert(deneb_status_has_active_print(&svc.status) && !strcmp(svc.status.uuid, UUID) &&
               !strcmp(svc.status.file, path));
}

#define RUN_UNTIL(condition, ms) do { \
    for (int turns_ = 0; !(condition); turn(ms)) { \
        if (++turns_ > 9000) { \
            fprintf(stderr, "line %d: state %d, stage %d, last \"%s\", %s\n", __LINE__, \
                    (int)svc.status.state, (int)svc.park.stage, \
                    f.count ? f.log[f.count - 1] : "", svc.status.error.detail); \
            abort(); \
        } \
    } \
} while (0)

/* The settings as uci shows them: which material can still be in the nozzle.
 * It is empty while the selected one counts as loaded, and "unreadable" if the
 * settings do not answer. */
static void write_settings(const char *older)
{
    FILE *uci = fopen("uci", "w");
    assert(uci && fprintf(uci, "#!/bin/sh\n[ \"$2\" != show ] || echo \""
                          DENEB_PROFILE_NOZZLE_MATERIAL_KEY "='%s'\"\nexit %d\n", older,
                          !strcmp(older, UNREADABLE)) > 0);
    assert(!fclose(uci) && !chmod("uci", 0700));
}

/* The touchscreen records a load or an unload before it asks for one. */
static void record_change(void)
{
    write_settings(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
}

static int submit(const char *frame)
{
    return fake_send(&svc, frame, reply, sizeof(reply));
}

static int action(const char *name, int target)
{
    char payload[128], frame[160];
    fake_now_ms++; /* every request has its own time */
    assert(!deneb_material_payload(payload, sizeof(payload), name, target,
                                   (int)svc.status.head_t_set, deneb_manual_request_now()));
    assert(deneb_command_format_raw(DENEB_COMMAND_VERB_MACRO, payload, frame, sizeof(frame)) > 0);
    return submit(frame);
}

static int cancel(void)
{
    char frame[96];
    snprintf(frame, sizeof(frame), "CANCEL_MANUAL<{\"operation\":\"%" PRIu64 "\"}",
             svc.status.manual_id);
    return submit(frame);
}

static void print(const char *job)
{
    char frame[192];
    FILE *file = fopen(path, "w");
    assert(file && fputs(job, file) >= 0 && !fclose(file));
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\",\"uuid\":\"" UUID "\"}", path);
    first = f.count;
    assert(!submit(frame));
    changing = opened = false;
}

/* The next job, after somebody has cleared the plate */
static void print_next(const char *job)
{
    assert(deneb_plate_clear(&svc, svc.status.plate_id));
    print(job);
}

static void start(const char *job)
{
    fake_start(&f, &svc);
    assert(!mkdir(settings, 0700) && deneb_plate_restore(&svc, settings));
    print(job);
}

static void end(void)
{
    fake_stop(&f, &svc);
    (void)unlink("change-settings/plate-occupied");
    assert(!rmdir(settings) && !unlink(path));
}

/* Nothing goes out for a refused command. */
static void refused(int result, const char *reason)
{
    size_t count = f.count;
    unsigned sent = svc.flow.sent_count;
    if (result != -1 || !strstr(reply, reason)) {
        fprintf(stderr, "expected \"%s\": %s\n", reason, reply);
        abort();
    }
    assert(svc.flow.sent_count == sent && f.count == count);
}

/* All clients can tell whether Resume waits for the change to end, or for the
 * person to say what is loaded. */
static void no_resume(const char *reason, int result)
{
    deneb_print_state_t state = svc.status.state;
    refused(submit("RESUME<{}"), reason);
    assert(deneb_command_reply_result(reply, strlen(reply)) == result);
    assert(svc.status.state == state);
}

static void held_back(const char *reason, int result)
{
    no_resume(reason, result);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED && !svc.status.head_t_set);
}

/* Print until the controller has this line, then pause. */
static void pause_after(const char *line)
{
    RUN_UNTIL(fake_find(&f, first, line) < f.count, 20);
    assert(!submit("PAUSE<{}"));
    no_resume("pause/resume already pending", -1);
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED, 50);
    assert(!f.target[0] && f.target[1] == 60);
}

static void wait_minutes(int minutes)
{
    for (int i = 0; i < minutes * 60; ++i)
        turn(1000);
}

static bool idle_change(void)
{
    return svc.status.manual_state != DENEB_MANUAL_RUNNING && !svc.pause_position_probe_pending;
}

static void open_change(int target)
{
    assert(!action("set", target));
    changing = opened = true;
}

static void heat(int target)
{
    open_change(target);
    RUN_UNTIL(idle_change() && deneb_status_material_sample_ready(&svc.status), 50);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED && f.target[0] == target);
}

static void move(const char *name)
{
    assert(!action(name, (int)svc.status.head_t_set));
    RUN_UNTIL(idle_change(), 500);
    assert(svc.status.manual_state == DENEB_MANUAL_COMPLETE);
}

/* The change has ended: paused, cold, and the plate still warm. */
static void check_ended(void)
{
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED && !svc.status.fault);
    assert(svc.park.stage == DENEB_PARK_PARKED && svc.job_active);
    assert(!f.target[0] && !svc.status.head_t_set && f.target[1] == 60);
    changing = false;
}


/* The settings never count the material as loaded here. That holds back Resume
 * after a change, until somebody confirms it, and only then. */
static void resume(void)
{
    if (opened) {
        held_back("loaded material not confirmed", DENEB_COMMAND_MATERIAL);
        write_settings("");
    }
    if (submit("RESUME<{}")) {
        fprintf(stderr, "%s\n", reply);
        abort();
    }
    no_resume("pause/resume already pending", -1);
    record_change();
    opened = false;
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PRINTING, 50);
}

/* The feeder limit that the controller has after so many commands */
static double limit_at(size_t count)
{
    double limit = 45;
    for (size_t i = 0; i < count; ++i)
        if (!strncmp(f.log[i], "M203", 4))
            (void)fake_word(f.log[i], 'E', &limit);
    return limit;
}

typedef struct {
    double e, flow, limit, back; /* back: from the tip of the nozzle to the filament */
    bool relative, relative_e;
} held_t;

static double tip;    /* where the filament has filled the nozzle */
static held_t before; /* as Pause left it */

static held_t held(void)
{
    return (held_t){f.pos[FAKE_E], f.flow, limit_at(f.count), tip - f.fed, f.relative, f.relative_e};
}

static void same(held_t a, held_t b)
{
    assert(fabs(a.e - b.e) < 0.001 && a.flow == b.flow && a.limit == b.limit);
    assert(fabs(a.back - b.back) < 0.001);
    assert(a.relative == b.relative && a.relative_e == b.relative_e);
}

/* The job has printed, so the filament had filled the nozzle before the pause. */
static void park_after(const char *line)
{
    pause_after(line);
    tip = f.fed + svc.flow.position.pulled_back * (100 + f.flow) / 100;
    before = held();
}

static bool reported(const char *field)
{
    char frame[2048];
    assert(deneb_status_serialize_payload(&svc.status, frame, sizeof(frame)) > 0);
    return strstr(frame, field);
}

typedef enum { NO_CHANGE, RUN_OUT, WHOLE, EARLY, TWICE, ONLY_HEAT } change_t;

static void change(change_t kind)
{
    if (kind == NO_CHANGE)
        return;
    for (int i = 0; i < (kind == TWICE ? 2 : 1); ++i) {
        heat(i ? 240 : 215);
        if (kind == ONLY_HEAT) {
            assert(!action("set", 0));
            RUN_UNTIL(idle_change(), 50);
            break;
        }
        if (kind != RUN_OUT) {
            move("unload");
            assert(f.fed < tip - 350 && svc.status.head_t_set > 0);
            /* A client that connects now has to know, before the change ends. */
            assert(svc.park.stage == DENEB_PARK_CHANGING && reported("\"needsLoad\":true"));
        }
        /* The person pushes the new filament in up to the nozzle. */
        double fed = f.fed;
        assert(!action("load", (int)svc.status.head_t_set));
        if (kind == EARLY) {
            RUN_UNTIL(svc.status.material_phase == DENEB_MATERIAL_PHASE_FEED, 50);
            for (int s = 0; s < 40; ++s)
                turn(500);
            f.cut = 158; /* so much of the 180 mm is still to come */
            assert(!action("finish", (int)svc.status.head_t_set));
            RUN_UNTIL(f.fed == fed + 180 || !strcmp(f.log[f.count - 1], "M401"), 20);
            f.cut = 0;
        } else {
            RUN_UNTIL(f.fed == fed + 180, 50);
            assert(reported("\"needsLoad\":true"));
        }
        tip = f.fed;
        RUN_UNTIL(svc.park.stage == DENEB_PARK_CLOSING, 500);
        assert(!reported("needsLoad"));
        no_resume("material change in progress", DENEB_COMMAND_CHANGING);
        RUN_UNTIL(idle_change(), 500);
        assert(svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    }
    check_ended();
    assert(f.at[FAKE_X] == 105 && f.at[FAKE_Y] == 0 && f.at[FAKE_Z] == 205);
    same(held(), before);
}

static char rest[2][1024][64]; /* all commands from Resume on */
static size_t rests[2];

/* Run the job with one pause, and another one near its end. */
static void run(const char *job, const char *line, change_t kind, int slot)
{
    start(job);
    park_after(line);
    change(kind);
    size_t from = f.count;
    resume();
    pause_after("G0 X77");
    double z = f.at[FAKE_Z];
    assert(f.at[FAKE_X] == 5 && f.at[FAKE_Y] == 10 && z < 30); /* it parks again */
    resume();
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE && !svc.finish_cleanup_pending, 50);
    rests[slot] = f.count - from;
    memcpy(rest[slot], f.log + from, rests[slot] * sizeof(rest[slot][0]));
    end();
}

static void same_rest(void)
{
    assert(rests[0] == rests[1]);
    for (size_t i = 0; i < rests[0]; ++i)
        assert(!strcmp(rest[0][i], rest[1][i]));
}

static void test_same_print(void)
{
#define MORE(e) "G1 X90 Y20 E" e "1\nG0 X77\nG1 X80 Y30 E" e "2\nG1 X90 Y40 E" e "3\n"
    static const struct { const char *job, *line; } jobs[] = {
        {HEAT "M82\nG0 X90 Y90 Z0.2 F9000\nG1 X100 E5 F1500\nG1 X110 E10\n" MORE("1"), "G1 X110 E10"},
        /* Relative extrusion, a slower feeder and another flow */
        {HEAT "M83\nM203 E30\nG0 X90 Y90 Z0.2 F9000\nM221 S85\nG1 X100 E5 F1500\nG1 X110 E5\n"
         MORE("."), "G1 X110 E5"},
        /* The print itself has pulled the filament back at the pause. */
        {HEAT "M82\nG0 X90 Y90 Z0.2 F9000\nG1 X100 E5 F1500\nG1 E-1.5 F2700\nG0 X120\nG0 X60\n"
         "G1 E5\n" MORE("1"), "G0 X120"},
        /* The flow changes after a retract. */
        {HEAT "M82\nG0 X90 Y90 Z0.2 F9000\nG1 X100 E5 F1500\nG1 E-1.5 F2700\nM221 S120\nG1 E5\n"
         "G1 X110 E10 F1500\nG1 X120 E11\n" MORE("1"), "G1 X110 E10 F1500"},
        /* All moves relative */
        {HEAT "G0 X50 Y90 Z0.2 F9000\nG91\nG1 X10 E5 F1500\nG1 X1.5 E5\nG90\nM82\nG92 E0\n"
         MORE("1"), "G1 X1.5 E5"},
    };
    for (size_t j = 0; j < sizeof(jobs) / sizeof(*jobs); ++j) {
        run(jobs[j].job, jobs[j].line, NO_CHANGE, 0);
        for (change_t kind = RUN_OUT; kind <= ONLY_HEAT; ++kind) {
            run(jobs[j].job, jobs[j].line, kind, 1);
            same_rest();
        }
    }
}

/* What the touchscreen reads from the same report */
static deneb_backend_status_state_t seen(void)
{
    char frame[2048];
    deneb_backend_status_state_t state, before;
    deneb_status_state_init(&before);
    state = before;
    assert(deneb_status_serialize_payload(&svc.status, frame, sizeof(frame)) > 0);
    assert(!deneb_status_state_apply_json(&state, &before, frame, NULL, 0, NULL, 1));
    return state;
}

#define JOB HEAT "M82\nG0 X90 Y90 Z0.2 F9000\nG1 X100 E5 F1500\nG1 X110 E10\n" MORE("1")

static void test_refused(void)
{
    static const char *const raw[] = {"M104 S215", "G28", "G1 E5 F60", "M221 S100", "M400"};
    char frame[64];
    start(JOB);
    RUN_UNTIL(fake_find(&f, 0, "G1 X110 E10") < f.count, 20);
    refused(action("set", 215), "busy");
    pause_after("G1 X110 E10");
    assert(reported("\"changeTarget\":210") && !reported("needsLoad"));
    assert(seen().is_paused && seen().change_target == 210 && !seen().needs_load);
    refused(action("set", 209), "target below the one of the print");
    refused(action("load", 0), "material action unavailable");
    refused(action("feed", 0), "material action unavailable");
    for (int hot = 0; hot < 2; ++hot) {
        for (size_t i = 0; i < sizeof(raw) / sizeof(*raw); ++i) {
            snprintf(frame, sizeof(frame), "GCODE<[\"%s\"]", raw[i]);
            refused(submit(frame), "");
            assert(!strstr(reply, "bad command"));
        }
        if (!hot)
            heat(210);
    }
    refused(action("feed", 210), "material action unavailable");
    refused(action("retract", 210), "material action unavailable");
    refused(action("set", 205), "target below the one of the print");
    no_resume("material change in progress", DENEB_COMMAND_CHANGING);
    assert(!submit("PAUSE<{}") && svc.park.stage == DENEB_PARK_CHANGING);
    assert(!action("set", 0));
    no_resume("material change in progress", DENEB_COMMAND_CHANGING);
    RUN_UNTIL(idle_change(), 50);
    check_ended();
    resume();
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE && !svc.finish_cleanup_pending, 50);
    /* The part is still on the plate, and only a pause knows where the head is. */
    refused(action("set", 215), "build plate not confirmed clear");
    end();

    /* Without a park the head can be over the part. Pause also holds in place at
     * a low flow, and after it until the job ends. */
    static const char *const holds[] = {"M206 Z1", "M221 S0", "M221 S0\nM221 S100"};
    for (size_t i = 0; i < sizeof(holds) / sizeof(*holds); ++i) {
        char job[256];
        snprintf(job, sizeof(job), HEAT "M82\nG0 X90 Y90 Z0.2 F9000\nG1 X100 E5 F1500\n%s\n"
                 "G1 X110 E10\nG0 X77\n", holds[i]);
        start(job);
        pause_after("G1 X110 E10");
        assert(svc.park.stage == DENEB_PARK_NONE && !reported("changeTarget"));
        refused(action("set", 215), "print head is not parked");
        end();
    }

    /* Resume would be refused, so a change is of no use. */
    start(HEAT "M82\nG0 X90 Y90 Z0.2 F9000\nG1 X100 E5 F1500\nM104 S0\nG1 X110\nG0 X77\n");
    pause_after("G1 X110");
    assert(reported("\"resumeNeedsStop\":true") && !reported("changeTarget"));
    refused(action("set", 215), "no valid saved nozzle target");
    end();
}

typedef enum { OPENING, HEATING, WAITING, UNLOADING, LOADING, CLOSING, MOMENTS } moment_t;

/* Pause, and go on to this moment of a change. */
static void reach(moment_t moment)
{
    start(JOB);
    park_after("G1 X110 E10");
    open_change(230);
    assert(svc.status.material_phase == DENEB_MATERIAL_PHASE_PARK);
    if (moment == OPENING) {
        RUN_UNTIL(fake_find(&f, 0, "G0 Z205 F1200") < f.count, 20);
        return;
    }
    RUN_UNTIL(f.target[0] == 230, 20);
    if (moment == HEATING)
        return;
    RUN_UNTIL(idle_change() && deneb_status_material_sample_ready(&svc.status), 50);
    if (moment == WAITING)
        return;
    assert(!action(moment == UNLOADING ? "unload" : "load", 230));
    RUN_UNTIL(svc.status.material_phase == DENEB_MATERIAL_PHASE_FEED, 20);
    turn(5000);
    if (moment == CLOSING) {
        assert(!action("finish", 230));
        tip = f.fed;
        RUN_UNTIL(svc.park.stage == DENEB_PARK_CLOSING, 20);
    }
}

/* The rest of the print, with a full change first if that is needed. */
static void complete(void)
{
    if (svc.status.needs_load) {
        assert(reported("\"needsLoad\":true") && seen().needs_load);
        held_back("no material loaded", DENEB_COMMAND_CHANGING);
        change(RUN_OUT);
    }
    assert(!reported("needsLoad"));
    same(held(), before);
    size_t from = f.count;
    resume();
    pause_after("G0 X77");
    resume();
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE && !svc.finish_cleanup_pending, 50);
    rests[1] = f.count - from;
    memcpy(rest[1], f.log + from, rests[1] * sizeof(rest[1][0]));
    same_rest();
    end();
}

/* Leaving the page: the print stays paused, and Resume does the same. */
static void test_cancelled(void)
{
    run(JOB, "G1 X110 E10", NO_CHANGE, 0);
    /* The last time, the cancel for the heating comes just after its end. */
    for (int i = OPENING; i <= MOMENTS; ++i) {
        moment_t moment = i == MOMENTS ? WAITING : (moment_t)i;
        reach(moment);
        double fed = f.fed;
        f.cut = 100;
        if (moment != WAITING) {
            refused(action("set", 0), "busy");
            no_resume("material change in progress", DENEB_COMMAND_CHANGING);
            (void)submit("PAUSE<{}");
            assert(!cancel());
        } else if (i == MOMENTS) {
            assert(svc.status.manual_state == DENEB_MANUAL_COMPLETE && f.target[0] == 230);
            assert(!cancel() && svc.status.manual_state == DENEB_MANUAL_CANCELLING);
        } else {
            assert(!action("set", 0));
        }
        assert(svc.park.stage == DENEB_PARK_CLOSING);
        no_resume("material change in progress", DENEB_COMMAND_CHANGING);
        assert(!reported("materialPhase"));
        RUN_UNTIL(idle_change(), 50);
        assert(svc.status.manual_state == (i == WAITING || i == CLOSING ?
                                           DENEB_MANUAL_COMPLETE : DENEB_MANUAL_CANCELLED));
        refused(cancel(), "manual operation is not active");
        f.cut = 0;
        check_ended();
        bool moved = moment == UNLOADING || moment == LOADING;
        assert(svc.status.needs_load == moved);
        assert(!moved || fabs(f.fed - fed) == 100); /* the rest of the move is dropped */
        complete();
    }
}

/* Stop ends the print from every moment, and feeds nothing any more. */
static void test_stopped(void)
{
    for (moment_t moment = OPENING; moment < MOMENTS; ++moment) {
        reach(moment);
        size_t from = f.count;
        assert(!submit("ABORT<{}"));
        assert(!reported("MANUAL_STOPPING")); /* it is the print that ends */
        no_resume("no active print", -1);
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_IDLE, 50);
        for (int i = 0; i < 100; ++i)
            turn(100);
        assert(!svc.job_active && !svc.gcode_queue_active && !svc.status.fault);
        assert(svc.status.manual_state == (moment == WAITING ? DENEB_MANUAL_COMPLETE :
                                                               DENEB_MANUAL_CANCELLED));
        assert(!f.target[0] && !f.target[1] && !reported("changeTarget"));
        assert(fake_find(&f, from, "M401") < f.count);
        no_resume("no active print", -1);
        refused(action("set", 215), "build plate not confirmed clear");
        end();
    }
}

/* Stop came after an unload. The next print brings its own filament. */
static void test_next_job(void)
{
    start(JOB);
    park_after("G1 X110 E10");
    heat(215);
    move("unload");
    assert(!submit("ABORT<{}"));
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_IDLE, 50);
    print_next(JOB);
    park_after("G1 X110 E10");
    assert(!reported("needsLoad"));
    resume();
    end();
}

/* The job is lost, the nozzle is told to cool, and nothing feeds any more. */
static void check_fault(const char *detail)
{
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_ERROR, 50);
    if (detail && strcmp(svc.status.error.detail, detail)) {
        fprintf(stderr, "expected \"%s\": %s\n", detail, svc.status.error.detail);
        abort();
    }
    double fed = f.fed;
    for (int i = 0; i < 20; ++i)
        turn(100);
    assert(f.fed == fed && !f.target[0]);
    assert(!svc.job_active && !svc.gcode_queue_active);
    assert(svc.status.manual_state != DENEB_MANUAL_RUNNING &&
           svc.status.manual_state != DENEB_MANUAL_CANCELLING);
    no_resume("no active print", -1);
    refused(action("set", 215), "busy or faulted");
    end();
}

/* The controller starts again: it no longer knows where the head is. */
static void test_controller_restart(void)
{
    for (moment_t moment = OPENING; moment < MOMENTS; ++moment) {
        reach(moment);
        fake_restart(&f);
        check_fault(NULL);
    }
}

/* The port is gone, or the controller says nothing any more. */
static void test_link_lost(void)
{
    for (moment_t moment = OPENING; moment < MOMENTS; ++moment) {
        reach(moment);
        int gone = open("/dev/null", O_WRONLY);
        assert(gone >= 0 && dup2(gone, svc.serial.fd) == svc.serial.fd && !close(gone));
        for (int i = 0; i < 2; ++i) {
            fake_now_ms += 50;
            (void)deneb_print_service_poll_motion(&svc);
            (void)deneb_print_service_poll_job(&svc);
        }
        assert(svc.status.state == DENEB_PRINT_STATE_ERROR && !svc.job_active);
        assert(svc.status.manual_state != DENEB_MANUAL_RUNNING);
        end();

        reach(moment);
        double fed = f.fed;
        f.lost = UINT_MAX;
        wait_minutes(32); /* the heat limit finds it at the latest */
        assert(svc.status.state == DENEB_PRINT_STATE_ERROR && !svc.job_active && f.fed == fed);
        assert(svc.status.manual_state != DENEB_MANUAL_RUNNING);
        end();
    }
}

/* The controller asks for a damaged move again, but the person has left. */
static void test_no_replay(void)
{
    start(JOB);
    park_after("G1 X110 E10");
    heat(230);
    f.bad = "G1 E180 F60";
    f.lost = 1;
    assert(!action("load", 230));
    RUN_UNTIL(!f.lost, 50);
    double fed = f.fed;
    assert(!cancel());
    fake_answer(&f, "", 'r', f.next);
    check_fault("cancelled motion resend refused");
    assert(f.fed == fed);
}

/* The head did not arrive in front: the nozzle stays cold. */
static void test_not_in_front(void)
{
    start(JOB);
    park_after("G1 X110 E10");
    size_t from = f.count;
    assert(!action("set", 230));
    RUN_UNTIL(fake_find(&f, from, "G0 X105 Y0 F9000") < f.count, 20);
    f.pos[FAKE_X] = f.goal[FAKE_X] -= 1;
    size_t to = f.count;
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_ERROR, 20);
    assert(fake_find(&f, to, "M104 S230") == f.count);
    check_fault("park position not reached");
}

/* One command of a change or its answer gets lost. The service repairs that, and
 * the print goes on as without it. */
static void test_lost_command(void)
{
    static const char *const commands[] = {
        "G0 Z205 F1200", "G0 X105 Y0 F9000", "M104 S230", "M203 E45", "M221 S100", "G92 E0",
        "G1 E180 F60", "M401", "M221 S100.000", "G1 E-16.50000 F1500", "M104 S0",
        "G92 E-6.50000", "M400",
    };
    for (size_t i = 0; i < 2 * sizeof(commands) / sizeof(*commands); ++i) {
        start(JOB);
        park_after("G1 X110 E10");
        size_t from = f.count;
        f.bad = commands[i / 2];
        *(i % 2 ? &f.unheard : &f.lost) = 1;
        open_change(230);
        RUN_UNTIL(idle_change() && deneb_status_material_sample_ready(&svc.status), 100);
        assert(!action("load", 230));
        RUN_UNTIL(svc.status.material_phase == DENEB_MATERIAL_PHASE_FEED, 100);
        assert(!action("finish", 230));
        RUN_UNTIL(fake_find(&f, from, "M401") < f.count, 20);
        tip = f.fed;
        RUN_UNTIL(idle_change(), 100);
        assert(!f.lost && !f.unheard && svc.status.manual_state == DENEB_MANUAL_COMPLETE);
        check_ended();
        complete();
    }
}

/* The link is down when a load begins. The filament waits for a new temperature. The
 * load ends without moving it if the nozzle has cooled down, or if even the last
 * request for a temperature is old. The print is still paused then, and the next
 * change works. */
static void test_gap(void)
{
    static const struct { int seconds; bool cold, ends; } gaps[] = {
        {1, false, false}, {4, false, false}, {8, false, false}, {30, false, false},
        {1, true, true}, {30, true, true}, {100, false, true},
    };
    for (size_t i = 0; i < sizeof(gaps) / sizeof(*gaps); ++i) {
        start(JOB);
        park_after("G1 X110 E10");
        heat(230);
        f.each = 40; /* the answers come one after the other */
        double fed = f.fed;
        assert(!action("load", 230));
        f.down_until = fake_now_ms + gaps[i].seconds * 1000;
        broken = gaps[i].cold;
        while (fake_now_ms < f.down_until)
            turn(50);
        if (broken)
            f.current[0] = 200;
        assert(f.fed == fed && svc.status.manual_state == DENEB_MANUAL_RUNNING);
        if (gaps[i].ends) {
            RUN_UNTIL(idle_change(), 50);
            assert(svc.status.manual_state == DENEB_MANUAL_ERROR && f.fed == fed);
            broken = false;
            check_ended();
            change(RUN_OUT);
        } else {
            RUN_UNTIL(f.fed == fed + 180, 50);
            tip = f.fed;
            RUN_UNTIL(idle_change(), 500);
            assert(svc.status.manual_state == DENEB_MANUAL_COMPLETE);
            check_ended();
        }
        f.each = 0;
        complete();
    }
}

/* A person can take long. The nozzle goes off, and the print stays paused. */
static void test_heat_limit(void)
{
    start(JOB);
    park_after("G1 X110 E10");
    wait_minutes(60);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED && f.target[1] == 60);
    heat(230);
    move("unload"); /* its time counts from its end */
    wait_minutes(29);
    assert(f.target[0] == 230 && !reported("heatOffId"));
    wait_minutes(2);
    check_ended();
    assert(reported("\"heatOffId\":") && reported("\"needsLoad\":true"));
    assert(svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    /* Set again as often as it takes */
    heat(230);
    assert(!reported("heatOffId"));
    assert(!action("set", 0));
    RUN_UNTIL(idle_change(), 50);
    check_ended();
    complete();
}

/* The nozzle has to be hot when the filament starts to move, and when a load
 * ends: it could not be pulled back otherwise. */
static void test_cold(void)
{
    for (int late = 0; late < 2; ++late) {
        start(JOB);
        park_after("G1 X110 E10");
        heat(230);
        assert(!action("load", 230));
        if (late) {
            RUN_UNTIL(svc.status.material_phase == DENEB_MATERIAL_PHASE_FEED, 20);
            broken = true;
            f.current[0] = 160;
            for (int i = 0; i < 10; ++i)
                turn(1000);
            assert(!action("finish", 230));
        } else {
            svc.status.head_t_cur = 180;
        }
        double fed = f.fed;
        RUN_UNTIL(idle_change(), 50);
        broken = false;
        assert(svc.status.manual_state == DENEB_MANUAL_ERROR && f.fed == fed);
        assert(svc.status.needs_load == late);
        check_ended();
        complete();
    }
}

/* Without the record, a later print would count on filament that is gone. The
 * change goes on as if nobody had asked. */
static void test_not_recorded(void)
{
    static const char *const names[] = {"unload", "load"};
    run(JOB, "G1 X110 E10", NO_CHANGE, 0);
    for (int i = 0; i < 4; ++i) {
        start(JOB);
        park_after("G1 X110 E10");
        heat(230);
        write_settings(i / 2 ? "" : UNREADABLE);
        uint64_t before_id = svc.status.manual_id;
        refused(action(names[i % 2], 230), "material change not recorded in the settings");
        for (int turns = 0; turns < 20; ++turns)
            turn(100);
        assert(svc.status.manual_id == before_id && !svc.status.needs_load);
        assert(svc.park.stage == DENEB_PARK_CHANGING && f.target[0] == 230);
        record_change();
        change(RUN_OUT);
        complete();
    }
}

/* The nozzle was hot in front of a person, so the print does not go on before
 * somebody has said what it holds. That includes a change by hand alone. */
static void test_not_confirmed(void)
{
    static const change_t kinds[] = {RUN_OUT, ONLY_HEAT};
    for (int i = 0; i < 4; ++i) {
        start(JOB);
        park_after("G1 X110 E10");
        change(kinds[i % 2]);
        for (int again = 0; again < 2; ++again) {
            held_back("loaded material not confirmed", DENEB_COMMAND_MATERIAL);
            write_settings(UNREADABLE);
            held_back("loaded material not confirmed", DENEB_COMMAND_MATERIAL);
            record_change();
            wait_minutes(1);
            check_ended();
            same(held(), before);
        }
        if (i / 2) {
            write_settings("");
            assert(!submit("RESUME<{}"));
            record_change();
        }
        assert(!submit("ABORT<{}"));
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_IDLE, 50);
        end();
    }
}

/* The record of the print is written on its own thread. */
static void settle_record(void)
{
#ifndef DENEB_IMAGE_STORAGE
    svc.record.dir = ".";
    do {
        deneb_print_service_poll_record(&svc, fake_now_ms, 1700000000);
        usleep(200);
    } while (svc.record.pass);
#endif
}

/* Only the service starts again. The controller keeps what it had. */
static void restart_service(void)
{
    int wire = svc.serial.fd;
    svc.serial.fd = -1;
    svc.serial_ready = 0;
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    svc.serial.fd = wire;
    svc.serial_ready = 1;
    svc.startup_heat_off = true; /* as main() does */
    assert(deneb_plate_restore(&svc, settings));
}

/* The job is lost with the service. The next one turns the nozzle off and ends
 * a move first. The part is on the plate, so it feeds nothing after that. */
static void test_service_restart(void)
{
    static const char wait[] = "switching off heaters after a restart";
    for (moment_t moment = OPENING; moment < MOMENTS; ++moment) {
        reach(moment);
        settle_record();
        restart_service();
        size_t from = f.count;
#ifndef DENEB_IMAGE_STORAGE
        /* The change has left the record, so the owner hears about the print. */
        settle_record();
        assert(svc.status.print_interrupted && !strcmp(svc.record.interrupted.uuid, UUID));
        assert(!strcmp(svc.record.interrupted.file, path));
        assert(!unlink(DENEB_PRINT_RECORD_INTERRUPTED) && !unlink(DENEB_HISTORY_NAME));
#endif
        refused(submit("RESUME<{}"), wait);
        refused(action("set", 235), wait);
        bool feeding = moment == UNLOADING || moment == LOADING;
        double fed = f.fed;
        f.cut = feeding ? 100 : 0;
        RUN_UNTIL(!svc.startup_heat_off, 50);
        assert(fabs(f.fed - fed) == f.cut); /* the rest of the move is dropped */
        f.cut = 0;
        fed = f.fed;
        assert(!f.target[0] && !f.target[1] && fake_find(&f, from, "M401") < f.count);
        assert(!svc.job_active && !svc.status.fault && svc.status.plate_id);
        refused(submit("RESUME<{}"), "no active print");
        refused(action("load", 0), "material action unavailable");
        refused(action("set", 235), "build plate not confirmed clear");
        wait_minutes(31);
        assert(!f.target[0] && f.fed == fed);
        end();
    }
}

/* The new service cannot know the feeder limit that the controller still has
 * from a job before. The next job starts with the same one all the same, and
 * prints with it, also after a change. */
static void test_inherited_limit(void)
{
    double limit[2];
    for (change_t kind = NO_CHANGE; kind <= RUN_OUT; ++kind) {
        start(HEAT "M203 E30\n" JOB);
        RUN_UNTIL(fake_find(&f, 0, "G1 X100 E5 F1500") < f.count, 20);
        restart_service();
        RUN_UNTIL(!svc.startup_heat_off, 50);
        assert(limit_at(f.count) == 30);
        print_next(JOB);
        park_after("G1 X110 E10");
        change(kind);
        resume();
        limit[kind] = limit_at(f.count);
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE && !svc.finish_cleanup_pending, 50);
        end();
    }
    assert(limit[NO_CHANGE] == 45 && limit[RUN_OUT] == 45);
}

int main(void)
{
    char dir[] = "./change-XXXXXX";
    signal(SIGPIPE, SIG_IGN);
    assert(mkdtemp(dir) && !chdir(dir) && !setenv("PATH", ".", 1));
    record_change();
    test_same_print();
    test_refused();
    test_cancelled();
    test_stopped();
    test_next_job();
    test_controller_restart();
    test_link_lost();
    test_no_replay();
    test_not_in_front();
    test_lost_command();
    test_gap();
    test_heat_limit();
    test_cold();
    test_not_recorded();
    test_not_confirmed();
    test_service_restart();
    test_inherited_limit();
#ifndef DENEB_IMAGE_STORAGE
    assert(!unlink(DENEB_PENDING_JOB_PATH ".lock"));
#endif
    assert(!unlink("uci") && !chdir("..") && !rmdir(dir));
    return 0;
}
