/* SPDX-License-Identifier: MPL-2.0 */
/* Manual moves over the serial link: from a known place, inside the machine. */
#include "fake_connect.h"
#include "buildplate_level.h"
#include "command_format.h"
#include "gcode_command.h"
#include "gcode_control.h"
#include "manual_request.h"

#include <dirent.h>
#include <inttypes.h>

enum { HOMES = DENEB_COMMAND_HOMES_FIRST, SHORT = DENEB_COMMAND_SHORTENED, REFUSED = -1 };

#define UP "MACRO<{\"macro\":\"move_buildplate_up.gcode\"}"
#define DOWN "MACRO<{\"macro\":\"move_buildplate_down.gcode\"}"
#define CENTER "MACRO<{\"macro\":\"home_and_center_head.gcode\"}"
#define RELEASE "MACRO<{\"macro\":\"home_release.gcode\"}"

static const double end[] = {223, 220, 207};
static const char axes[] = "XYZ";
static fake_connect_t f;
static deneb_print_service_t svc;

int __wrap_deneb_macro_resolve(const char *name, char *path, size_t size)
{
    return snprintf(path, size, "%s/%s", DENEB_MACRO_SOURCE, name) < (int)size ? 0 : -1;
}

static void run(int turns)
{
    while (turns-- > 0) {
        fake_turn(&f, &svc, 20);
        assert(!f.swept);
        for (int i = 0; i < 3; ++i) {
            /* Further out the controller stops with ER206. */
            assert(f.pos[i] >= -50 && f.pos[i] <= end[i] + 50);
            /* Homing alone may start from an unknown place. */
            if (!f.homed[i])
                continue;
            assert(f.at[i] >= -0.001 && f.at[i] <= end[i] + 0.001);
        }
    }
}

/* The controller calls any place 0/0/0 when it starts. */
static void power_on(void)
{
    fake_start(&f, &svc);
    f.at[0] = 100, f.at[1] = 120, f.at[2] = 147;
    run(5);
}

