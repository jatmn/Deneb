/* SPDX-License-Identifier: MPL-2.0 */
/* A controller that has stopped itself acknowledges every command but makes no move,
 * and its only message about that can get lost. The service has to notice it, must not
 * count a print or a move by hand as done then, and must never fault a controller that
 * works. */
#include "fake_connect.h"
#include "command_format.h"
#include "manual_request.h"
#include "material_workflow.h"
#include "print_profile.h"

#include <setjmp.h>
#include <sys/stat.h>

static const char path[] = "stopped.gcode";
static const char last_line[] = "G1 X50 Y30 E4";
static const char usual_job[] =
    "M190 S60\nM109 S210\nM82\nG92 E0\nG0 X20 Y20 Z0.3 F9000\nG1 X40 Y20 E1 F1500\n"
    "G1 X40 Y40 E2\nG1 X20 Y40 E3\nG0 X30 Y30 Z0.6 F9000\nG1 X50 Y30 E4\n";

static fake_connect_t f;
static deneb_print_service_t svc;
static const char *work_name;
static const char *job = usual_job;
static int turns, stop_turn;  /* the controller stops itself in this one, or never if 0 */
static int hot_turns;         /* so many with a heater on and with a move left out */
static int idle;              /* so many turns before the work, for the regular requests */
static int turn_ms = 20;
static bool said_done;        /* a manual operation of this work was reported as complete */
static const char *alone;     /* after this command no regular request comes, or NULL */
static const char *changes;   /* after this one a millimeter has another count of steps */
static jmp_buf ended;         /* where the work goes on after a fault */

/* No job waits. */
deneb_pending_job_file_state_t __wrap_deneb_pending_job_file_state_default(void)
{
    return DENEB_PENDING_JOB_ABSENT;
}

static void fail(int line, const char *what)
{
    fprintf(stderr, "line %d: %s (%s, stopped in turn %d of %d, report %u of %u wrong, all cut to "
            "%zu), last \"%s\", state %d, %s\n%s", line, what, work_name, stop_turn, turns,
            f.bad_report, f.reports, f.cut_report, f.count ? f.log[f.count - 1] : "",
            (int)svc.status.state, svc.status.error.detail, job);
    abort();
}
#define CHECK(condition) do { if (!(condition)) fail(__LINE__, #condition); } while (0)

static void stop_controller(void)
{
    fake_halt(&f);
}

/* Its position differs from what the motors have counted. */
static bool differs(void)
{
    return fabs(f.pos[0] - f.steps[0]) > 0.5 || fabs(f.pos[1] - f.steps[1]) > 0.5 ||
           fabs(f.pos[2] - f.steps[2]) > 0.5;
}

/* The motors are where the work ends. */
static bool arrived(const double end[3])
{
    return fabs(f.steps[0] - end[0]) < 0.6 && fabs(f.steps[1] - end[1]) < 0.6 &&
           fabs(f.steps[2] - end[2]) < 0.6;
}

static bool taken(const char *command)
{
    return command && fake_find(&f, 0, command) < f.count;
}

static void turn(void)
{
    /* After its own stop it still heats when a command asks for it. */
    for (int i = 0; i < 2; ++i)
        if (f.target[i] > 0)
            f.current[i] = f.target[i];
    if (++turns == stop_turn)
        stop_controller();
    if (taken(alone))
        svc.last_status_probe_ms = fake_now_ms;
    if (taken(changes))
        f.slack = 5;
    fake_turn(&f, &svc, svc.material_drain_ms ? 1000 : turn_ms); /* a load takes minutes */
    said_done |= svc.status.manual_state == DENEB_MANUAL_COMPLETE;
    hot_turns += differs() && (f.target[FAKE_NOZZLE] > 0 || f.target[FAKE_BED] > 0);
}

static void stop_at_fault(void)
{
    if (svc.status.state == DENEB_PRINT_STATE_ERROR)
        longjmp(ended, 1);
}

#define UNTIL(condition) do { \
    for (int turns_ = 0; stop_at_fault(), !(condition); ++turns_) { \
        CHECK(turns_ < 5000); \
        turn(); \
    } \
} while (0)

static void request(const char *frame)
{
    char reply[256];
    stop_at_fault();
    if (fake_send(&svc, frame, reply, sizeof(reply))) {
        CHECK(f.stopped); /* the heater that it needs is off */
        longjmp(ended, 1);
    }
}

