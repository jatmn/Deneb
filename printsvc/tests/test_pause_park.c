/* SPDX-License-Identifier: MPL-2.0 */
/* Runs whole jobs through the service against a controller that keeps its own
 * position, modes, temperatures and filament. The measure for every pause is
 * the print itself: each job line must start and end at the same place, with
 * the same filament and speed, as in a run without a pause. */
#include "crc.h"
#include "ipc_zmq.h"
#include "motion_policy.h"
#include "position_tracker.h"
#include "service.h"

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

enum { X, Y, Z, E };
#define UUID "11111111-2222-4333-8444-555555555555"
#define LINES 160

static long long now_ms;
long long __wrap_deneb_service_context_monotonic_ms(void) { return now_ms; }
void __wrap_deneb_print_job_file_clear_active_thumbnail(void) {}

typedef struct {
    char command[96];
    float from[4], to[4]; /* millimetres on the machine, E as fed filament */
    float feedrate;
} trace_t;

static struct {
    int fd;
    uint8_t expected; /* sequence */
    uint8_t rx[4096];
    size_t rx_len;
    float logical[4], origin[3], filament, feedrate;
    float planned[4]; /* stays behind the reported position after a skipped arc */
    bool relative, e_relative, released;
    long long drain_ms, busy_until; /* how long each M400 takes */
    float nozzle, nozzle_target, bed, bed_target;
    trace_t job[LINES];
    int job_lines;
    bool paused; /* set by the test while no job line may arrive */
    int received; /* commands since the pause began */
    char moves[32][96];
    int move_count, stop_count, moves_after_stop;
    /* Trouble, counted in commands since the pause began, from 1 */
    int lose_reply, lose_command, corrupt, garble_position, shift_position;
    const char *lose_line;
    bool status_poll; /* the lost reply or corrupt command was only M105 */
    float lowest_travel, most_filament;
} c;

static deneb_print_service_t svc;
static int wire[2];
static char path[] = "/tmp/deneb-pause-XXXXXX.gcode";

static bool word(const char *line, char letter, float *value)
{
    const char *p = strchr(line + 1, letter);
    if (p)
        *value = strtof(p + 1, NULL);
    return p;
}

static void machine(float out[4])
{
    for (int i = X; i <= Z; i++)
        out[i] = c.planned[i] + c.origin[i];
    out[E] = c.filament;
}

/* The same steps in the same precision as mc_arc() in the published firmware. */
static bool arc_skipped(const char *line, const float next[4])
{
    float i = 0, j = 0;
    (void)word(line, 'I', &i);
    (void)word(line, 'J', &j);
    float center_x = c.logical[X] + i, center_y = c.logical[Y] + j;
    float x = next[X] - center_x, y = next[Y] - center_y;
    float angle = atan2f(-i * y + j * x, -i * x - j * y);
    if (angle < 0)
        angle += 2 * (float)M_PI;
    if (line[1] == '2')
        angle -= 2 * (float)M_PI;
    return hypotf(angle * hypotf(i, j), next[Z] - c.logical[Z]) < 0.001f;
}

static void move(const char *line)
{
    float next[4], value, from[4], to[4];
    memcpy(next, c.logical, sizeof(next));
    for (int i = X; i <= E; i++) {
        if (word(line, "XYZE"[i], &value))
            next[i] = value + (c.relative || (i == E && c.e_relative) ? next[i] : 0);
    }
    if (word(line, 'F', &value) && value > 0)
        c.feedrate = value;
    machine(from);
    /* The next move makes up for whatever a skipped arc left out. */
    if ((line[1] != '2' && line[1] != '3') || !arc_skipped(line, next)) {
        if (c.nozzle >= 170) /* the controller drops cold extrusion but counts it */
            c.filament += next[E] - c.planned[E];
        memcpy(c.planned, next, sizeof(next));
    }
    memcpy(c.logical, next, sizeof(next));
    machine(to);
    assert(!c.released);
    assert(to[X] >= 0 && to[X] <= 223 && to[Y] >= 0 && to[Y] <= 220 && to[Z] >= 0 && to[Z] <= 205);
    if (c.stop_count)
        c.moves_after_stop++;
    if (!c.paused) {
        assert(c.job_lines < LINES);
        trace_t *t = &c.job[c.job_lines++];
        snprintf(t->command, sizeof(t->command), "%s", line);
        memcpy(t->from, from, sizeof(from));
        memcpy(t->to, to, sizeof(to));
        t->feedrate = c.feedrate;
        return;
    }
    assert(c.move_count < 32);
    snprintf(c.moves[c.move_count++], sizeof(c.moves[0]), "%s", line);
    if ((from[X] != to[X] || from[Y] != to[Y]) && to[Z] < c.lowest_travel)
        c.lowest_travel = to[Z];
    assert(from[Z] == to[Z] || (from[X] == to[X] && from[Y] == to[Y]));
    assert(c.filament <= c.most_filament + 0.001f);
}