static int command(const char *frame)
{
    char reply[256];
    size_t from = f.count;
    (void)fake_send(&svc, frame, reply, sizeof(reply));
    int result = deneb_command_reply_result(reply, strlen(reply));
    run(30);
    assert(result >= 0 || f.count == from);
    assert(!svc.status.fault && svc.status.state != DENEB_PRINT_STATE_ERROR);
    assert(result < 0 || svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    return result;
}

static int macro(const char *lines)
{
    char reply[256];
    FILE *file = fopen("range.gcode", "w");
    assert(file && fputs(lines, file) >= 0 && !fclose(file));
    (void)deneb_gcode_control_run_file(&svc, "range.gcode", reply, sizeof(reply));
    assert(!remove("range.gcode"));
    run(30);
    return deneb_command_reply_result(reply, strlen(reply));
}

static int jog(char axis, float distance)
{
    char frame[160];
    deneb_gcode_jog_sequence_t seq;
    assert(!deneb_gcode_build_jog_sequence(axis, distance, &seq));
    assert(deneb_command_format_gcode(seq.lines, 3, frame, sizeof(frame)) > 0);
    return command(frame);
}

/* What the Web service sends for a position request. */
static int api(const char *json)
{
    char frame[160];
    deneb_gcode_motion_plan_t plan;
    assert(deneb_gcode_plan_motion_from_json(json, &plan) == DENEB_GCODE_MOTION_PLAN_OK);
    assert(plan.kind == DENEB_GCODE_MOTION_PLAN_ABSOLUTE_POSITION);
    assert(deneb_command_format_gcode(plan.absolute_lines, 2, frame, sizeof(frame)) > 0);
    return command(frame);
}

static void expect_at(double x, double y, double z)
{
    double want[] = {x, y, z};
    for (int i = 0; i < 3; ++i)
        assert(fabs(f.at[i] - want[i]) < 0.002);
}

/* These homing commands and no others went out since then. */
static void expect_homing(size_t from, const char *const *lines)
{
    for (; from < f.count; ++from)
        if (!strncmp(f.log[from], "G28", 3)) {
            assert(*lines && !strcmp(f.log[from], *lines));
            ++lines;
        }
    assert(!*lines);
}
#define HOMED(from, ...) expect_homing(from, (const char *const[]){__VA_ARGS__, NULL})
#define NOT_HOMED(from) expect_homing(from, (const char *const[]){NULL})

static void test_unknown_position(void)
{
    /* The report: switch on, 50 mm, Z up twice. */
    power_on();
    assert(jog('Z', -50) == HOMES);
    HOMED(0, "G28 Z");
    expect_at(100, 120, 157);
    size_t from = f.count;
    assert(jog('Z', -50) == 0);
    NOT_HOMED(from);
    expect_at(100, 120, 107);

    /* The plate may stand high. It goes down before the head crosses it. */
    from = f.count;
    assert(jog('X', 10) == HOMES);
    HOMED(from, "G28 Z", "G28 X");
    expect_at(10, 120, 207);
    from = f.count;
    assert(jog('Y', -10) == HOMES);
    HOMED(from, "G28 Y");
    expect_at(10, 210, 207);
    from = f.count;
    assert(jog('X', 1) == 0 && jog('Y', -1) == 0 && jog('Z', -1) == 0);
    NOT_HOMED(from);
    expect_at(11, 209, 206);
    fake_stop(&f, &svc);

    /* The buttons for the build plate, and both head axes in one move. */
    power_on();
    assert(command(UP) == HOMES);
    HOMED(0, "G28 Z");
    expect_at(100, 120, 206);
    from = f.count;
    assert(command(DOWN) == 0 && command(DOWN) == SHORT);
    NOT_HOMED(from);
    expect_at(100, 120, 207);
    assert(command("GCODE<[\"G90\",\"G1 X20 Y30 Z40 F9000\"]") == HOMES);
    HOMED(from, "G28 X Y");
    expect_at(20, 30, 40);
    fake_stop(&f, &svc);

    /* A first move toward the switch ends there. */
    power_on();
    assert(jog('Z', 10) == (HOMES | SHORT));
    assert(jog('X', -10) == (HOMES | SHORT));
    assert(jog('Y', 10) == (HOMES | SHORT));
    expect_at(0, 220, 207);
    fake_stop(&f, &svc);
}

static void test_axis_ends(void)
{
    power_on();
    assert(command(CENTER) == 0);
    HOMED(0, "G28 X Y Z");
    expect_at(105, 0, 207);
    /* The report: Home, then +50 mm in X three times. */
    assert(jog('X', 50) == 0 && jog('X', 50) == 0);
    assert(jog('X', 50) == SHORT);
    expect_at(223, 0, 207);
    assert(jog('X', 1) == SHORT && jog('Y', -1) == SHORT && jog('Z', 1) == SHORT);
    expect_at(223, 0, 207);
    for (int i = 0; i < 4; ++i)
        assert(jog('X', -50) == 0 && jog('Y', 50) == 0 && jog('Z', -50) == 0);
    assert(jog('X', -50) == SHORT && jog('Y', 50) == SHORT && jog('Z', -50) == SHORT);
    expect_at(0, 220, 0);
    assert(command(UP) == SHORT);
    expect_at(0, 220, 0);
    /* Other parts of a shortened move stay as they are. */
    assert(command("GCODE<[\"G90\",\"G0 X500 Y12.5 Z-1 F1200\"]") == SHORT);
    expect_at(223, 12.5, 0);
    assert(f.feed == 1200);
    HOMED(0, "G28 X Y Z");
    assert(command("GCODE<[\"G1 Xnan\"]") == REFUSED && command("GCODE<[\"G1 Yinf\"]") == REFUSED);
    assert(jog('X', -1) == 0);
    expect_at(222, 12.5, 0);
    fake_stop(&f, &svc);
}

/* A print that heats up at the front, whatever it finds in the controller. */
static void job(const char *lines)
{
    char reply[256];
    bool parked = false;
    FILE *file = fopen("range.gcode", "w");
    assert(file && fputs(lines, file) >= 0 && !fclose(file));
    assert(!fake_send(&svc, "JOB<{\"file\":\"range.gcode\"}", reply, sizeof(reply)));
    for (int i = 0; i < 2000 && svc.status.state != DENEB_PRINT_STATE_COMPLETE; ++i) {
        fake_turn(&f, &svc, 20);
        if (!strcmp(f.log[f.count - 1], "G0 X105 Y0 F9000")) {
            expect_at(105, 0, 207);
            assert(!f.swept);
            parked = true;
        }
    }
    assert(svc.status.state == DENEB_PRINT_STATE_COMPLETE && parked);
    assert(!remove("range.gcode"));
    f.swept = 0; /* at the end the head goes home above the print */
}

/* The head homes by itself only when the plate is down. */
static void test_head_homing(void)
{
    static const char *const lines[] = {"G28", "G28 X", "G28 Y", "G28 X Y", "G28 Y0"};
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i) {
        char frame[64];
        snprintf(frame, sizeof(frame), "GCODE<[\"%s\"]", lines[i]);
        power_on();
        assert(command(frame) == HOMES);
        HOMED(0, "G28 Z", lines[i]);
        size_t from = f.count;
        assert(command(frame) == 0);
        HOMED(from, lines[i]);
        assert(jog('Z', -1) == 0);
        from = f.count;
        assert(command(frame) == HOMES);
        HOMED(from, "G28 Z", lines[i]);
        assert(command("GCODE<[\"M84 Z\"]") == 0);
        from = f.count;
        assert(command(frame) == HOMES);
        HOMED(from, "G28 Z", lines[i]);
        assert(f.at[2] == 207);
        fake_stop(&f, &svc);
    }
    /* The controller lowers the plate for these by itself. */
    static const char *const all[] = {"G28 Z", "G28 X Z", "G28 X Y Z", "G28 X0 Y0 Z0"};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); ++i) {
        char frame[64];
        snprintf(frame, sizeof(frame), "GCODE<[\"%s\"]", all[i]);
        power_on();
        assert(command(frame) == 0);
        HOMED(0, all[i]);
        fake_stop(&f, &svc);
    }
}