static void start_print(void)
{
    char frame[64];
    FILE *file = fopen(path, "w");
    assert(file && fputs(job, file) >= 0 && !fclose(file));
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\"}", path);
    request(frame);
}

static void print(void)
{
    start_print();
    UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE);
}

static void material(const char *action, int target)
{
    char payload[160], frame[176];
    assert(!deneb_material_payload(payload, sizeof(payload), action, target,
                                   (int)svc.status.head_t_set, deneb_manual_request_now()));
    snprintf(frame, sizeof(frame), "MACRO<%s", payload);
    request(frame);
    UNTIL(svc.status.manual_state != DENEB_MANUAL_RUNNING && !svc.pause_position_probe_pending);
    for (int i = 0; i < 100; ++i) /* a fresh temperature */
        turn();
}

static void pause_print(void)
{
    start_print();
    UNTIL(taken("G1 X40 Y40 E2"));
    request("PAUSE<{}");
    UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
}

static void resume_print(void)
{
    request("RESUME<{}");
    UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE);
}

static void print_with_pause(void)
{
    pause_print();
    resume_print();
}

/* The settings as uci shows them: which material can still be in the nozzle. It is
 * empty when the selected one counts as loaded. */
static void write_settings(const char *older)
{
    FILE *uci = fopen("uci", "w");
    assert(uci && fprintf(uci, "#!/bin/sh\n[ \"$2\" != show ] || echo \""
                          DENEB_PROFILE_NOZZLE_MATERIAL_KEY "='%s'\"\n", older) > 0);
    assert(!fclose(uci) && !chmod("uci", 0700));
}

static void change_in_pause(void)
{
    pause_print();
    material("set", 215);
    material("unload", 215);
    material("load", 215);
    write_settings("");
    resume_print();
}

static void by_hand(const char *frame)
{
    request(frame);
    uint64_t id = svc.status.manual_id;
    CHECK(svc.status.manual_state == DENEB_MANUAL_RUNNING);
    for (int i = 0; svc.status.manual_state == DENEB_MANUAL_RUNNING; ++i) {
        CHECK(i < 5000);
        turn();
    }
    CHECK(svc.status.manual_id == id);
    CHECK(svc.status.manual_state == (svc.status.state == DENEB_PRINT_STATE_ERROR ?
                                          DENEB_MANUAL_ERROR : DENEB_MANUAL_COMPLETE));
    stop_at_fault();
    CHECK(changes || !differs()); /* it is done */
}

static void move_by_hand(void)
{
    by_hand("GCODE<[\"G91\",\"G1 X1 F6000\",\"G90\"]");
    by_hand("GCODE<[\"G90\",\"G0 X60 Y50 Z100 F6000\"]");
}

static void move_x(void) { by_hand("GCODE<[\"G90\",\"G0 X50 F6000\"]"); }
static void move_y(void) { by_hand("GCODE<[\"G90\",\"G0 Y50 F6000\"]"); }
static void move_z(void) { by_hand("GCODE<[\"G90\",\"G0 Z90 F600\"]"); }
static void home(void) { by_hand("GCODE<[\"G28\"]"); }
static void home_y(void) { by_hand("GCODE<[\"G28 Y\"]"); }
/* As in the macros: motors off, and a leveling step */
static void home_release(void) { by_hand("GCODE<[\"G90\",\"G28 X Y Z\",\"M18\"]"); }
static void lower(void) { by_hand("GCODE<[\"G91\",\"G1 Z-1 F300\",\"G90\"]"); }
static void level(void)
{
    by_hand("GCODE<[\"G90\",\"G28 Z\",\"G28 X Y\",\"G1 X122 Y216 F6000\",\"G1 Z5 F6000\","
            "\"G1 Z0.1 F300\",\"M400\"]");
}

static void load(void)
{
    material("set", 210);
    material("unload", 210);
    material("load", 210);
}

static const struct {
    const char *name;
    void (*run)(void);
} works[] = {
    {"print", print},
    {"pause", print_with_pause},
    {"change in a pause", change_in_pause},
    {"move", move_by_hand},
    {"move Y", move_y},
    {"move Z", move_z},
    {"material", load},
    {"home", home},
    {"home Y", home_y},
    {"home and release", home_release},
    {"lower", lower},
    {"level", level},
};
enum { PRINTS = 3, MOVE = 3, MATERIAL = 6, HOME, WORKS = 12, TURNS_AFTER = 150 };