static void execute(const char *line, char *reply, size_t size)
{
    float value = 0;
    int code = atoi(line + 1);
    *reply = 0;
    if (*line == 'G' && code <= 3) {
        move(line);
    } else if (!strncmp(line, "G28", 3)) {
        bool all = !strpbrk(line + 3, "XYZ");
        for (int i = X; i <= Z; i++) {
            if (all || strchr(line + 3, "XYZ"[i])) {
                c.origin[i] = 0;
                c.logical[i] = c.planned[i] = (const float[]){0, 220, 205}[i];
            }
        }
        c.released = false;
        assert(!c.paused);
    } else if (!strcmp(line, "G90") || !strcmp(line, "G91")) {
        c.relative = line[2] == '1';
    } else if (!strncmp(line, "G92", 3)) {
        for (int i = X; i <= E; i++) {
            if (!word(line, "XYZE"[i], &value))
                continue;
            if (i < E)
                c.origin[i] += c.planned[i] - value;
            c.logical[i] = c.planned[i] = value;
        }
    } else if (!strcmp(line, "M82") || !strcmp(line, "M83")) {
        c.e_relative = line[2] == '3';
    } else if (!strncmp(line, "M104", 4)) {
        assert(word(line, 'S', &c.nozzle_target));
    } else if (!strncmp(line, "M140", 4)) {
        assert(word(line, 'S', &c.bed_target));
    } else if (!strcmp(line, "M105")) {
        snprintf(reply, size, "T0:%.1f /%.1f @0 B%.1f /%.1f @0\n", c.nozzle, c.nozzle_target,
                 c.bed, c.bed_target);
    } else if (!strcmp(line, "M114")) {
        bool shift = c.shift_position && c.received == c.shift_position;
        if (c.garble_position && c.received == c.garble_position)
            snprintf(reply, size, "X:%.2f Y:abc\n", c.logical[X]);
        else
            snprintf(reply, size, "X:%.2f Y:%.2f Z:%.2f E:%.2f R0:0.000 count \n",
                     c.logical[X], c.logical[Y], c.logical[Z] + (shift ? 0.1f : 0), c.logical[E]);
    } else if (!strcmp(line, "M84")) {
        c.released = true;
    } else if (!strcmp(line, "M401")) {
        c.stop_count++;
    }
}

static void answer(char code, uint8_t sequence)
{
    char packet[16];
    snprintf(packet, sizeof(packet), "%c%02X%02X", code, sequence, 16);
    snprintf(packet + 5, sizeof(packet) - 5, "%02X\n", deneb_crc8((const uint8_t *)packet, 5));
    assert(write(c.fd, packet, 8) == 8);
}

static void sequence_error(unsigned received)
{
    char error[128];
    int size = snprintf(error, sizeof(error), "Error:ProtoError:Sequence number is unexpected "
                        "(received, expected): %u,%u\n", received, c.expected);
    assert(write(c.fd, error, (size_t)size) == size);
    answer('r', c.expected);
}

static void controller_run(void)
{
    ssize_t n;
    while (c.fd >= 0 && (n = read(c.fd, c.rx + c.rx_len, sizeof(c.rx) - c.rx_len)) > 0)
        c.rx_len += (size_t)n;
    while (c.rx_len >= 6) {
        if (c.rx[0] != 0xff || c.rx[1] != 0xff || (c.rx[2] == 0xff && c.rx_len > 1)) {
            memmove(c.rx, c.rx + 1, --c.rx_len); /* start mark of a resend */
            continue;
        }
        size_t len = c.rx[3];
        if (c.rx_len < len + 6)
            return;
        char line[256], report[128];
        uint8_t sequence = c.rx[2];
        memcpy(line, c.rx + 4, len);
        line[len] = 0;
        if (c.drain_ms && sequence == c.expected && !strcmp(line, "M400")) {
            if (!c.busy_until)
                c.busy_until = now_ms + c.drain_ms;
            if (now_ms < c.busy_until)
                return;
            c.busy_until = 0;
        }
        c.rx_len -= len + 6;
        memmove(c.rx, c.rx + len + 6, c.rx_len);
        if (sequence != c.expected) {
            sequence_error(sequence);
            continue;
        }
        c.received++;
        if (c.received == c.lose_reply || c.received == c.corrupt)
            c.status_poll = !strcmp(line, "M105");
        if (c.received == c.lose_command)
            continue;
        if (c.lose_line && !strcmp(line, c.lose_line)) {
            c.lose_line = NULL;
            sequence_error(sequence + 1);
            continue;
        }
        if (c.received == c.corrupt) {
            answer('r', sequence);
            continue;
        }
        c.expected = (uint8_t)((sequence + 1) % 255);
        execute(line, report, sizeof(report));
        assert(write(c.fd, report, strlen(report)) == (ssize_t)strlen(report));
        if (c.received != c.lose_reply)
            answer('o', sequence);
    }
}

static float toward(float from, float to, float up, float down)
{
    return from < to ? fminf(from + up, to) : fmaxf(from - down, to);
}

static void step(void)
{
    now_ms += 50;
    c.nozzle = toward(c.nozzle, c.nozzle_target > 0 ? c.nozzle_target : 20, 10, 2);
    c.bed = toward(c.bed, c.bed_target > 0 ? c.bed_target : 20, 5, 1);
    (void)deneb_print_service_poll_motion(&svc);
    (void)deneb_print_service_poll_job(&svc);
    controller_run();
}

static int request(const char *verb, char *reply, size_t size)
{
    char frame[96];
    snprintf(frame, sizeof(frame), "%s<{}", verb);
    return deneb_printsvc_ipc_handle_frame(&svc, frame, reply, size);
}