/* After a Stop the plate can stand right under the head, next to the part. */
static void test_plate_first(void)
{
    static const char *const frames[] = {CENTER, RELEASE, "GCODE<[\"G28\"]"};
    for (size_t i = 0; i < 2 * sizeof(frames) / sizeof(frames[0]); ++i) {
        size_t request = i / 2;
        power_on();
        f.at[2] = 5;
        if (i % 2)
            assert(command("GCODE<[\"G90\",\"G1 X50 Y60 Z5 F6000\"]") == HOMES);
        size_t from = f.count;
        assert(command(frames[request]) == (request == 2 ? HOMES : 0));
        if (request == 2)
            HOMED(from, "G28 Z", "G28");
        else
            HOMED(from, "G28 X Y Z");
        expect_at(request ? 0 : 105, request ? 220 : 0, 207);
        fake_stop(&f, &svc);
    }
    power_on();
    f.at[2] = 5;
    job("G1 X10 Y10 Z5 F6000\n");
    fake_stop(&f, &svc);
}

/* The position request of the Web API, from its JSON text to the controller. */
static void test_api_position(void)
{
    power_on();
    assert(api("{\"z\":10}") == HOMES);
    HOMED(0, "G28 Z");
    expect_at(100, 120, 10);
    assert(f.feed == 9000);
    assert(api("{\"x\":105.25,\"y\":12.345,\"z\":100.004,\"speed\":12.5}") == HOMES);
    expect_at(105.25, 12.345, 100.004);
    assert(f.feed == 750);
    size_t from = f.count;
    assert(api("{\"x\":-0.0,\"y\":219.999,\"z\":0.05}") == 0);
    expect_at(0, 219.999, 0.05);
    assert(api("{\"x\":123.456,\"speed\":300}") == 0 && f.feed == 18000);
    expect_at(123.456, 219.999, 0.05);
    NOT_HOMED(from);
    fake_stop(&f, &svc);
}

