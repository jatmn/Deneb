/* SPDX-License-Identifier: MPL-2.0 */
/* A controller that has stopped itself acknowledges every command but makes no move,
 * and its only message about that can get lost. The service has to notice it, must not
 * count a print or a move by hand as done then, and must never fault a controller that
 * works. */
#define FAKE_EMPTY_QUEUE
#define FAKE_WORK_FILE "stopped.gcode"
#define UNTIL(condition) \
    POLL_UNTIL(5000, (stop_at_fault(), (condition)), turn(), fail(__FILE__, __LINE__, "timeout: " #condition))
#include "fake_connect.h"

#define PREHEAT "M190 S60\nM109 S210\n"
#define APPROACH "G0 X20 Y20 Z0.3 F9000\n"
static const char last_line[] = "G1 X50 Y30 E4";
static const char usual_job[] =
    PREHEAT "M82\nG92 E0\n" APPROACH "G1 X40 Y20 E1 F1500\n"
    "G1 X40 Y40 E2\nG1 X20 Y40 E3\nG0 X30 Y30 Z0.6 F9000\nG1 X50 Y30 E4\n";

static const char *work_name;
static bool reload_uci = true; /* reset after a swap, including faults */
static int turns, stop_turn;  /* the controller stops itself in this one, or never if 0 */
static int hot_turns;         /* so many with a heater on and with a move left out */
static int idle;              /* so many turns before the work, for the regular requests */
static int turn_ms = 20;
static bool said_done;        /* a manual operation of this work was reported as complete */
static const char *alone;     /* after this command no regular request comes, or NULL */
static const char *changes;   /* after this one a millimeter has another count of steps */

static void fail(const char *file, int line, const char *what)
{
    fprintf(stderr, "%s:%d: %s (%s, stopped in turn %d of %d, report %u of %u wrong, all cut to "
            "%zu), last \"%s\", state %d, %s\n%s", file, line, what, work_name, stop_turn, turns,
            f.bad_report, f.reports, f.cut_report, f.count ? f.log[f.count - 1] : "",
            (int)svc.status.state, svc.status.error.detail, job);
    abort();
}

/* Its position differs from what the motors have counted. */
FIXTURE_PROBE(bool differs(void),
    fabs(f.pos[0] - f.steps[0]) > 0.5 || fabs(f.pos[1] - f.steps[1]) > 0.5 ||
    fabs(f.pos[2] - f.steps[2]) > 0.5)

/* The motors are where the work ends. */
FIXTURE_PROBE(bool arrived(const double end[3]),
    fabs(f.steps[0] - end[0]) < 0.6 && fabs(f.steps[1] - end[1]) < 0.6 &&
    fabs(f.steps[2] - end[2]) < 0.6)

static void turn(void)
{
    /* After its own stop it still heats when a command asks for it. */
    for (int i = 0; i < 2; ++i)
        SAMPLE_WHEN(f.target[i] > 0, f.current[i], f.target[i]);
    if (++turns == stop_turn)
        fake_halt(&f);
    SAMPLE_WHEN(alone && fake_sent(&f, alone), svc.last_status_probe_ms, fake_now_ms);
    SAMPLE_WHEN(changes && fake_sent(&f, changes), f.slack, 5);
    fake_turn(&f, &svc, svc.material_drain_ms ? 1000 : turn_ms); /* a load takes minutes */
    said_done |= svc.status.manual_state == DENEB_MANUAL_COMPLETE;
    hot_turns += differs() && (f.target[FAKE_NOZZLE] > 0 || f.target[FAKE_BED] > 0);
}

static void stop_at_fault(void)
{
    if (svc.status.state == DENEB_PRINT_STATE_ERROR)
        longjmp(ended, 1);
}

static void request(const char *frame)
{
    stop_at_fault();
    if (send_ipc_frame(&svc, frame)) {
        CHECK(f.stopped); /* the heater that it needs is off */
        longjmp(ended, 1);
    }
}

static void material(const char *action, int target)
{
    char payload[160], frame[176];
    assert(!deneb_material_payload(TEXT_BUFFER(payload), action, target,
                                   (int)svc.status.head_t_set, deneb_manual_request_now()));
    request(fixture_format(frame, "MACRO<%s", payload));
    UNTIL(svc.status.manual_state != DENEB_MANUAL_RUNNING && !svc.pause_position_probe_pending);
    RUN_STEPS(100, turn()); /* a fresh temperature */
}

static void change_material(int target)
{
    FOR_EACH_TEXT(action, "set", "unload", "load")
        material(action, target);
}

static void by_hand(const char *frame)
{
    request(frame);
    uint64_t id = svc.status.manual_id;
    CHECK(svc.status.manual_state == DENEB_MANUAL_RUNNING);
    POLL_UNTIL(5000, svc.status.manual_state != DENEB_MANUAL_RUNNING, turn(),
               fail(__FILE__, __LINE__, "manual work still running after 5000 turns"));
    CHECK(svc.status.manual_id == id);
    CHECK(svc.status.manual_state == (svc.status.state == DENEB_PRINT_STATE_ERROR ?
                                          DENEB_MANUAL_ERROR : DENEB_MANUAL_COMPLETE));
    stop_at_fault();
    CHECK(changes || !differs()); /* it is done */
}

/* Manual work is sent one request at a time. The relative move must
 * finish before the absolute one receives a new manual operation ID. */
enum { PRINT, PARK, SWAP, MOVE, MOVE_Y, MOVE_Z, MATERIAL, HOME, TURNS_AFTER = 150 };
static const struct {
    const char *name, *frame, *then;
} works[] = {
    [PRINT] = {"print"},
    [PARK] = {"pause"},
    [SWAP] = {"change in a pause"},
    [MOVE] = {"move", "GCODE<[\"G91\",\"G1 X1 F6000\",\"G90\"]", "GCODE<[\"G90\",\"G0 X60 Y50 Z100 F6000\"]"},
    [MOVE_Y] = {"move Y", "GCODE<[\"G90\",\"G0 Y50 F6000\"]"},
    [MOVE_Z] = {"move Z", "GCODE<[\"G90\",\"G0 Z90 F600\"]"},
    [MATERIAL] = {"material"},
    [HOME] = {"home", "GCODE<[\"G28\"]"},
    {"home Y", "GCODE<[\"G28 Y\"]"},
    {"home and release", "GCODE<[\"G90\",\"G28 X Y Z\",\"M18\"]"},
    {"lower", "GCODE<[\"G91\",\"G1 Z-1 F300\",\"G90\"]"},
    {"level", "GCODE<[\"G90\",\"G28 Z\",\"G28 X Y\",\"G1 X122 Y216 F6000\",\"G1 Z5 F6000\","
              "\"G1 Z0.1 F300\",\"M400\"]"},
};
enum { WORKS = sizeof(works) / sizeof(works[0]) };
_Static_assert(WORKS == 12, "incomplete controller workload");

static void start(size_t work)
{
    work_name = works[work].name;
    fake_start(&f, &svc);
    if (reload_uci) {
        fake_settings(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
        reload_uci = false;
    }
    for (int i = 0; i < 3; ++i) /* where the last work has ended */
        f.pos[i] = f.goal[i] = f.steps[i] = (double[]){105, 110, 100}[i];
    f.homed[0] = f.homed[1] = f.homed[2] = true;
    stop_turn = 0;
    alone = changes = NULL;
    RUN_STEPS(3 + idle, turn());
    turns = hot_turns = 0;
    said_done = false;
}

/* Whether it ended without a fault, also in the three seconds after it. */
static bool run_to_end(size_t work)
{
    if (setjmp(ended))
        return false;
    if (work == PRINT) {
        print();
    } else if (work == PARK || work == SWAP) {
        pause_at_move(false);
        if (work == SWAP) {
            change_material(215);
            fake_settings("");
            reload_uci = true;
        }
        resume_print();
    } else if (work == MATERIAL) {
        change_material(210);
    } else {
        by_hand(works[work].frame);
        if (works[work].then)
            by_hand(works[work].then);
    }
    for (int i = 0; i < TURNS_AFTER; ++i) {
        stop_at_fault();
        turn();
    }
    CHECK(!svc.move_check.waiting); /* only its own report ends this work */
    CHECK(svc.status.state != DENEB_PRINT_STATE_ERROR);
    return true;
}

FIXTURE_PROBE(bool noticed(void),
    svc.status.error.key && !strcmp(svc.status.error.key, "controller_stopped"))

static void check_noticed(void)
{
    CHECK(svc.status.state == DENEB_PRINT_STATE_ERROR && svc.status.fault && noticed());
    RUN_STEPS(100, turn());
    CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED] && !svc.job_active);
}

/* The service starts again, or its controller stopped while nothing ran. */
static void test_stopped_before(void)
{
    for (size_t work = 0; work < WORKS; ++work) {
        for (int late = 0; late <= 200; late += 40) {
            for (idle = 0; idle < 8; ++idle) {
                start(work);
                fake_halt(&f);
                DRIVE_VALUE(f.late, late, CHECK(!run_to_end(work) && !said_done));
                check_noticed();
                CHECK(!fake_sent(&f, "G0 X20 Y20 Z0.3 F9000")); /* the first move of the job */
                /* A print does not heat. Material heats until the second of two regular
                 * requests, and one comes each second. */
                CHECK(hot_turns <= (work < MOVE ? 0 : 75));
                fake_stop(&f, &svc);
            }
        }
        idle = 0;
    }
}

/* Run each work once without interference. Its duration, reports, final
 * motor positions and command log are the references for all three faults. */
static void test_stops_and_reports(void)
{
    static fake_log_t want;
    for (size_t work = 0; work < WORKS; ++work) {
        start(work);
        CHECK(run_to_end(work) && !noticed());
        int all = turns - TURNS_AFTER;
        size_t count = f.count;
        unsigned reports = f.reports;
        double end[3];
        memcpy(end, f.steps, sizeof(end));
        memcpy(want, f.log, sizeof(want));
        fake_stop(&f, &svc);

        /* The controller stops in any turn of the work. */
        unsigned found = 0;
        for (int when = 1; when <= all; when += 1 + all / 150) {
            DRIVE_VALUE(idle, when % 17, start(work));
            f.travel = when % 3 * 30;
            alone = work < MOVE && when % 2 ? last_line : NULL;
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

        /* "ok" without a position must cause another request. Without
         * any reports at all, the operation must never complete. */
        for (unsigned first = 1; first <= reports; first += 1 + reports / 60) {
            /* A pause waits a minute for a lost one, and then ends the print. */
            for (unsigned some = 1; some <= 4 && work != PARK && work != SWAP; some += 3) {
                start(work);
                f.lose_report = first;
                DRIVE_VALUE(f.lose_reports, some, CHECK(run_to_end(work) && f.count == count && arrived(end)));
                fake_stop(&f, &svc);
            }
        }
        for (int stopped = 0; stopped < 2; ++stopped) {
            start(work);
            if (stopped)
                fake_halt(&f);
            f.lose_report = 1;
            DRIVE_VALUE(f.lose_reports, -1U, CHECK(!run_to_end(work) && !noticed() && !said_done));
            CHECK(svc.status.fault && svc.status.error.code == DENEB_ERROR_SERIAL);
            CHECK(turns < 4000);
            fake_stop(&f, &svc);
        }

        /* One wrong report between correct ones must be harmless. */
        for (unsigned bad = 1; bad <= reports; bad += 1 + reports / 100) {
            start(work);
            DRIVE_VALUE(f.bad_report, bad, CHECK(run_to_end(work)));
            CHECK(f.count == count && !memcmp(want, f.log, count * sizeof(want[0])));
            fake_stop(&f, &svc);
        }
    }
}

/* It stops before a pause parks the head, or before what follows moves it again. */
static void test_stops_in_a_pause(void)
{
    enum { PAUSE, RESUME, CHANGE, KINDS };
    for (int kind = 0; kind < KINDS * 8; ++kind) {
        DRIVE_VALUE(turn_ms, 5 + kind / KINDS * 10, start(PARK));
        if (!setjmp(ended)) {
            pause_at_move(kind % KINDS == PAUSE);
            if (kind % KINDS != PAUSE) {
                fake_halt(&f);
                if (kind % KINDS == RESUME) {
                    request("RESUME<{}");
                    UNTIL(svc.status.state == DENEB_PRINT_STATE_PRINTING);
                } else {
                    material("set", 215);
                }
            }
            fail(__FILE__, __LINE__, "pause continued after stop");
        }
        CHECK(!said_done);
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
            volatile unsigned before = UINT_MAX;
            start(PRINT);
            if (!setjmp(ended)) {
                if (lost % 7 == 3) {
                    print(); /* the end of another one tells nothing about this one */
                    f.count = 0;
                }
                start_print();
                UNTIL(fake_sent(&f, "G28 X Y"));
                fake_halt(&f);
                f.lose_report = f.reports + (unsigned)lost;
                DRIVE_VALUE(f.lose_reports, lost > 0, UNTIL(fake_sent(&f, "M84")));
                DRIVE_VALUE(before, f.reports, UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE));
            }
            CHECK(before <= f.reports && f.reports - before <= 2 + f.lose_reports);
            check_noticed();
            fake_stop(&f, &svc);
        }
    }
    turn_ms = 20;
}