static void start(const char *job)
{
    char frame[256], reply[256];
    int fd = mkstemps(path, 6);
    assert(fd >= 0 && write(fd, job, strlen(job)) == (ssize_t)strlen(job) && !close(fd));
    memset(&c, 0, sizeof(c));
    c.nozzle = c.bed = 20;
    c.released = true;
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire));
    c.fd = wire[1];
    deneb_print_service_init(&svc);
    svc.serial.fd = wire[0];
    svc.serial_ready = 1;
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\",\"uuid\":\"" UUID "\"}", path);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)));
}

static void end(void)
{
    deneb_print_service_close(&svc);
    if (c.fd >= 0)
        close(c.fd);
    unlink(path);
    memcpy(strrchr(path, '.') - 6, "XXXXXX", 6);
}

static void stuck(int line)
{
    fprintf(stderr, "line %d: state %d, %d job lines, error %s\n", line, (int)svc.status.state,
            c.job_lines, svc.status.error.detail);
    abort();
}

#define RUN_UNTIL(condition) do { \
    for (int steps_ = 0; !(condition); step()) { \
        if (++steps_ > 20000) \
            stuck(__LINE__); \
    } \
} while (0)

/* The first moves belong to preparation: "G0 X105 Y0" and "G0 F9000". */
static void print_lines(int lines)
{
    RUN_UNTIL(c.job_lines >= lines + 2 && svc.status.state == DENEB_PRINT_STATE_PRINTING &&
              !svc.heater_wait.active);
}

static void pause_job(void)
{
    char reply[256];
    assert(!request("PAUSE", reply, sizeof(reply)));
    c.paused = true;
    c.received = c.move_count = 0;
    c.lowest_travel = INFINITY;
    c.most_filament = c.filament;
}

static void resume_job(void)
{
    char reply[256];
    assert(!request("RESUME", reply, sizeof(reply)));
    c.received = 0;
}

/* The controller reads after the service writes, so the job lines sent with
 * the change to printing arrive only after this returns. */
static void wait_resumed(void)
{
    for (int i = 0; svc.status.state != DENEB_PRINT_STATE_PRINTING; i++) {
        assert(i < 20000);
        now_ms += 50;
        c.nozzle = toward(c.nozzle, c.nozzle_target > 0 ? c.nozzle_target : 20, 10, 2);
        (void)deneb_print_service_poll_motion(&svc);
        assert(svc.status.state != DENEB_PRINT_STATE_ERROR);
        if (svc.status.state == DENEB_PRINT_STATE_PRINTING)
            c.paused = false;
        (void)deneb_print_service_poll_job(&svc);
        controller_run();
    }
}

static void print_rest(void)
{
    RUN_UNTIL(svc.finish_cleanup_pending);
}

static trace_t reference[LINES];
static int reference_lines;

static void print_reference(const char *job)
{
    start(job);
    print_rest();
    memcpy(reference, c.job, sizeof(reference));
    reference_lines = c.job_lines;
    end();
}

static void check_print(void)
{
    assert(c.job_lines == reference_lines);
    for (int i = 0; i < reference_lines; i++) {
        const trace_t *a = &reference[i], *b = &c.job[i];
        assert(!strcmp(a->command, b->command) && a->feedrate == b->feedrate);
        for (int axis = X; axis <= E; axis++) {
            assert(fabsf(a->from[axis] - b->from[axis]) < 0.001f);
            assert(fabsf(a->to[axis] - b->to[axis]) < 0.001f);
        }
    }
}

static void check_parked(float lift_to, float pulled_back)
{
    float at[4];
    machine(at);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED && !svc.status.fault);
    assert(at[X] == 5 && at[Y] == 10 && fabsf(at[Z] - lift_to) < 0.001f);
    assert(fabsf(c.most_filament - at[E] - pulled_back) < 0.001f);
    assert(c.nozzle_target == 0 && svc.status.head_t_set == 0 && c.bed_target == 60);
    assert(svc.status.bed_t_set == 60 && !c.released && !c.stop_count);
    assert(c.lowest_travel >= lift_to - 0.001f);
}

static void check_held(float bed)
{
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED && !svc.status.fault);
    assert(!c.move_count && c.nozzle_target == 0 && c.bed_target == bed);
}

#define HEAT "M140 S60\nM109 S210\n"
/* Travel, extrusion, retracts, a changed origin for E and both arc forms. */
static const char absolute[] = HEAT "M82\nG92 E0\nM107\n;LAYER:0\n"
    "G0 F9000 X90.125 Y90 Z0.2\nG1 F1500 E0.5\nG1 F2400 X130 Y90 E2.50001\nM106 S255\n"
    "G1 X130 Y130 E4.5\nG1 F1500 E-2\nG0 F7200 X100 Y100\nG1 F1500 E4.5\n"
    "G2 X110 Y110 I10 J0 E5.123 F1800\nG3 X100 Y100 I0 J-10 E5.75\nG92 E0\n;LAYER:1\n"
    "G0 Z0.6 F1200\nG0 X20 Y15 F9000\nG0 Z0.4 F1200\nG1 X30 Y15 E0.7 F2400\nM400\n"
    "G1 X30 Y25 E1.4\nM104 S205\nG1 X20 Y25 E2.1\n";