/* A home offset of one print does not move the next one. */
static void test_offset_before_job(void)
{
    power_on();
    job("M206 X10 Y-5 Z-3\nG1 X10 Y10 Z5 F6000\n");
    assert(f.offset[0] == 10);
    job("G1 X10 Y10 Z5 F6000\n");
    for (int i = 0; i < 3; ++i)
        assert(f.offset[i] == 0);
    fake_stop(&f, &svc);
}

/* Everything after which the head or the plate can stand somewhere else. */
static void test_position_lost(void)
{
    char reply[256];
    size_t from;

    power_on();
    assert(command(RELEASE) == 0);
    from = f.count;
    assert(jog('Z', -50) == HOMES);
    HOMED(from, "G28 Z");
    from = f.count;
    assert(command("GCODE<[\"M107\"]") == 0 && jog('Z', -1) == 0);
    NOT_HOMED(from);
    assert(command("GCODE<[\"M18 Z\"]") == 0 && jog('Z', -1) == HOMES);

    /* The plate can be anywhere now, also right under the head. */
    assert(jog('X', 10) == HOMES && jog('Y', -10) == HOMES);
    from = f.count;
    assert(command("GCODE<[\"M84 Z\"]") == 0 && jog('X', 1) == HOMES && jog('Y', -1) == 0);
    HOMED(from, "G28 Z");
    assert(command("GCODE<[\"M18 X\"]") == 0 && jog('Z', -1) == 0 && jog('X', 1) == HOMES);
    /* This releases the feeder alone. */
    from = f.count;
    assert(macro("M84 E\n") == 0 && macro("M18 E0\n") == 0);
    assert(jog('X', 1) == 0 && jog('Z', -1) == 0);
    NOT_HOMED(from);
    /* A command that this service does not know. */
    assert(command("GCODE<[\"M42 P13 S0\"]") == 0 && jog('Z', -1) == HOMES);

    /* A file can leave its own zero in the controller. */
    assert(f.offset[0] == 0);
    f.offset[0] = 10, f.offset[2] = -5;
    deneb_gcode_control_position_lost(&svc);
    assert(command(CENTER) == 0);
    expect_at(105, 0, 207);
    assert(command("GCODE<[\"G90\",\"G1 X0 Z0\"]") == 0);
    expect_at(0, 0, 0);

    /* So can a service that stopped halfway leave its relative moves. */
    deneb_gcode_control_position_lost(&svc);
    f.relative = true;
    from = f.count;
    assert(command("GCODE<[\"G28\"]") == HOMES && command("GCODE<[\"G1 X20 Y30\"]") == 0);
    HOMED(from, "G28 Z", "G28");
    expect_at(20, 30, 207);

    /* Stop interrupts a move somewhere on its way. */
    assert(!fake_send(&svc, "GCODE<[\"G91\",\"G1 Z-50 F300\",\"G90\"]", reply, sizeof(reply)));
    fake_turn(&f, &svc, 20);
    assert(!fake_send(&svc, "ABORT<{}", reply, sizeof(reply)));
    run(60);
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLED);
    from = f.count;
    assert(jog('Z', -1) == HOMES);
    HOMED(from, "G28 Z");

    /* A controller that started again refuses the next number. */
    from = f.count;
    char refusal[128];
    assert(jog('Z', -1) == 0);
    snprintf(refusal, sizeof(refusal), "Error:ProtoError:Sequence number is unexpected "
             "(received, expected): 9,%u\n", svc.flow.next_sequence);
    assert(write(f.fd, refusal, strlen(refusal)) == (ssize_t)strlen(refusal));
    run(5);
    NOT_HOMED(from);
    assert(jog('Z', -1) == HOMES);
    assert(jog('Z', -1) == 0);
    fake_restart(&f);
    run(5);
    assert(jog('Z', -1) == HOMES);

    /* A job ends with the motors released. */
    job("G28\nG1 X10 Y10 Z5 F6000\n");
    from = f.count;
    svc.status.plate_id = 42; /* the finished part is still on the plate */
    assert(jog('Z', -1) == REFUSED && jog('X', 1) == REFUSED);
    assert(f.count == from);
    svc.status.plate_id = 0;
    assert(jog('Z', -1) == HOMES);
    HOMED(from, "G28 Z");

    /* A restarted service knows nothing about the controller's position. */
    assert(jog('Z', -1) == 0);
    int fd = svc.serial.fd;
    deneb_print_service_init(&svc);
    svc.serial.fd = fd;
    svc.serial_ready = 1;
    run(500); /* the first probe agrees on the packet number again */
    assert(jog('Z', -1) == HOMES);

    /* A fault leaves the motors as they were. */
    svc.status.fault = 1;
    run(5);
    svc.status.fault = 0;
    svc.status.state = DENEB_PRINT_STATE_IDLE;
    svc.status.manual_state = DENEB_MANUAL_COMPLETE;
    run(5);
    assert(jog('Z', -1) == HOMES);
    fake_stop(&f, &svc);
}