static void start(size_t work)
{
    work_name = works[work].name;
    fake_start(&f, &svc);
    write_settings(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    for (int i = 0; i < 3; ++i) /* where the last work has ended */
        f.pos[i] = f.goal[i] = f.steps[i] = (double[]){105, 110, 100}[i];
    f.homed[0] = f.homed[1] = f.homed[2] = true;
    stop_turn = 0;
    alone = changes = NULL;
    for (int i = 0; i < 3 + idle; ++i)
        turn();
    turns = hot_turns = 0;
    said_done = false;
}

/* Whether it ended without a fault, also in the three seconds after it. */
static bool run_to_end(size_t work)
{
    if (setjmp(ended))
        return false;
    works[work].run();
    for (int i = 0; i < TURNS_AFTER; ++i) {
        stop_at_fault();
        turn();
    }
    CHECK(!svc.move_check.waiting); /* only its own report ends this work */
    return true;
}

static bool noticed(void)
{
    return svc.status.error.key && !strcmp(svc.status.error.key, "controller_stopped");
}

static void check_noticed(void)
{
    CHECK(svc.status.state == DENEB_PRINT_STATE_ERROR && svc.status.fault && noticed());
    for (int i = 0; i < 100; ++i)
        turn();
    CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED] && !svc.job_active);
}

/* The service starts again, or its controller stopped while nothing ran. */
static void test_stopped_before(void)
{
    for (size_t work = 0; work < WORKS; ++work) {
        for (int late = 0; late <= 200; late += 40) {
            for (idle = 0; idle < 8; ++idle) {
                start(work);
                stop_controller();
                f.late = late;
                bool finished = run_to_end(work);
                CHECK(!finished && !said_done);
                check_noticed();
                CHECK(!taken("G0 X20 Y20 Z0.3 F9000")); /* the first move of the job */
                /* A print does not heat. Material heats until the second of two regular
                 * requests, and one comes each second. */
                CHECK(hot_turns <= (work < PRINTS ? 0 : 75));
                fake_stop(&f, &svc);
            }
        }
        idle = 0;
    }
}

/* It stops in any turn of the work. */
static void test_stops_meanwhile(void)
{
    for (size_t work = 0; work < WORKS; ++work) {
        start(work);
        CHECK(run_to_end(work));
        int all = turns - TURNS_AFTER;
        unsigned found = 0;
        double end[3];
        memcpy(end, f.steps, sizeof(end));
        fake_stop(&f, &svc);
        for (int when = 1; when <= all; when += 1 + all / 150) {
            idle = when % 17;
            start(work);
            f.travel = when % 3 * 30;
            alone = work < PRINTS && when % 2 ? last_line : NULL;
            stop_turn = when;
            if (!run_to_end(work)) {
                /* Another fault can come first, for example because the nozzle is off. */
                found += noticed();
            } else {
                CHECK(!differs() && arrived(end));
            }
            fake_stop(&f, &svc);
        }
        idle = 0;
        CHECK(found > 0);
    }
}

/* It stops before a pause parks the head, or before what follows moves it again. */
static void test_stops_in_a_pause(void)
{
    enum { PAUSE, RESUME, CHANGE, KINDS };
    for (int kind = 0; kind < KINDS * 8; ++kind) {
        static volatile bool went_on; /* the service said that it had done it */
        went_on = false;
        turn_ms = 5 + kind / KINDS * 10;
        start(1);
        if (!setjmp(ended)) {
            if (kind % KINDS == PAUSE) {
                start_print();
                UNTIL(taken("G1 X40 Y40 E2"));
                stop_controller();
                request("PAUSE<{}");
                UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
            } else {
                pause_print();
                stop_controller();
                if (kind % KINDS == RESUME) {
                    request("RESUME<{}");
                    UNTIL(svc.status.state == DENEB_PRINT_STATE_PRINTING);
                } else {
                    material("set", 215);
                }
            }
            went_on = true;
        }
        CHECK(!went_on && !said_done);
        check_noticed();
        fake_stop(&f, &svc);
    }
    turn_ms = 20;
}

/* It stops between the homings at the end of a print, so the plate stays up. A regular
 * request can come at any time, and any report can get lost. The first two reports after
 * the last command have to show it, whoever has asked for them. */