static void test_damaged_reports(void)
{
    /* A damaged one shows neither a move nor a stop. */
    for (const char *axis = "XYZ"; *axis; ++axis) {
        start(HOME);
        if (!setjmp(ended)) {
            by_hand(works[HOME].frame);
            fake_halt(&f);
            said_done = false; /* that one was */
            f.damaged = *axis;
            by_hand(*axis == 'X' ? "GCODE<[\"G90\",\"G0 X50 F6000\"]" :
                    works[*axis == 'Y' ? MOVE_Y : MOVE_Z].frame);
        }
        CHECK(svc.status.fault && !noticed() && !said_done);
        fake_stop(&f, &svc);
    }
    /* A command that moves no axis does not wait for one. */
    start(MOVE);
    SAMPLE_FIELDS(f, lose_report, 1, lose_reports, -1U);
    if (setjmp(ended))
        fail(__FILE__, __LINE__, "fault on G90 without a report");
    by_hand("GCODE<[\"G90\"]");
    fake_stop(&f, &svc);
}

/* What a position cannot show: too short a move, and X that homes at 0. It counts as
 * done, and the next longer move ends with the fault. */
static void test_short_moves(void)
{
    start(HOME);
    if (!setjmp(ended)) {
        by_hand(works[HOME].frame);
        fake_halt(&f);
        said_done = false; /* that one was */
        by_hand("GCODE<[\"G28 X\"]");
        by_hand("GCODE<[\"G91\",\"G1 X0.3\",\"G90\"]");
        CHECK(said_done);
        DRIVE_VALUE(said_done, false, by_hand("GCODE<[\"G91\",\"G1 X0.3\",\"G90\"]"));
    }
    CHECK(!said_done);
    check_noticed();
    fake_stop(&f, &svc);
}