/* A mode that one request sets counts for the next one, until it is lost. */
static void test_mode_alone(void)
{
    enum { NOTHING, G90, RESTART, JOB, LOST, CASES };
    static const struct {
        const char *move;
        double relative[2], absolute; /* after one and two moves, or any number */
    } moves[] = {
        {"G1 Z10", {207, 207}, 10}, {"G1 Z-10", {197, 187}, 0},
        {"G1 X10", {10, 20}, 10}, {"G0 Y-10 F9000", {210, 200}, 0},
    };
    for (int between = 0; between < CASES; ++between)
        for (size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); ++i) {
            char frame[64];
            long axis = strchr(axes, moves[i].move[3]) - axes;
            power_on();
            assert(command("GCODE<[\"G91\"]") == 0);
            if (between == G90) {
                assert(command("GCODE<[\"G90\"]") == 0);
            } else if (between == RESTART) {
                fake_restart(&f);
                run(5);
            } else if (between == LOST) {
                deneb_gcode_control_position_lost(&svc);
            } else if (between == JOB) {
                job("G1 X10 Y10 Z5 F6000\n");
            }
            snprintf(frame, sizeof(frame), "GCODE<[\"%s\"]", moves[i].move);
            for (int n = 0; n < 2; ++n) {
                double want = between == NOTHING ? moves[i].relative[n] : moves[i].absolute;
                assert(command(frame) >= 0);
                assert(fabs(f.at[axis] - want) < 0.001);
                assert(svc.manual_position.at[axis] == (float)want);
                assert(f.relative == (between == NOTHING));
            }
            fake_stop(&f, &svc);
        }
}