static void test_stops_in_the_finish(void)
{
    for (int lost = 0; lost < 20; ++lost) {
        for (turn_ms = 5; turn_ms <= 80; turn_ms += 5) {
            static unsigned before;
            start(0);
            if (!setjmp(ended)) {
                if (lost % 7 == 3) {
                    print(); /* the end of another one tells nothing about this one */
                    f.count = 0;
                }
                start_print();
                UNTIL(taken("G28 X Y"));
                stop_controller();
                f.lose_report = f.reports + (unsigned)lost;
                f.lose_reports = lost > 0;
                UNTIL(taken("M84"));
                before = f.reports;
                UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE);
            }
            CHECK(f.reports - before <= 2 + f.lose_reports);
            check_noticed();
            fake_stop(&f, &svc);
        }
    }
    turn_ms = 20;
}

/* The controller answers a request for the position with "ok" alone. It is asked again,
 * and without any report nothing is done. */
static void test_lost_reports(void)
{
    for (size_t work = 0; work < WORKS; ++work) {
        start(work);
        CHECK(run_to_end(work));
        size_t count = f.count;
        unsigned reports = f.reports;
        double end[3];
        memcpy(end, f.steps, sizeof(end));
        fake_stop(&f, &svc);
        for (unsigned first = 1; first <= reports; first += 1 + reports / 60) {
            /* A pause waits a minute for a lost one, and then ends the print. */
            for (unsigned some = 1; some <= 4 && work != 1 && work != 2; some += 3) {
                start(work);
                f.lose_report = first;
                f.lose_reports = some;
                CHECK(run_to_end(work) && f.count == count && arrived(end));
                fake_stop(&f, &svc);
            }
        }
        for (int stopped = 0; stopped < 2; ++stopped) {
            start(work);
            if (stopped)
                stop_controller();
            f.lose_report = 1;
            f.lose_reports = -1U;
            CHECK(!run_to_end(work) && !noticed() && !said_done);
            CHECK(svc.status.fault && svc.status.error.code == DENEB_ERROR_SERIAL);
            CHECK(turns < 4000);
            fake_stop(&f, &svc);
        }
    }
    /* A damaged one shows neither a move nor a stop. */
    for (const char *axis = "XYZ"; *axis; ++axis) {
        start(HOME);
        if (!setjmp(ended)) {
            home();
            stop_controller();
            said_done = false; /* that one was */
            f.damaged = *axis;
            *axis == 'X' ? move_x() : *axis == 'Y' ? move_y() : move_z();
        }
        CHECK(svc.status.fault && !noticed() && !said_done);
        fake_stop(&f, &svc);
    }
    /* A command that moves no axis does not wait for one. */
    start(MOVE);
    f.lose_report = 1;
    f.lose_reports = -1U;
    CHECK(!setjmp(ended));
    by_hand("GCODE<[\"G90\"]");
    fake_stop(&f, &svc);
}

/* What a position cannot show: too short a move, and X that homes at 0. It counts as
 * done, and the next longer move ends with the fault. */
static void test_short_moves(void)
{
    start(HOME);
    if (!setjmp(ended)) {
        home();
        stop_controller();
        said_done = false; /* that one was */
        by_hand("GCODE<[\"G28 X\"]");
        by_hand("GCODE<[\"G91\",\"G1 X0.3\",\"G90\"]");
        CHECK(said_done);
        said_done = false;
        by_hand("GCODE<[\"G91\",\"G1 X0.3\",\"G90\"]");
    }
    CHECK(!said_done);
    check_noticed();
    fake_stop(&f, &svc);
}

/* One wrong report changes nothing, whichever it is, and neither does another one after
 * a report that is right. */
static void test_wrong_reports(void)
{
    static char want[1024][64];
    for (size_t work = 0; work < WORKS; ++work) {
        start(work);
        CHECK(run_to_end(work));
        size_t count = f.count;
        unsigned reports = f.reports;
        memcpy(want, f.log, sizeof(want));
        fake_stop(&f, &svc);
        for (unsigned bad = 1; bad <= reports; bad += 1 + reports / 100) {
            start(work);
            f.bad_report = bad;
            CHECK(run_to_end(work));
            CHECK(f.count == count && !memcmp(want, f.log, count * sizeof(want[0])));
            fake_stop(&f, &svc);
        }
    }
}