static const char relative_e[] = HEAT "M83\n;LAYER:0\nG0 F9000 X90 Y90 Z0.2\nG1 F1500 E0.5\n"
    "G1 F2400 X130.333 Y90 E1.33333\nG1 X130 Y130 E1.2\nG1 E-6.5 F2700\nG0 X100 Y100 F9000\n"
    "G1 E6.5\nG1 X90 Y90 E0.1 F600\nM106 S128\nG0 Z0.4\nG1 X120 Y95 E1.01 F2400\n";
static const char relative_all[] = HEAT "G0 F9000 X90 Y90 Z0.2\nG91\nG1 F2400 X10 E0.5\n"
    "G1 Y10 E0.5\nG0 Z0.2 F1200\nG1 X-10 E0.5 F2400\nM83\nG1 Y-10 E0.5\nG90\nM82\n"
    "G1 X95 Y95 E3\n";

static void test_every_line(const char *job)
{
    print_reference(job);
    float top = 0;
    /* From the first travel on, height, modes and extruder are all known. */
    for (int line = 1; line + 2 <= reference_lines; line++) {
        const trace_t *at = &reference[line + 1];
        if (at->to[Z] > top && at->to[E] > at->from[E])
            top = at->to[Z];
        start(job);
        print_lines(line);
        pause_job();
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
        float z = c.job[c.job_lines - 1].to[Z];
        check_parked(fmaxf(z, top) + 10, 16.5f);
        /* Cool down completely. The head does not move while it stands. */
        int moves = c.move_count;
        for (int i = 0; i < 200; i++)
            step();
        assert(c.move_count == moves && c.nozzle < 25);
        resume_job();
        c.most_filament = c.job[c.job_lines - 1].to[E];
        wait_resumed();
        assert(c.nozzle >= 200);
        print_rest();
        check_print();
        end();
    }
}

#define AT_HEIGHT(z) HEAT "G0 X100 Y100 Z" z " F9000\nG1 X110 Y100 E1 F1500\n" \
    "G1 X120 Y100 E2\nG1 X130 Y100 E3\nG1 X140 Y100 E4\n"
/* A finished tall object, then a new one from the plate. */
#define AFTER(first) HEAT "G0 X50 Y50 Z30 F9000\n" first "G0 Z60\nG0 X100 Y100\nG0 Z0.2\n" \
    "G1 X120 Y100 E12\nG1 X120 Y120 E13\nG1 X100 Y120 E14\nG1 X100 Y100 E15\n"

/* Only the height above everything printed matters, capped by the volume.
 * Zero: too little room to clear the part, so the head must not leave it. */
static void test_lift(void)
{
    static const struct { const char *job; float z; } cases[] = {
        {AT_HEIGHT("192"), 202}, {AT_HEIGHT("198"), 205}, {AT_HEIGHT("201.99"), 205},
        {AT_HEIGHT("202"), 205}, {AT_HEIGHT("202.01"), 0}, {AT_HEIGHT("205"), 0},
        {AFTER("G1 X60 Y50 E1 F1500\n"), 40},
        {AFTER("G2 X50 Y50 I10 J0 E1 F1500\n"), 40}, /* full circles */
        {AFTER("G2 I10 E1 F1500\n"), 40},
        {AFTER("G3 X50 Y50.1 I10 J0 E1 F1500\n"), 40},
        {AFTER("G3 X50 Y50.005 I10 E1 F1500\n"), 40}, /* almost full circles */
        {AFTER("G2 X50 Y49.999 I10 E1 F1500\n"), 40},
        {AFTER("G3 X50 Y50 I10 E1 F1500\n"), 70}, /* skipped, and fed on the way up to Z60 */
        {AFTER("G3 X50 Y50 Z35 I10 J0 E1 F1500\n"), 45},
        {AFTER("G3 X70 Y50 Z20 I10 J0 E1 F1500\n"), 40}, /* counts from its higher end */
        {AFTER("G2 X50 Y50 Z35 I10 J0 E1 F1500\n"), 45},
        {AFTER("G1 Z20 E1 F1500\n"), 40},
        {AFTER("G1 E1 F1500\n"), 40}, /* a dot in one spot */
        {AFTER("G1 E-6 F1500\nG0 X60\nG1 E0.1 F1500\n"), 40},
        /* Nothing new was fed up there. */
        {AFTER("G2 X50 Y50 I10 J0 F1500\nG1 E-6 F1500\nG0 X60\nG1 E0 F1500\n"), 10.2f},
        {AFTER("G2 X50 Y50 I10 J0 E-6 F1500\n"), 10.2f},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        print_reference(cases[i].job);
        start(cases[i].job);
        print_lines(reference_lines - 5);
        /* A second and third pause at the same height go no higher. */
        for (int again = 0; again < 3; again++) {
            pause_job();
            RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
            if (cases[i].z > 0)
                check_parked(cases[i].z, 16.5f);
            else
                check_held(60);
            resume_job();
            wait_resumed();
        }
        print_rest();
        check_print();
        end();
    }
}

/* Too cold to move filament: still park, but leave the extruder alone. */
static void test_cold_nozzle(void)
{
    static const char job[] = HEAT "G0 X100 Y100 Z5 F9000\nG1 X110 Y100 E1 F1500\nM104 S150\n"
        "G0 X90\nG0 X100\nG0 X90\nG0 X100\nG0 X90\n";
    print_reference(job);
    start(job);
    print_lines(3);
    for (int i = 0; i < 60; i++) /* let it cool behind an unanswered poll */
        c.nozzle = toward(c.nozzle, 150, 0, 2);
    pause_job();
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
    check_parked(15, 0);
    resume_job();
    wait_resumed();
    print_rest();
    check_print();
    end();
}