/* No installed macro that moves depends on the mode before it. */
static void test_macros_after_mode(void)
{
    unsigned moving = 0;
    DIR *dir = opendir(DENEB_MACRO_SOURCE);
    assert(dir);
    for (const struct dirent *entry; (entry = readdir(dir));) {
        char path[512], lines[1024];
        double place[2][3];
        bool moves = false;
        if (!strstr(entry->d_name, ".gcode"))
            continue;
        snprintf(path, sizeof(path), "%s/%s", DENEB_MACRO_SOURCE, entry->d_name);
        FILE *file = fopen(path, "r");
        assert(file);
        lines[fread(lines, 1, sizeof(lines) - 1, file)] = '\0';
        assert(feof(file) && !fclose(file));
        for (int relative = 0; relative < 2; ++relative) {
            power_on();
            assert(command("GCODE<[\"G90\",\"G1 X50 Y60 Z70 F6000\"]") == HOMES);
            assert(command(relative ? "GCODE<[\"G91\"]" : "GCODE<[\"G90\"]") == 0);
            size_t from = f.count;
            /* This one homes the head with the plate still up. */
            assert(macro(lines) == (strcmp(entry->d_name, "print_finish.gcode") ? 0 : HOMES));
            for (; from < f.count; ++from)
                moves |= deneb_manual_position_needed(f.log[from]);
            assert(!moves || (!f.relative && !svc.manual_position.relative));
            memcpy(place[relative], f.at, sizeof(place[0]));
            fake_stop(&f, &svc);
        }
        assert(!memcmp(place[0], place[1], sizeof(place[0])));
        moving += moves;
    }
    assert(!closedir(dir) && moving >= 10);
}

static double random_number(void)
{
    static unsigned long long seed = 1;
    seed = seed * 6364136223846793005ull + 1442695040888963407ull;
    return (double)(seed >> 40) / (1 << 24);
}

static void random_line(char *line, size_t size)
{
    static const char *const fixed[] = {
        "G90", "G91", "G90", "G91", "G28", "G28 X", "G28 Y", "G28 Z", "G28 X Y", "G28 X0 Z0",
        "M84", "M84 X", "M18 Y", "M84 Z", "M84 X Z", "M84 E", "M107"
    };
    size_t pick = (size_t)(random_number() * 2 * sizeof(fixed) / sizeof(fixed[0]));
    if (pick < sizeof(fixed) / sizeof(fixed[0])) {
        snprintf(line, size, "%s", fixed[pick]);
        return;
    }
    size_t len = (size_t)snprintf(line, size, random_number() < 0.5 ? "G0" : "G1");
    /* No E: a macro that moves filament is refused. */
    for (const char *axis = "XYZ"; *axis; ++axis)
        if (random_number() < 0.4)
            len += (size_t)snprintf(line + len, size - len, " %c%.2f", *axis,
                                    random_number() * 340 - 60);
}

/* Where the head and the plate should be, by the rules alone. */
typedef struct {
    double at[3];
    bool known[3], relative;
} place_t;

static void place_home(place_t *w, int axis)
{
    static const double home[] = {0, 220, 207};
    w->at[axis] = home[axis];
    w->known[axis] = true;
}

static void place_after(place_t *w, const char *line)
{
    bool named[3];
    for (int i = 0; i < 3; ++i)
        named[i] = strchr(line, axes[i]);
    if (!strcmp(line, "G90") || !strcmp(line, "G91")) {
        w->relative = line[2] == '1';
    } else if (!strncmp(line, "G28", 3)) {
        if (!w->known[2] || w->at[2] < end[2])
            place_home(w, 2);
        for (int i = 0; i < 3; ++i)
            if (named[i] || !line[3])
                place_home(w, i);
    } else if (!strncmp(line, "M84", 3) || !strncmp(line, "M18", 3)) {
        for (int i = 0; i < 3; ++i)
            if (named[i] || !line[3])
                w->known[i] = false;
    } else if (line[0] == 'G' && (named[0] || named[1] || named[2])) {
        bool head = (named[0] && !w->known[0]) || (named[1] && !w->known[1]);
        if (!w->known[2] || head)
            place_home(w, 2);
        for (int i = 0; i < 3; ++i) {
            double value;
            if (named[i] && !w->known[i])
                place_home(w, i);
            if (fake_word(line, axes[i], &value))
                w->at[i] = fmin(fmax(w->relative ? w->at[i] + value : value, 0), end[i]);
        }
    }
}

/* Any requests at all: the rules, the service and the controller agree on the
 * mode, the known axes and the place, and nothing leaves the machine (run). */
