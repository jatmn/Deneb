/* SPDX-License-Identifier: MPL-2.0 */
/* Runs whole jobs through the service against a controller that keeps its own
 * position, modes, temperatures and filament. The measure for every pause is
 * the print itself: each job line must start and end at the same place, with
 * the same filament and speed, as in a run without a pause. */
#include "connect_arc.h"
#include "crc.h"
#include "ipc_zmq.h"
#include "motion_policy.h"
#include "position_tracker.h"
#include "print_profile.h"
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
static float nozzle_ratio = 1; /* of the set nozzle size to 0.4 mm */
float __wrap_deneb_print_profile_nozzle_ratio(void) { return nozzle_ratio; }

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
    float home_offset[3]; /* M206 */
    bool relative, e_relative, released;
    long long drain_ms, busy_until; /* how long each M400 takes */
    float nozzle, nozzle_target, bed, bed_target;
    trace_t job[LINES];
    int job_lines;
    bool paused; /* set by the test while no job line may arrive */
    int received; /* commands since the pause began */
    char moves[32][96];
    int move_count, stop_count;
    char log[8192]; /* all commands outside a pause, but not the status polls */
    int shutdown; /* how much of the shutdown after a fault has arrived */
    bool refused; /* some of that, because of a gap in the sequence */
    bool gap; /* a packet got lost or damaged */
    /* Trouble, counted in commands since the pause began, from 1 */
    int lose_reply, lose_command, corrupt, garble_position, shift_position;
    const char *lose_line;
    float flow; /* M221 */
    bool status_poll; /* the lost reply or corrupt command was only M105 */
    float lowest_travel, most_filament;
    float fed, printed; /* the most filament so far, and the highest place with new one */
} c;

static deneb_print_service_t svc;
static int wire[2];
static char path[] = "/tmp/deneb-pause-XXXXXX.gcode";

static void machine(float out[4])
{
    for (int i = X; i <= Z; i++)
        out[i] = c.planned[i] + c.origin[i];
    out[E] = c.filament;
}