/* What a controller that works can report. Each work ends as usual. */
static void test_no_false_alarm(void)
{
    static const char wait[] = "M400\nM400\nM400\nM400\nM400\nM400\nM400\nM400\n";
    static const struct {
        const char *before, *after; /* a wait between them */
        const char *changes;
    } jobs[] = {
        {usual_job, ""},
        /* Another origin, home offsets and relative moves */
        {"M190 S60\nM109 S210\nG0 X20 Y20 Z0.3 F9000\nM400\nG92 X0 Y0\n", "G1 X40 Y40 E1 F1500\n"},
        {"M190 S60\nM109 S210\nG0 X20 Y20 Z0.3 F9000\nG92 Z5\n", "G1 X40 Y40 Z5.2 E1 F1500\n"},
        {"M190 S60\nM109 S210\nM206 X1 Y-220 Z-207\nG0 X20 Y20 Z0.3 F9000\n", "G91\nG1 X0.01 Y0.01\n"},
        /* The controller skips this arc, but reports its end. */
        {"M190 S60\nM109 S210\nG0 X20 Y20 Z0.3 F9000\nG2 X50 Y20 R20\n", "G1 X40 Y40 E1 F1500\n"},
        {"M190 S60\nM109 S210\nG0 X20 Y20 Z0.3 F9000\nG2 X20 Y50 R20\n", ""},
        /* These can change the steps for a millimeter, or are not known. */
        {"M190 S60\nM109 S210\nM501\nG0 X20 Y20 Z0.3 F9000\n", "G1 X40 Y40 E1 F1500\n", "M501"},
        {"M190 S60\nM109 S210\nM42 P3 S1\nG0 X20 Y20 Z0.3 F9000\n", "", "M42 P3 S1"},
    };
    static const int travel[] = {0, 70, 500};
    char lines[1024];
    for (size_t i = 0; i < sizeof(jobs) / sizeof(jobs[0]); ++i) {
        for (int n = 0; n < 9; ++n) {
            snprintf(lines, sizeof(lines), "%s%s%s%s", jobs[i].before, wait, jobs[i].after, wait);
            job = lines;
            idle = n;
            start(0);
            changes = jobs[i].changes;
            f.slack = (n / 3 - 1) * 0.0625;
            f.travel = travel[n % 3];
            CHECK(run_to_end(0));
            CHECK(!changes || run_to_end(MOVE)); /* nothing can be told, so as usual */
            /* The next job does not take M501 back. */
            job = usual_job;
            CHECK(!changes || strcmp(changes, "M501") || run_to_end(0));
            fake_stop(&f, &svc);
        }
    }
    idle = 0;
    for (size_t work = 0; work < WORKS; ++work) {
        for (int n = 0; n < 4; ++n) {
            start(work);
            f.no_count = n == 3;
            f.travel = travel[n % 3];
            f.late = n == 1 ? 200 : 0;
            CHECK(run_to_end(work) == (n < 3) && !noticed());
            fake_stop(&f, &svc);
        }
    }
    /* All reports end too early, and none shows then that the moves were made. */
    for (size_t cut = 1; cut < 70; ++cut) {
        for (size_t work = 0; work < WORKS; ++work) {
            if (work == 1 || work == 2 || (work == MATERIAL && cut % 10))
                continue;
            start(work);
            f.cut_report = cut;
            bool finished = run_to_end(work);
            CHECK(!noticed() && (finished ? cut > 50 : cut < 62 && !said_done));
            fake_stop(&f, &svc);
        }
        start(HOME);
        stop_controller();
        f.cut_report = cut;
        CHECK(!run_to_end(HOME) && !said_done);
        fake_stop(&f, &svc);
    }
}

/* A person switches it off and on, or sends M999. The same service goes on. */
static void test_works_again(void)
{
    start(0);
    stop_controller();
    CHECK(!run_to_end(0));
    check_noticed();
    fake_restart(&f);
    for (int i = 0; i < 200; ++i)
        turn();
    svc.status.fault = 0;
    svc.status.state = DENEB_PRINT_STATE_IDLE;
    CHECK(run_to_end(MOVE) && run_to_end(0));
    fake_stop(&f, &svc);
}

int main(void)
{
    char folder[] = "/tmp/deneb-stopped-XXXXXX";
    assert(mkdtemp(folder) && !chdir(folder));
    char search[256];
    snprintf(search, sizeof(search), "%s:%s", folder, getenv("PATH"));
    assert(!setenv("PATH", search, 1));
    test_stopped_before();
    test_stops_meanwhile();
    test_stops_in_a_pause();
    test_stops_in_the_finish();
    test_lost_reports();
    test_short_moves();
    test_wrong_reports();
    test_no_false_alarm();
    test_works_again();
    assert(!unlink("uci") && !unlink(path) && !chdir("/") && !rmdir(folder));
    puts("test_controller_stopped: OK");
    return 0;
}