/* A nozzle that the job switched off parks too, but only Stop is left. */
static void test_no_target(void)
{
    char reply[256];
    start(HEAT "G0 X100 Y100 Z5 F9000\nG1 X110 Y100 E1 F1500\nM104 S0\nG0 X90\nG0 X100\nG0 X90\n");
    print_lines(3);
    pause_job();
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
    check_parked(15, 0);
    assert(svc.status.resume_needs_stop);
    int moves = c.move_count;
    assert(request("RESUME", reply, sizeof(reply)) < 0 && strstr(reply, "Use Stop"));
    for (int i = 0; i < 20; i++)
        step();
    assert(c.move_count == moves && svc.status.state == DENEB_PRINT_STATE_PAUSED);
    assert(!request("ABORT", reply, sizeof(reply)));
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(c.move_count == moves && c.stop_count && c.bed_target == 0 && c.released);
    end();
}

/* Pause after a line and one more move. */
static void hold_after(const char *line)
{
    char job[512];
    snprintf(job, sizeof(job), "%sG0 X100 Y100 Z5 F9000\nG1 X110 Y100 E1 F1500\n%s\n"
             "G1 Y110 E2\nG1 Y120 E3\nG1 Y130 E4\n", HEAT, line);
    print_reference(job);
    start(job);
    print_lines(reference_lines - 4);
    pause_job();
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
    check_held(60);
    resume_job();
    wait_resumed();
    assert(!c.move_count);
    print_rest();
    check_print();
    end();
}

/* After an arc that the controller skips, it reports a place where the head
 * is not and filament that it did not feed. The next move makes up for both.
 * So a pause directly after the arc holds in place, and the next one parks. */
static void test_skipped_arc(void)
{
    static const char *const arcs[] = {
        "G2 X120 Y110 E1.5", "G3 X120 Y110 R10 E1.5", "G3 X105 Y100 I-10 J0 E1.5",
        "G3 X110.04 Y100 I10 E20", "G3 X110 Y100 I0 J10 E20", "G2 X110 Y100 I6.3 J4.2 E20",
    };
    for (size_t i = 0; i < sizeof(arcs) / sizeof(*arcs); i++) {
        char job[512];
        snprintf(job, sizeof(job), "%sG0 X100 Y100 Z5 F9000\nG1 X110 Y100 E1 F1500\n%s\n"
                 "G1 Y110 E2\nG1 Y120 E3\nG1 Y130 E4\n", HEAT, arcs[i]);
        print_reference(job);
        start(job);
        print_lines(reference_lines - 5);
        pause_job();
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
        assert(!strcmp(c.job[c.job_lines - 1].command, arcs[i]) && c.planned[E] != c.logical[E]);
        check_held(60);
        resume_job();
        wait_resumed();
        assert(!c.move_count);
        print_lines(reference_lines - 4);
        pause_job();
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
        check_parked(15, 16.5f);
        resume_job();
        wait_resumed();
        print_rest();
        check_print();
        end();
    }
}

/* Anything that leaves the position or the modes in doubt holds in place. */
static void test_hold(void)
{
    static const char *const doubt[] = {
        "G92 X0", "G92 Z3", "G28 X10", "M84 X", "M206 Z1", "M900 K1", "M501", "N7 G0 X90",
        "G0 X9E1", "G0 X90 X90", "g0 x90", "G5 X90", "M12000 X1", "T1",
    };
    for (size_t i = 0; i < sizeof(doubt) / sizeof(*doubt); i++)
        hold_after(doubt[i]);
    /* A heat wait or preparation in progress. */
    start(HEAT "G0 X100 Y100 Z5 F9000\nG1 X110 E1\nM109 S230\nG1 X120 E2\nG1 X130 E3\n");
    RUN_UNTIL(svc.job_prepare_stage && c.job_lines == 1);
    pause_job();
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
    check_held(0);
    end();
    start(HEAT "G0 X100 Y100 Z5 F9000\nG1 X110 E1\nM109 S230\nG1 X120 E2\nG1 X130 E3\n");
    RUN_UNTIL(c.job_lines == 4 && svc.heater_wait.active && svc.heater_wait.head_target == 230);
    pause_job();
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
    check_held(60);
    end();
}

#define FAULT_JOB HEAT "M83\nG0 X100 Y100 Z5 F9000\nG1 X110 Y100 E1 F1500\nG1 Y110 E1\n" \
    "G1 Y120 E1\nG1 Y130 E1\n"

typedef enum { LOSE_REPLY, LOSE_COMMAND, CORRUPT, GARBLE, SHIFT, CLOSE, STOP } trouble_t;

static void check_fault(int job_lines)
{
    assert(svc.status.state == DENEB_PRINT_STATE_ERROR);
    if (c.fd >= 0) {
        /* The stop goes out even if the open command never got a reply. */
        c.lose_reply = c.lose_command = 0;
        for (int i = 0; i < 20; i++)
            step();
    }
    assert(c.job_lines == job_lines && !c.moves_after_stop);
}