/* One straight line of the planner. */
static void plan_line(const float end[4])
{
    float z = fmaxf(c.planned[Z], end[Z]) + c.origin[Z];
    /* The controller skips a move of at most five steps and stays behind. Then
     * the next line also moves the filament that this one left out. */
    if (!memcmp(c.planned, end, 3 * sizeof(*end)) &&
        fabsf(end[E] - c.planned[E]) * 369 * c.flow < 6)
        return;
    if (c.nozzle >= 170) /* the controller drops cold extrusion but counts it */
        c.filament += (end[E] - c.planned[E]) * c.flow;
    memcpy(c.planned, end, sizeof(c.planned));
    if (c.filament > c.fed + 0.001f) {
        c.fed = c.filament;
        c.printed = fmaxf(c.printed, z);
    }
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
    /* The next line makes up for whatever a skipped arc left out. */
    unsigned lines = line[1] > '1' ? arc_lines(line, c.logical, next) : 1;
    memcpy(to, c.logical, sizeof(to));
    for (unsigned n = 1; n < lines; n++) {
        arc_line(c.logical, next, lines, to);
        plan_line(to);
    }
    if (lines)
        plan_line(next);
    memcpy(c.logical, next, sizeof(next));
    machine(to);
    assert(!c.released);
    assert(to[X] >= 0 && to[X] <= 223 && to[Y] >= 0 && to[Y] <= 220 && to[Z] >= 0 && to[Z] <= 205);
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

/* G28 and G92 for X, Y or Z: the reported position counts from now on. */
static void accept_position(void)
{
    for (int i = X; i <= E; i++) {
        if (i < E)
            c.origin[i] += c.planned[i] - c.logical[i];
        c.planned[i] = c.logical[i];
    }
}

static bool listed(const char *codes, const char *line)
{
    char code[16];
    snprintf(code, sizeof(code), " %.*s ", (int)strcspn(line, " "), line);
    return strstr(codes, code);
}

/* The whole job arrives outside the pauses. During one, only what Pause, the
 * way back, Stop and the status polls write may arrive. */
static void check_owner(const char *line)
{
    if (listed(" M105 M114 M115 ", line) || svc.finish_cleanup_pending)
        return;
    if (c.paused) {
        assert(c.stop_count ||
               listed(" G0 G1 G90 G91 G92 M82 M83 M104 M140 M400 M401 ", line));
        return;
    }
    size_t used = strlen(c.log);
    assert(used + strlen(line) + 2 < sizeof(c.log));
    sprintf(c.log + used, "%s\n", line);
}

static void execute(const char *line, char *reply, size_t size)
{
    float value = 0;
    int code = atoi(line + 1);
    *reply = 0;
    check_owner(line);
    assert(!strchr(line, 'e')); /* only "%g" writes one, for an exponent */
    if (*line == 'G' && code <= 3) {
        move(line);
    } else if (!strncmp(line, "G28", 3)) {
        bool all = !strpbrk(line + 3, "XYZ");
        accept_position();
        for (int i = X; i <= Z; i++) {
            if (all || strchr(line + 3, "XYZ"[i])) {
                c.origin[i] = -c.home_offset[i];
                c.logical[i] = c.planned[i] = (const float[]){0, 220, 205}[i] + c.home_offset[i];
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
            c.logical[i] = value;
            if (i < E)
                accept_position();
            else
                c.planned[E] = value;
        }
    } else if (!strncmp(line, "M206", 4)) {
        for (int i = X; i <= Z; i++)
            (void)word(line, "XYZ"[i], &c.home_offset[i]);
    } else if (!strncmp(line, "M221", 4)) {
        if (word(line, 'S', &value))
            c.flow = (float)(int)value / 100;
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

/* After a fault: the stop, both heaters off, and then only temperatures. */
static void check_shutdown(const char *line, bool refused)
{
    static const char *const lines[] = {"M401", "M104 S0", "M140 S0"};
    if (svc.status.state != DENEB_PRINT_STATE_ERROR || (!c.shutdown && strcmp(line, lines[0])))
        return;
    assert(!strcmp(line, c.shutdown < 3 ? lines[c.shutdown] : "M105"));
    if (c.shutdown < 3) {
        c.shutdown++;
        c.refused |= refused;
    }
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
        check_shutdown(line, sequence != c.expected);
        if (sequence != c.expected) {
            sequence_error(sequence);
            continue;
        }
        c.received++;
        if (c.received == c.lose_reply || c.received == c.corrupt)
            c.status_poll = !strcmp(line, "M105");
        c.gap |= c.received == c.lose_command || c.received == c.corrupt;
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

static void send_job(const char *targets, const char *job)
{
    char frame[256], reply[256];
    int fd = mkstemps(path, 6);
    assert(fd >= 0 && write(fd, job, strlen(job)) == (ssize_t)strlen(job) && !close(fd));
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\",\"uuid\":\"" UUID "\"%s}", path, targets);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)));
}

static void start_service(void)
{
    memset(&c, 0, sizeof(c));
    c.nozzle = c.bed = 20;
    c.flow = 1;
    c.released = true;
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire));
    c.fd = wire[1];
    deneb_print_service_init(&svc);
    svc.serial.fd = wire[0];
    svc.serial_ready = 1;
}

static void start_with(const char *targets, const char *job)
{
    start_service();
    send_job(targets, job);
}

static void start(const char *job)
{
    start_with("", job);
}

static void remove_job(void)
{
    unlink(path);
    memcpy(strrchr(path, '.') - 6, "XXXXXX", 6);
}