static void test_random_requests(void)
{
    const deneb_manual_position_t *p = &svc.manual_position;
    unsigned moved = 0, notes = 0, alone = 0;
    place_t want = {0};
    power_on();
    for (int n = 0; n < 5000; ++n) {
        double chance = random_number();
        if (chance < 0.1) {
            fake_restart(&f);
            run(2);
        } else if (chance < 0.2) {
            /* As a print or a Stop leaves the controller. */
            deneb_gcode_control_position_lost(&svc);
            f.relative = random_number() < 0.5;
            f.offset[2] = random_number() * 20 - 10;
        }
        if (chance < 0.2)
            want = (place_t){0};
        /* Without its motor an axis can be pushed anywhere. */
        for (int i = 0; i < 3; ++i)
            if (!f.homed[i])
                f.at[i] = random_number() * end[i];

        bool relative = want.relative, ready = p->ready;
        char lines[256] = "";
        for (int count = 1 + (int)(random_number() * 4); count > 0; --count) {
            size_t len = strlen(lines);
            random_line(lines + len, sizeof(lines) - len - 1);
            place_after(&want, lines + len);
            strcat(lines, "\n");
        }
        f.count = 0;
        int result = macro(lines);
        assert(result >= 0);
        notes |= (unsigned)result;
        alone += relative && !ready && p->ready;
        for (size_t i = 0; i < f.count; ++i)
            moved += f.log[i][0] == 'G' && f.log[i][1] <= '1';
        for (int i = 0; i < 3; ++i) {
            assert(p->known[i] == want.known[i] && (f.homed[i] || !p->known[i]));
            if (p->known[i])
                assert(fabs(f.at[i] - want.at[i]) < 0.002 && fabs(p->at[i] - want.at[i]) < 0.002 &&
                       fabs(f.pos[i] - want.at[i]) < 0.002);
        }
        assert(p->relative == want.relative);
        assert(!p->ready || (f.relative == want.relative && !f.offset[2]));
    }
    /* Both notes, many moves, and G91 before the first of them. */
    assert(moved > 4000 && notes == (HOMES | SHORT) && alone > 10);
    fake_stop(&f, &svc);
}

/* The controller starts again after so many turns of a jog, and takes the next
 * packet as if nothing had happened. */
static void test_restart_during_move(void)
{
    static const char first[] = "GCODE<[\"G91\",\"G1 Z-50 F300\",\"G90\"]";
    for (int turns = 0; turns < 3; ++turns)
        for (int homed = 0; homed < 2; ++homed) {
            char reply[256];
            power_on();
            if (homed)
                assert(command(CENTER) == 0);
            assert(!fake_send(&svc, first, reply, sizeof(reply)));
            for (int i = 0; i < turns; ++i)
                fake_turn(&f, &svc, 20);
            bool busy = svc.gcode_queue_active;
            assert(busy || turns);
            fake_restart(&f);
            size_t from = f.count;
            for (int i = 0; i < 100; ++i)
                fake_turn(&f, &svc, 20);
            NOT_HOMED(from);
            for (; from < f.count; ++from)
                assert(strncmp(f.log[from], "G1", 2));
            assert(svc.status.state == (busy ? DENEB_PRINT_STATE_ERROR : DENEB_PRINT_STATE_IDLE));
            assert(svc.status.manual_state == (busy ? DENEB_MANUAL_ERROR : DENEB_MANUAL_COMPLETE));
            fake_stop(&f, &svc);
        }
}

/* Moves count as the controller reads them, and what it reads must not change
 * where an axis has its zero or its ends. */