/* What a controller that works can report. Each work ends as usual. */
static void test_no_false_alarm(void)
{
    static const char wait[] = "M400\nM400\nM400\nM400\nM400\nM400\nM400\nM400\n";
    static const int travel[] = {0, 70, 500};
    char lines[1024];
    FOR_FIXTURE_ROWS(i, jobs, (static const struct {
        const char *before, *after; /* a wait between them */
        const char *changes;
    }),
        {usual_job, ""},
        /* Another origin, home offsets and relative moves */
        {PREHEAT APPROACH "M400\nG92 X0 Y0\n", "G1 X40 Y40 E1 F1500\n"},
        {PREHEAT APPROACH "G92 Z5\n", "G1 X40 Y40 Z5.2 E1 F1500\n"},
        {PREHEAT "M206 X1 Y-220 Z-207\n" APPROACH, "G91\nG1 X0.01 Y0.01\n"},
        /* The controller skips this arc, but reports its end. */
        {PREHEAT APPROACH "G2 X50 Y20 R20\n", "G1 X40 Y40 E1 F1500\n"},
        {PREHEAT APPROACH "G2 X20 Y50 R20\n", ""},
        /* These can change the steps for a millimeter, or are not known. */
        {PREHEAT "M501\n" APPROACH, "G1 X40 Y40 E1 F1500\n", "M501"},
        {PREHEAT "M42 P3 S1\n" APPROACH, "", "M42 P3 S1"},
    ) {
        for (int n = 0; n < 9; ++n) {
            install_job(fixture_format(lines, "%s%s%s%s", jobs[i].before, wait, jobs[i].after, wait));
            DRIVE_VALUE(idle, n, start(PRINT));
            changes = jobs[i].changes;
            f.slack = (n / 3 - 1) * 0.0625;
            DRIVE_VALUE(f.travel, travel[n % 3], CHECK(run_to_end(PRINT)));
            CHECK(!changes || run_to_end(MOVE)); /* nothing can be told, so as usual */
            /* The next job does not take M501 back. */
            install_job(usual_job);
            CHECK(!changes || strcmp(changes, "M501") || run_to_end(PRINT));
            fake_stop(&f, &svc);
        }
    }
    idle = 0;
    for (size_t work = 0; work < WORKS; ++work) {
        /* Zero travel and on-time reports are the reference above. */
        for (int n = 1; n < 4; ++n) {
            start(work);
            SAMPLE_FIELDS(f, no_count, n == 3, travel, travel[n % 3]);
            DRIVE_VALUE(f.late, n == 1 ? 200 : 0, CHECK(run_to_end(work) == (n < 3) && !noticed()));
            fake_stop(&f, &svc);
        }
    }
    /* All reports end too early, and none shows then that the moves were made. */
    for (size_t cut = 1; cut < 70; ++cut) {
        for (size_t work = 0; work < WORKS; ++work) {
            if (work == PARK || work == SWAP || (work == MATERIAL && cut % 10))
                continue;
            start(work);
            f.cut_report = cut;
            bool finished = run_to_end(work);
            CHECK(!noticed() && (finished ? cut > 50 : cut < 62 && !said_done));
            fake_stop(&f, &svc);
        }
        start(HOME);
        fake_halt(&f);
        DRIVE_VALUE(f.cut_report, cut, CHECK(!run_to_end(HOME) && !said_done));
        fake_stop(&f, &svc);
    }
}

/* A person switches it off and on, or sends M999. The same service goes on. */
static void test_works_again(void)
{
    start(PRINT);
    fake_halt(&f);
    CHECK(!run_to_end(PRINT));
    check_noticed();
    fake_restart(&f);
    RUN_STEPS(200, turn());
    svc.status.fault = 0;
    DRIVE_VALUE(svc.status.state, DENEB_PRINT_STATE_IDLE, CHECK(run_to_end(MOVE) && run_to_end(PRINT)));
    fake_stop(&f, &svc);
}

int main(void)
{
    char *folder = fixture_workdir("/tmp/deneb-stopped");
    prepend_tools(folder, getenv("PATH"));
    install_job(usual_job);
    test_stopped_before();
    test_stops_and_reports();
    test_stops_in_a_pause();
    test_stops_in_the_finish();
    test_damaged_reports();
    test_short_moves();
    test_no_false_alarm();
    test_works_again();
    assert(!unlink("uci") && !unlink(FAKE_WORK_FILE) && !chdir("/") && !rmdir(folder));
    puts("test_controller_stopped: OK");
    return 0;
}