static void end(void)
{
    deneb_print_service_close(&svc);
    if (c.fd >= 0)
        close(c.fd);
    remove_job();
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
static char reference_log[sizeof(c.log)];
static int reference_lines;

static void print_reference(const char *job)
{
    start(job);
    print_rest();
    memcpy(reference, c.job, sizeof(reference));
    memcpy(reference_log, c.log, sizeof(reference_log));
    reference_lines = c.job_lines;
    end();
}

static void check_print(void)
{
    assert(c.job_lines == reference_lines && !strcmp(c.log, reference_log));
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
    assert(c.lowest_travel >= fminf(c.printed + 10, 205) - 0.001f);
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

/* The prime of a Cura job, then a skirt and a wall like it writes them. The
 * prime feeds up to Z6 and leaves the filament 6.5 mm back. */
#define PRIMED(first) HEAT "M82\n" first "G280\nG0 F9000 X90 Y90 Z0.2\nG1 F2400 E0\n" \
    "G1 F1500 X130 E2\nG1 Y130 E4\nG1 F2400 E-2.5\nG0 F9000 X100 Y100\nG1 F2400 E4\n" \
    "G1 F1500 X120 E5\n"

/* Pause parks after every line from the given one on, and holds before it. */
static void test_every_line(const char *job, int first)
{
    print_reference(job);
    float top = 0;
    for (int line = 1; line + 2 <= reference_lines; line++) {
        const trace_t *at = &reference[line + 1];
        if (at->to[Z] > top && at->to[E] > at->from[E])
            top = at->to[Z];
        start(job);
        print_lines(line);
        pause_job();
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
        float z = c.job[c.job_lines - 1].to[Z];
        if (line < first)
            check_held(60);
        else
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

/* Pause during and after a prime, for each nozzle that can be set. */
static void test_prime(void)
{
    for (size_t i = 0; i < deneb_print_profile_nozzle_choice_count(); i++) {
        nozzle_ratio = strtof(deneb_print_profile_nozzle_choice(i)->size, NULL) / 0.4f;
        test_every_line(PRIMED(""), 1);
        assert(!strcmp(reference[11].command, "G0 F9000 X90 Y90 Z0.2"));
        assert(reference[3].to[E] == 7.65f && reference[4].to[E] == 8.5f);
        assert(reference[4].to[Z] == 6 && reference[8].to[Y] == 10);
        assert(reference[8].feedrate == 1200 && reference[9].feedrate == 1200);
        /* Here the first line of the prime is the first to name a height. */
        test_every_line(PRIMED("G0 X20 Y5 F9000\n"), 2);
    }
    nozzle_ratio = 1;
}

#define AT_HEIGHT(z) HEAT "G0 X100 Y100 Z" z " F9000\nG1 X110 Y100 E1 F1500\n" \
    "G1 X120 Y100 E2\nG1 X130 Y100 E3\nG1 X140 Y100 E4\n"
/* A finished tall object, then a new one from the plate. */
#define AFTER(first) HEAT "G0 X50 Y50 Z30 F9000\n" first "G0 Z60\nG0 X100 Y100\nG0 Z0.2\n" \
    "G1 X120 Y100 E12\nG1 X120 Y120 E13\nG1 X100 Y120 E14\nG1 X100 Y100 E15\n"

/* A retract that returns high above the print. */
#define RETURN_HIGH(between) "G1 E-6 F1500\nG0 Z203\n" between "G1 E0 F1500\nG0 Z5\n"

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
        /* Half of what comes back is new. */
        {AFTER("M221 S50\nG1 E-6 F1500\nG0 X60\nM221 S100\nG1 E0 F1500\n"), 40},
        {AFTER(RETURN_HIGH("M221 S101\n")), 0},
        /* Nothing new was fed up there. */
        {AFTER("G2 X50 Y50 I10 J0 F1500\nG1 E-6 F1500\nG0 X60\nG1 E0 F1500\n"), 10.2f},
        {AFTER("G2 X50 Y50 I10 J0 E-6 F1500\n"), 10.2f},
        {AFTER(RETURN_HIGH("M221 S100\n")), 10.2f}, /* the same flow as before */
        {AFTER(RETURN_HIGH("M221\nM221 S100.9\nM220 S90\n")), 10.2f},
        /* As floats, the way back is longer than the retract. */
        {AFTER("G0 Z0.2\nG1 X60 E8.15 F1500\nG1 E2.15\nG0 Z203\nG92 E0\nG1 E6\n"), 10.2f},
        {AFTER("G0 Z0.2\nG1 X60 E8.00217 F1500\nG1 E2.00217\nG0 Z203\nM83\nG1 E6\nM82\n"), 10.2f},
        /* The last micrometer is new or not, but the travel after it feeds nothing. */
        {AFTER("G0 Z0.2\nG1 X60 E8 F1500\nG1 E7\nG92 E0\nG1 E1.001\nG0 Z203\nG0 Z5\n"), 10.2f},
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

/* A flow percentage scales the way back as much as the way out, and like the
 * retracts of the job. Nothing can change it during a pause. At a low flow the
 * controller skips short moves of the extruder alone, at zero all of them, and
 * a later line makes up for them. So Pause then holds until the job ends. */
static void test_flow(void)
{
    static const struct { const char *lines; float scale; } jobs[] = {
        {"M221 S0\nG1 Y110 E2\n", 0}, {"M221 S0\nG1 Y110 E2\nM221 S100\n", 0},
        {"M221 S0\nG1 Y110 E2\nG1 E1\nM221 S100\n", 0},
        {"M221 S0\nG1 Y110 E2\nG1 E1\nM221 S100\nG92 E0\n", 0},
        {"M221 S0.9\nG1 Y110 E2\nG1 E1\nM221 S100\n", 0},
        {"M221 S1\nG1 Y110 E2\nG1 E1\nM221 S100\n", 0},
        {"M221 S50\nG1 Y110 E2\n", 0.5f}, {"M221 S120\nG1 Y110 E2\nG1 E1\n", 1.2f},
    };
    char job[512], reply[256];
    for (size_t i = 0; i < sizeof(jobs) / sizeof(*jobs); i++) {
        snprintf(job, sizeof(job), HEAT "G0 X100 Y100 Z5 F9000\nG1 X110 Y100 E1 F1500\n%s"
                 "G0 Y120\nG1 Y130 E3\nG1 Y140 E4\nG1 Y150 E5\n", jobs[i].lines);
        print_reference(job);
        start(job);
        for (int again = 0; again < 2; again++) {
            RUN_UNTIL(strstr(c.log, again ? "G0 Y120\n" : jobs[i].lines));
            assert(!strstr(c.log, again ? "G1 Y130" : "G0 Y120"));
            pause_job();
            assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M221 S80\"]", reply,
                                                   sizeof(reply)) < 0);
            RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
            if (jobs[i].scale > 0)
                check_parked(15, 16.5f * jobs[i].scale);
            else
                check_held(60);
            resume_job();
            assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M221 S80\"]", reply,
                                                   sizeof(reply)) < 0);
            wait_resumed();
        }
        print_rest();
        check_print();
        end();
    }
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
    static const struct {
        const char *arc, *then;
        int moves;
        const char *before;
        float z; /* the park height, 0 for 15 */
    } jobs[] = {
        {"G2 X120 Y110 E1.5", "G1 Y110 E2", 1}, {"G3 X120 Y110 R10 E1.5", "G1 Y110 E2", 1},
        {"G3 X105 Y100 I-10 J0 E1.5", "G1 Y110 E2", 1},
        {"G3 X110.04 Y100 I10 E20", "G1 Y110 E2", 1},
        {"G3 X110 Y100 I0 J10 E20", "G1 Y110 E2", 1},
        {"G2 X110 Y100 I6.3 J4.2 E20", "G1 Y110 E2", 1},
        /* The filament that the arc left out is never fed. */
        {"G3 X120 Y110 R10 E1.5", "G92 E0\nG0 Z203\nG0 Y110 Z5", 2},
        {"G3 X110.04 Y100 I10 E1.5", "G92 E0\nG0 Z203\nG0 Y110 Z5", 2},
        {"G3 X120 Y110 R10 E1.5", "G28\nG0 X120 Y110 Z5", 1},
        {"G3 X110.04 Y100 I10 E1.5", "G28\nG0 X110 Y110 Z5", 1},
        /* The first line of the next arc feeds it, and the others take it back. */
        {"G3 X120 Y110 R10 E5", "G2 X110 Y100 I-5 J-5 E1\nG0 Y110 Z5", 2, "G0 Z50\n", 60},
        {"G3 X110.04 Y100 I10 E5", "G3 X110 Y120 J10 E1\nG0 Y110 Z5", 2, "G0 Z50\n", 60},
    };
    for (size_t i = 0; i < sizeof(jobs) / sizeof(*jobs); i++) {
        char job[512];
        snprintf(job, sizeof(job), "%sG0 X100 Y100 Z5 F9000\nG1 X110 Y100 E1 F1500\n%s%s\n"
                 "%s\nG1 Y120 E3\nG1 Y130 E4\n", HEAT, jobs[i].before ? jobs[i].before : "",
                 jobs[i].arc, jobs[i].then);
        print_reference(job);
        start(job);
        print_lines(reference_lines - 4 - jobs[i].moves);
        pause_job();
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
        assert(!strcmp(c.job[c.job_lines - 1].command, jobs[i].arc));
        assert(c.planned[E] != c.logical[E]);
        check_held(60);
        resume_job();
        wait_resumed();
        assert(!c.move_count);
        print_lines(reference_lines - 4);
        pause_job();
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
        check_parked(jobs[i].z > 0 ? jobs[i].z : 15, 16.5f);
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
    start_with(",\"headTset\":210",
               HEAT "G0 X100 Y100 Z5 F9000\nG1 X110 E1\nM109 S230\nG1 X120 E2\nG1 X130 E3\n");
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

static void send_manual(const char *command)
{
    char frame[96], reply[256];
    snprintf(frame, sizeof(frame), "GCODE<[\"%s\"]", command);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)));
    RUN_UNTIL(!svc.gcode_queue_active && !deneb_flow_inflight(&svc.flow));
}