/* Bring the same trouble into the nth command of Pause or Resume, for every n.
 * Returns whether the run still had an nth command. */
static bool trouble_at(trouble_t what, bool resuming, int n)
{
    char reply[256];
    bool hit = false;
    start(FAULT_JOB);
    print_lines(3);
    pause_job();
    int lines = c.job_lines;
    if (resuming) {
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
        while (deneb_flow_inflight(&svc.flow))
            step();
        resume_job();
    }
    c.lose_reply = what == LOSE_REPLY ? n : 0;
    c.lose_command = what == LOSE_COMMAND ? n : 0;
    c.corrupt = what == CORRUPT ? n : 0;
    c.garble_position = what == GARBLE ? n : 0;
    c.shift_position = what == SHIFT ? n : 0;
    deneb_print_state_t done = resuming ? DENEB_PRINT_STATE_PRINTING : DENEB_PRINT_STATE_PAUSED;
    for (int i = 0; svc.status.state != DENEB_PRINT_STATE_ERROR &&
                    svc.status.state != done; i++) {
        assert(i < 20000);
        now_ms += 50;
        c.nozzle = toward(c.nozzle, c.nozzle_target > 0 ? c.nozzle_target : 20, 10, 2);
        (void)deneb_print_service_poll_motion(&svc);
        if (svc.status.state == DENEB_PRINT_STATE_PRINTING)
            c.paused = false;
        (void)deneb_print_service_poll_job(&svc);
        controller_run();
        if (hit || c.received < n || svc.status.state == done)
            continue; /* what follows a finished step is an ordinary status poll */
        hit = true;
        if (what == CLOSE) {
            close(c.fd);
            c.fd = -1;
        } else if (what == STOP) {
            assert(svc.status.state != DENEB_PRINT_STATE_PRINTING);
            assert(!request("ABORT", reply, sizeof(reply)));
            RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_IDLE);
            assert(!svc.status.fault && c.stop_count == 1 && c.released);
            assert(c.nozzle_target == 0 && c.bed_target == 0);
            assert(c.job_lines == lines && !c.moves_after_stop);
            end();
            return true;
        }
    }
    if (svc.status.state == DENEB_PRINT_STATE_ERROR) {
        /* A status poll has M114 behind it. That arrives out of order. */
        assert(what != STOP && (what != CORRUPT || c.status_poll));
        check_fault(lines);
        if (what == LOSE_REPLY)
            assert(c.stop_count == 1 && c.nozzle_target == 0 && c.bed_target == 0);
    } else if (c.fd < 0) {
        /* Closed right after the last reply: the step itself is complete,
         * and the next command finds out. */
        assert(c.job_lines == lines);
        assert(!request("ABORT", reply, sizeof(reply)));
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_ERROR);
        check_fault(lines);
    } else if (hit) {
        /* What the transport can repair, or another position before the
         * first move, leaves a working pause. The reply to a status poll may
         * also get lost: the next reply covers it. */
        assert(what == CORRUPT || what == GARBLE || what == SHIFT ||
               (what == LOSE_REPLY && c.status_poll));
        if (!resuming) {
            assert(c.move_count == 0 || what != SHIFT || c.received > n);
            resume_job();
            c.corrupt = c.garble_position = c.shift_position = 0;
            wait_resumed();
        }
        print_rest();
        check_print();
    }
    end();
    return hit;
}

static void test_trouble(void)
{
    print_reference(FAULT_JOB);
    for (trouble_t what = LOSE_REPLY; what <= STOP; what++) {
        for (int resuming = 0; resuming <= 1; resuming++) {
            int n = 1;
            while (trouble_at(what, resuming, n))
                n++;
            assert(n > 12); /* the whole way there or back was covered */
        }
    }
}

/* The time to drain, to leave or hold, and to return each count on their own. */
static void test_deadlines(void)
{
    print_reference(FAULT_JOB);
    for (int hold = 0; hold <= 1; hold++) {
        for (int late = 0; late <= 1; late++) {
            start(FAULT_JOB);
            print_lines(3);
            pause_job();
            c.drain_ms = late ? 60500 : 59000;
            c.shift_position = hold ? 3 : 0; /* the first M114 */
            long long began = now_ms;
            RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED ||
                      svc.status.state == DENEB_PRINT_STATE_ERROR);
            if (late) {
                assert(now_ms - began < 61000);
                check_fault(c.job_lines);
                end();
                continue;
            }
            assert(now_ms - began > 118000);
            if (hold)
                check_held(60);
            else
                check_parked(15, 16.5f);
            resume_job();
            wait_resumed();
            print_rest();
            check_print();
            end();
        }
    }
}

/* While parked: a second Pause changes nothing, other work is refused, a
 * moved head is a fault, and so is a closed port. */