static void test_lines(void)
{
    static const char *const refused[] = {
        "G92 X0", "G92 Z5", "G92", "G28 Z10", "G28 X0 Y5", "M206 Z1", "M0206 X1", "M206",
        "M12000 X300", "M12001 Z-20", "M12004 Z1", "G20", "G29", "G2 X223 Y20 I0 J3.75", "G3 X1"
    };
    size_t from;

    power_on();
    assert(command(CENTER) == 0);
    from = f.count;
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) {
        char frame[96];
        /* Without an axis G92 changes nothing. */
        int expect = strcmp(refused[i], "G92") ? REFUSED : 0;
        snprintf(frame, sizeof(frame), "GCODE<[\"G90\",\"%s\"]", refused[i]);
        assert(command(frame) == expect);
        snprintf(frame, sizeof(frame), "G90\n%s\n", refused[i]);
        assert(macro(frame) == expect);
    }
    assert(macro("M2060e-1 X5\n") == REFUSED && macro("M206E0 X5\n") == REFUSED);
    assert(macro("G92 E0\n") == 0 && command("GCODE<[\"G28 X0\"]") == 0);
    HOMED(from, "G28 X0");
    expect_at(0, 0, 207);

    /* Comments, line numbers, spaces, small letters and exponents. */
    from = f.count;
    assert(macro("G1 X5 ; Y9 Z9\nN7 G01Z2e2\nN8G0 Y 7*12\nG1 x50\n") == 0);
    expect_at(5, 7, 200);
    assert(command("GCODE<[\"G1 X6 ; Y9 Z9\",\"g1 X50\"]") == 0);
    expect_at(6, 7, 200);
    assert(macro("N9 G01 X1e3 Y0x10\n") == SHORT);
    expect_at(223, 0, 200);
    NOT_HOMED(from);

    /* Commands between G91 and the move leave the move relative. */
    static const char *const between[] = {"M220 S100", "M42 P13 S0", "M117 G90", "T0", "M114"};
    for (size_t i = 0; i < sizeof(between) / sizeof(between[0]); ++i) {
        char frame[96];
        double y = f.at[1];
        snprintf(frame, sizeof(frame), "GCODE<[\"G91\",\"%s\",\"G1 Y10\",\"G90\"]", between[i]);
        if (strncmp(between[i], "M42", 3)) {
            assert(command(frame) == 0);
            expect_at(223, y + 10, 200);
        } else {
            assert(command(frame) == (HOMES | SHORT));
            expect_at(223, 220, 207);
            assert(command("GCODE<[\"G90\",\"G1 X223 Y20 Z200\"]") == HOMES);
        }
    }
    fake_stop(&f, &svc);
}

static uint64_t level(unsigned step, uint64_t previous)
{
    char frame[192] = "MACRO<";
    assert(!deneb_buildplate_level_payload(step, previous, deneb_manual_request_now(),
                                           frame + 6, sizeof(frame) - 6));
    fake_now_ms++;
    return command(frame) == 0 ? svc.status.manual_id : 0;
}

/* The wizard homes by itself, and its first step only. */
static void test_level(void)
{
    power_on();
    uint64_t id = level(DENEB_BUILDPLATE_LEVEL_STEP_1, 0);
    assert(id);
    HOMED(0, "G28 Z", "G28 X Y");
    expect_at(122, 216, 0.1);
    assert((id = level(DENEB_BUILDPLATE_LEVEL_STEP_2, id)));
    expect_at(222, 40, 0.1);
    /* After a restart of the controller the next step is refused. */
    fake_restart(&f);
    run(5);
    size_t from = f.count;
    assert(!level(DENEB_BUILDPLATE_LEVEL_STEP_3, id) && f.count == from);
    assert(level(DENEB_BUILDPLATE_LEVEL_STEP_1, 0));
    HOMED(from, "G28 Z", "G28 X Y");
    /* Left at the plate, the head does not cross it. */
    assert(jog('X', 10) == 0);
    expect_at(132, 216, 0.1);
    fake_stop(&f, &svc);
}

int main(void)
{
    test_unknown_position();
    test_axis_ends();
    test_head_homing();
    test_plate_first();
    test_api_position();
    test_offset_before_job();
    test_position_lost();
    test_mode_alone();
    test_macros_after_mode();
    test_random_requests();
    test_restart_during_move();
    test_lines();
    test_level();
    return 0;
}