/* The controller keeps a home offset when the job ends and when the service
 * starts again, and adds it at the next G28. With 10 mm in X, the park position
 * would lie outside the machine. The preparation of each job clears it. */
static void test_home_offset(void)
{
#define HOP "\nG0 X100 Y100 Z5 F9000\nG1 X110 Y100 E1 F1500\nG1 Y110 E2\nG1 Y120 E3\n" \
    "G1 Y130 E4\n"
    static const char prepare[] = "G90\nM220 S100\nM221 S100\nM203 E45\nM206 X0 Y0 Z0\nG28 X Y Z\n"
        "G0 X105 Y0 F9000\n";
    static const struct {
        bool starts; /* the service, while all three axes have an offset */
        const char *job;
        bool parks;
        const char *lost; /* a line that never arrives */
        int without;      /* the first lines of the preparation */
        const char *manual; /* before the job */
    } jobs[] = {
        {true, "M83\nM82" HOP, true},
        {true, "M83\nM82" HOP, false, .without = 5}, /* up to M206 */
        {false, "M83\nM82" HOP, true},
        {false, "M206 X10" HOP, false},
        {false, "M83\nM82" HOP, true},
        {false, "M206 X10 Y-1 Z1\nG28" HOP, false},
        {false, "M83\nM82" HOP, false, .without = 5},
        {false, "M206 X10\nG28\nM206 X0 Y0\nG28" HOP, false, "M206 X0 Y0"},
        {false, "M206 X0" HOP, true},
        {false, "M206 X10\nM206 X0" HOP, false},
        {false, "M206 X10\nG28\nM206 X0\nG28 X" HOP, true},
        {false, "M206 X10 Y-1 Z1\nG28\nM206 X0 Z0\nG28" HOP, false},
        {false, "M83\nM82" HOP, false, "M83"},
        {false, "M83\nM82" HOP, true}, /* only the job with the lost line holds */
        {false, "M206 X10\nG28" HOP, false},
        {false, "M83\nM82" HOP, true, .manual = "G28"},
        {true, "M83\nM82" HOP, true, .manual = "G28"},
        {false, "M83\nM82" HOP, true, .manual = "G1 X50 Y50"},
        {false, "M221 S0\nG1 E-5 F1500" HOP, false}, /* for the rest of this job */
        {false, "M83\nM82" HOP, true},
    };
    for (size_t i = 0; i < sizeof(jobs) / sizeof(*jobs); i++) {
        char job[512];
        snprintf(job, sizeof(job), HEAT "%s", jobs[i].job);
        if (i) {
            RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE && !svc.job_active &&
                      !svc.finish_cleanup_pending && !deneb_flow_inflight(&svc.flow));
            if (jobs[i].starts)
                end();
            else
                remove_job();
        }
        if (jobs[i].starts) {
            start_service();
            memcpy(c.home_offset, (const float[]){10, -1, 1}, sizeof(c.home_offset));
        }
        if (jobs[i].manual)
            send_manual(jobs[i].manual);
        c.job_lines = 0;
        *c.log = 0;
        send_job("", job);
        c.lose_line = jobs[i].lost;
        svc.job_prepare_index = (size_t)jobs[i].without;
        print_lines(3);
        assert(!c.lose_line);
        assert(jobs[i].without || !strncmp(c.log, prepare, strlen(prepare)));
        pause_job();
        RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
        if (jobs[i].parks)
            check_parked(15, 16.5f);
        else
            check_held(60);
        resume_job();
        wait_resumed();
        print_rest();
    }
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
        int moves = c.move_count;
        c.lose_reply = c.lose_command = 0;
        for (int i = 0; i < 20; i++)
            step();
        assert(c.shutdown == 3 && c.move_count == moves);
        /* A controller that still waits for a lost packet refuses the stop.
         * Then only its own timeout is left: docs/FAULT_POLICY.md. */
        assert(!c.refused || c.gap);
        if (!c.refused)
            assert(c.stop_count == 1 && c.nozzle_target == 0 && c.bed_target == 0);
    }
    assert(c.job_lines == job_lines);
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
            int moves = c.move_count;
            assert(!request("ABORT", reply, sizeof(reply)));
            RUN_UNTIL(svc.status.state == DENEB_PRINT_STATE_IDLE);
            assert(!svc.status.fault && c.stop_count == 1 && c.released);
            assert(c.nozzle_target == 0 && c.bed_target == 0);
            assert(c.job_lines == lines && c.move_count == moves);
            end();
            return true;
        }
    }
    if (svc.status.state == DENEB_PRINT_STATE_ERROR) {
        /* A status poll has M114 behind it. That arrives out of order. */
        assert(what != STOP && (what != CORRUPT || c.status_poll));
        check_fault(lines);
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
            "GCODE<[\"G0 X50\"]", "GCODE<[\"M221 S50\"]"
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

/* The print goes on after a line lost to a sequence reset, as before, but
 * nothing says any more which place or mode it left. */
static void test_lost_line(void)
{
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
    /* The first line is a travel. From then on, everything is known. */
    test_every_line(absolute, 1);
    test_every_line(relative_e, 1);
    test_every_line(relative_all, 1);
    test_prime();
    test_lift();
    test_cold_nozzle();
    test_flow();
    test_no_target();
    test_hold();
    test_home_offset();
    test_skipped_arc();
    test_trouble();
    test_deadlines();
    test_parked();
    test_lost_line();
    return 0;
}