static void test_parked(void)
{
    char reply[256];
    for (int i = 0; i < 3; i++) {
        start(FAULT_JOB);
        print_lines(3);
        pause_job();
        assert(request("PAUSE", reply, sizeof(reply)) < 0);
        assert(request("RESUME", reply, sizeof(reply)) < 0);
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
        int lines = c.job_lines, moves = c.move_count;
        assert(!request("PAUSE", reply, sizeof(reply)));
        static const char *const refused[] = {
            "GCODE<[\"M104 S200\"]", "GCODE<[\"M140 S0\"]", "GCODE<[\"G28\"]",
            "GCODE<[\"G0 X50\"]"
        };
        for (size_t r = 0; r < sizeof(refused) / sizeof(*refused); r++)
            assert(deneb_printsvc_ipc_handle_frame(&svc, refused[r], reply, sizeof(reply)) < 0);
        for (int s = 0; s < 40; s++)
            step();
        assert(c.job_lines == lines && c.move_count == moves);
        check_parked(15, 16.5f);
        if (i == 0) {
            c.logical[X] += 0.1f;
            RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_ERROR);
            check_fault(lines);
            assert(c.stop_count == 1 && c.bed_target == 0);
        } else if (i == 1) {
            close(c.fd);
            c.fd = -1;
            assert(!request("ABORT", reply, sizeof(reply)));
            RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_ERROR);
            check_fault(lines);
        } else {
            resume_job();
            assert(request("PAUSE", reply, sizeof(reply)) < 0);
            assert(request("RESUME", reply, sizeof(reply)) < 0);
            wait_resumed();
        }
        end();
    }
}

static const char *const prepare[] = {
    "G28", "G0 X105 Y0 F9000", "G90", "M82", "G92 E0", "G0 F9000", "G0 X105 Y0 Z1"
};

/* Whether Pause trusts the position after an arc from X105 Y100 Z1, and after
 * one more command and a move. Never where the published formula skips it. */
static void check_arc(const char *arc, bool runs, const char *then, bool recovers)
{
    static const float from[] = {105, 100, 1, 0};
    deneb_position_tracker_t t = {0};
    float next[4], value;
    deneb_position_tracker_start_job(&t);
    for (size_t p = 0; p < sizeof(prepare) / sizeof(*prepare); p++)
        deneb_position_tracker_sent(&t, prepare[p]);
    deneb_position_tracker_sent(&t, "G0 X105 Y100");
    deneb_position_tracker_sent(&t, arc);
    memcpy(c.logical, from, sizeof(from));
    for (int i = X; i <= E; i++)
        next[i] = word(arc, "XYZE"[i], &value) ? value : from[i];
    assert(!runs || !arc_skipped(arc, next));
    assert(deneb_position_tracker_trusted(&t) == runs);
    if (then)
        deneb_position_tracker_sent(&t, then);
    deneb_position_tracker_sent(&t, "G0 X100 Y100 Z2");
    assert(deneb_position_tracker_trusted(&t) == recovers);
}

static double chance(void)
{
    static unsigned seed = 1;
    seed = seed * 1103515245u + 12345u;
    return (seed >> 8 & 0xffff) / 65536.0;
}

/* Every way in which the controller comes to the length of an arc. */
static void test_arcs(void)
{
    static const struct { const char *arc; bool runs; } edges[] = {
        /* The end where the start is, in line with one axis or with none */
        {"G2 X105 Y100 I10", true}, {"G3 X105 Y100 I10", false},
        {"G2 J-10", true}, {"G3 J-10", false}, {"G2 I3 J4", false}, {"G3 I3 J4", false},
        /* The end just before and just behind the start */
        {"G2 X105.005 Y100 J10", true}, {"G3 X105.005 Y100 J10", true},
        {"G2 X104.995 Y100 J10", true}, {"G3 X104.995 Y100 J10", true},
        {"G2 X105.002 Y100 J10", true}, {"G3 X105.002 Y100 J10", true},
        {"G2 X105.001 Y100 J10", true}, {"G3 X105.001 Y100 J10", false},
        {"G2 X104.999 Y100 J10", false}, {"G3 X104.999 Y100 J10", true},
        {"G2 X104.9999 Y100 J10", false}, {"G3 X104.9999 Y100 J10", false},
        /* The same distances mean less on a large circle. */
        {"G2 X105.01 Y100 J10000", false}, {"G3 X104.99 Y100 J10000", false},
        /* No center, and one that this controller does not know */
        {"G2 X105 Y100", false}, {"G3 X115 Y110", false}, {"G2 X115 Y110 R10", false},
        {"G2 X115 Y110 I0 J0", false},
        /* An end that is not on the circle: only its direction counts. */
        {"G3 X115.1 Y110 J10", true}, {"G2 X105 Y80 J10", true}, {"G3 X105 Y105 J10", false},
        {"G2 X105 Y105 J10", true}, {"G3 X105.04 Y100 I10", false},
        {"G3 X105 Y110 J10", false}, {"G2 X108 Y104 I3 J4", false},
        /* The height counts, the filament does not. */
        {"G3 X105 Y100 Z1.2 J10", true}, {"G2 Z1.2", true}, {"G3 X115 Y110 Z0.8", true},
        {"G3 X105 Y100 Z1 J10 E5", false}, {"G2 E5", false},
    };
    static const struct { const char *command; bool recovers; } then[] = {
        {"G0 F600", true}, {"G1 E1", true}, {"G92 E0", true}, {"M83", true}, {"G28", true},
        {"G3 X115 Y110 J10", true}, {"G3 X115 Y110", true}, {"M400", true},
        /* These make the reported position of the other axes the real one. */
        {"G28 X", false}, {"G28 Z", false}, {"G92 Y100", false}, {"G92 Z1", false},
    };
    for (size_t i = 0; i < sizeof(edges) / sizeof(*edges); i++)
        check_arc(edges[i].arc, edges[i].runs, NULL, true);
    for (size_t i = 0; i < sizeof(then) / sizeof(*then); i++)
        check_arc("G3 X115 Y110 E5", false, then[i].command, then[i].recovers);

    /* After homing, nothing tells whether this arc changes the height. */
    deneb_position_tracker_t t = {0};
    deneb_position_tracker_start_job(&t);
    for (size_t p = 0; p + 1 < sizeof(prepare) / sizeof(*prepare); p++)
        deneb_position_tracker_sent(&t, prepare[p]);
    deneb_position_tracker_sent(&t, "G0 X105 Y0");
    deneb_position_tracker_sent(&t, "G3 X105 Y0 Z1 I10");
    assert(!deneb_position_tracker_trusted(&t));
    deneb_position_tracker_sent(&t, "G0 X100 Y100");
    assert(deneb_position_tracker_trusted(&t));

    /* Random arcs, most of them around the point where the length is zero.
     * The tracker may doubt an arc only where rounding could matter. */
    int certain = 0, skipped = 0;
    for (int i = 0; i < 20000; i++) {
        char arc[128];
        double radius = pow(10, 4 * chance() - 0.5), angle = 2 * M_PI * chance();
        double end = i % 2 ? radius : radius * (0.5 + chance());
        double turn = i % 8 ? (chance() - 0.5) * (0.01 + 2e-5 * radius) / radius : 7 * chance();
        double I = -radius * cos(angle), J = -radius * sin(angle);
        bool clockwise = i % 4 < 2;
        snprintf(arc, sizeof(arc), "G%d X%.4f Y%.4f I%.4f J%.4f E1", clockwise ? 2 : 3,
                 105 + I + end * cos(angle + turn), 100 + J + end * sin(angle + turn), I, J);
        t = (deneb_position_tracker_t){
            .position = {105, 100, 1, 0}, .known = {true, true, true, true},
            .homed = {true, true, true}, .axes = DENEB_POSITIONING_ABSOLUTE,
            .extruder = DENEB_POSITIONING_ABSOLUTE, .feedrate = 1500,
        };
        float next[4] = {0, 0, 1, 1}, center[2];
        assert(word(arc, 'X', &next[X]) && word(arc, 'Y', &next[Y]));
        assert(word(arc, 'I', &center[X]) && word(arc, 'J', &center[Y]));
        deneb_position_tracker_sent(&t, arc);
        memcpy(c.logical, t.position, sizeof(c.logical));
        c.logical[X] = 105;
        c.logical[Y] = 100;
        double x = (double)next[X] - 105 - center[X], y = (double)next[Y] - 100 - center[Y];
        double from = hypot(center[X], center[Y]);
        double length = from * atan2(center[Y] * x - center[X] * y,
                                     -center[X] * x - center[Y] * y) * (clockwise ? -1 : 1);
        double doubt = (0.001 + 4e-6 * from) * fmax(1, from / hypot(x, y));
        bool skips = arc_skipped(arc, next);
        assert(skips ? t.behind : !t.behind || (length > -doubt && length < 0.001 + doubt));
        certain += !t.behind;
        skipped += skips;
    }
    assert(certain > 5000 && skipped > 1000);
}

/* What outlives a job, and a job line lost to a sequence reset. */
static void test_tracker(void)
{
    static const struct { const char *line; bool same_job, next_job; } cases[] = {
        {"M900 K1", false, true}, {"M206 X1", false, false}, {"M502", false, false},
        {"M12001 X1", false, false}, {"M84 E", true, true}, {"M84", false, true},
        {"M401", false, true}, {"M220 S50", true, true}, {"G4 P10", true, true},
        {"G92 X105", true, true}, {"G92 Y1", false, true}, {"G0 Z206", false, true},
        {"G0 X-1", false, true}, {"M104 S200", true, true}, {"G1 X1 Y", false, true},
        {"G2 X115 Y10 I0 J10", true, true}, {"G3 X105 Y0 I5", false, true},
        {"G2 X115 I", false, true},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        deneb_position_tracker_t t = {0};
        for (int job = 0; job < 2; job++) {
            deneb_position_tracker_start_job(&t);
            for (size_t p = 0; p < sizeof(prepare) / sizeof(*prepare); p++) {
                assert(!deneb_position_tracker_trusted(&t));
                deneb_position_tracker_sent(&t, prepare[p]);
            }
            bool trusted = !job || cases[i].next_job;
            assert(deneb_position_tracker_trusted(&t) == trusted);
            if (!job) {
                deneb_position_tracker_sent(&t, cases[i].line);
                assert(deneb_position_tracker_trusted(&t) == cases[i].same_job);
            }
        }
    }

    /* The print goes on after a lost line, as before, but nothing says
     * any more which place or mode it left. */
    start(FAULT_JOB);
    c.lose_line = "G1 X110 Y100 E1 F1500";
    print_lines(2);
    assert(!c.lose_line);
    pause_job();
    RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
    check_held(60);
    end();
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    test_every_line(absolute);
    test_every_line(relative_e);
    test_every_line(relative_all);
    test_lift();
    test_cold_nozzle();
    test_no_target();
    test_hold();
    test_skipped_arc();
    test_arcs();
    test_trouble();
    test_deadlines();
    test_parked();
    test_tracker();
    return 0;
}
