/* SPDX-License-Identifier: MPL-2.0 */
/* Heaters that somebody set by hand and then forgot, over the serial link. */
#include "fake_connect.h"
#include "gcode_control.h"
#include "manual_request.h"
#include "material_workflow.h"
#include "print_profile.h"
#include "status_state.h"

#include <inttypes.h>
#include <sys/stat.h>

enum { MINUTE = 60000, STEP = 1000 };

static const char path[] = "manual.gcode";
static fake_connect_t f;
static deneb_print_service_t svc;

/* What the touchscreen and the Web API read from the service. */
static deneb_backend_status_state_t report(void)
{
    static deneb_backend_status_state_t seen;
    char frame[2048];
    deneb_backend_status_state_t before = seen;
    assert(deneb_status_serialize_payload(&svc.status, frame, sizeof(frame)) > 0);
    assert(!deneb_status_state_apply_json(&seen, &before, frame, NULL, 0, NULL, 1));
    assert(seen.heat_off_id == svc.status.heat_off_id);
    return seen;
}

/* Writes of f.bad that fail in the serial port of the printer. */
static int broken_writes;
int __real_deneb_serial_write_all(deneb_serial_transport_t *t, const uint8_t *data, size_t len);
int __wrap_deneb_serial_write_all(deneb_serial_transport_t *t, const uint8_t *data, size_t len)
{
    size_t size = broken_writes ? strlen(f.bad) : 0;
    if (size && len > 4 + size && !memcmp(data + 4, f.bad, size)) {
        broken_writes--;
        return -1;
    }
    return __real_deneb_serial_write_all(t, data, len);
}

static void run(long long ms)
{
    for (; ms > 0; ms -= STEP) {
        uint64_t notice = svc.status.heat_off_id;
        fake_heat(&f);
        fake_turn(&f, &svc, STEP);
        /* A new notice is a promise about the printer. */
        assert(svc.status.heat_off_id == notice || !svc.status.heat_off_id ||
               !(f.target[0] || f.target[1]));
    }
}

static void send_ok(const char *frame)
{
    char reply[256];
    assert(!fake_send(&svc, frame, reply, sizeof(reply)));
}

static void start(void)
{
    fake_start(&f, &svc);
    run(3 * STEP);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE && !report().heat_off_id);
}

static void set(const char *line)
{
    char frame[64];
    snprintf(frame, sizeof(frame), "GCODE<[\"%s\"]", line);
    send_ok(frame);
    run(5 * STEP);
}

static void material(const char *action, int target, int previous)
{
    char payload[160], frame[176];
    assert(!deneb_material_payload(payload, sizeof(payload), action, target, previous,
                                   deneb_manual_request_now()));
    snprintf(frame, sizeof(frame), "MACRO<%s", payload);
    send_ok(frame);
    run(STEP);
}

/* The last use was this long ago. The heaters stay on until 30 minutes after
 * it, then both go off and the service names the moment. */
static void expect_off(long long idle, double nozzle, double bed)
{
    run(30 * MINUTE - 10 * STEP - idle);
    assert(f.target[0] == nozzle && f.target[1] == bed && !report().heat_off_id);
    assert(svc.status.state == DENEB_PRINT_STATE_MANUAL_HEATING);
    size_t from = f.count;
    run(20 * STEP);
    assert(!f.target[0] && !f.target[1] && f.count == from + 2);
    assert(!strcmp(f.log[from], "M104 S0") && !strcmp(f.log[from + 1], "M140 S0"));
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE && !svc.status.fault);
    deneb_backend_status_state_t seen = report();
    assert(seen.heat_off_id && !seen.has_error && deneb_status_state_print_start_allowed(&seen));
}

static void test_targets(void)
{
    start();
    set("M104 S200");
    expect_off(5 * STEP, 200, 0);

    /* The notice stays while nothing happens, and a new target ends it. */
    uint64_t first = report().heat_off_id;
    run(90 * MINUTE);
    set("M106 S255");
    assert(report().heat_off_id == first && f.count == 4);
    set("M140 S60");
    assert(!report().heat_off_id);

    /* Another target, and the same one again, both start the time again.
     * The fan and the light do not. */
    run(29 * MINUTE);
    set("M104 S200");
    run(29 * MINUTE);
    set("M104 S200");
    run(20 * MINUTE);
    set("M107");
    set("M142 w100");
    /* In one request these are a queue, but still no use of the heat. */
    set("M106 S100\",\"M142 w50");
    assert(svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    expect_off(20 * MINUTE + 20 * STEP, 200, 60);
    assert(report().heat_off_id > first);
    fake_stop(&f, &svc);
}

/* Off means that the controller says so, whatever got lost on the way. */
static void test_confirmation(void)
{
    static const struct { const char *bad; unsigned lost, unheard; int broken; } trouble[] = {
        {"M140 S0", 0, 0, 1}, {"M104 S0", 0, 0, 3}, {"M140 S0", 1, 0, 0}, {"M104 S0", 2, 0, 0},
        {"M140 S0", 0, 1, 0}, {"M104 S0", 0, 1, 0}, {NULL, 5, 0, 0}, {NULL, 0, 6, 0}
    };
    for (size_t i = 0; i < sizeof(trouble) / sizeof(trouble[0]); ++i) {
        start();
        set("M104 S200");
        set("M140 S60");
        run(30 * MINUTE - 6 * STEP);
        f.bad = trouble[i].bad;
        f.lost = trouble[i].lost;
        f.unheard = trouble[i].unheard;
        broken_writes = trouble[i].broken;
        run(40 * STEP);
        assert(!f.lost && !f.unheard && !broken_writes);
        assert(!f.target[0] && !f.target[1] && report().heat_off_id);
        assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
        /* The printer works as before. */
        set("M140 S50");
        assert(f.target[1] == 50 && !report().heat_off_id);
        fake_stop(&f, &svc);
    }

    /* No answer at all: an error, and never a word about heaters that are
     * off. In silence the controller turns them off by itself. */
    start();
    set("M140 S60");
    f.bad = NULL;
    f.lost = 100000;
    run(30 * MINUTE + 60 * STEP);
    assert(svc.status.state == DENEB_PRINT_STATE_ERROR && !svc.status.heat_off_id);
    assert(!strcmp(svc.status.error.category, "serial"));
    unsigned sent = svc.flow.sent_count;
    run(10 * MINUTE);
    assert(svc.flow.sent_count == sent && !svc.status.heat_off_id);
    fake_stop(&f, &svc);
}

/* A command starts the time again if the controller will heat for it. Only a
 * material action moves filament, so a line that would is refused. The
 * controller reads capital letters only, and no comments. The number after M
 * may have an exponent and is cut to 16 bits, the one after G ends at the first
 * character that is no digit. */
static void test_commands(void)
{
    enum { USE, OTHER, REFUSED };
    static const struct { const char *line; int macro, manual; } command[] = {
        {"G1 E10 F1500", REFUSED, REFUSED}, {"G0 E10", REFUSED, REFUSED}, {"G1E5", REFUSED, REFUSED},
        {"G01 E10 F1500", REFUSED, REFUSED}, {"G001E-5", REFUSED, REFUSED}, {"G1 X10E5", REFUSED, REFUSED},
        {"G2 X10 I5 E2", REFUSED, REFUSED}, {"G03 X10 I5 E2", REFUSED, REFUSED},
        {"N12 G1 E10", REFUSED, REFUSED}, {"N12G01E10*7", REFUSED, REFUSED}, {" \tG1 E10 ; push", REFUSED, REFUSED},
        {"X5 G1 E10", REFUSED, REFUSED}, {"G1 e10", OTHER, REFUSED}, {"g1 E10", OTHER, REFUSED},
        {"G1 F1500 ; FEEDRATE", OTHER, OTHER}, {"G1 X10 ;E5", OTHER, OTHER}, {"G1 X10", OTHER, OTHER},
        {"G1 X10 (E5)", REFUSED, REFUSED}, {"G92 E0", OTHER, REFUSED}, {"G28 ; HOME", OTHER, OTHER},
        {"G4 P1", OTHER, OTHER}, {"G10 E5", REFUSED, REFUSED}, {"; EXTRUDE G1 E5", OTHER, OTHER},
        {"M104 S200", USE, USE}, {"M104 S0", USE, USE}, {"M104S200", USE, USE}, {"M0104 S200", USE, USE},
        {"M140 S50", USE, USE}, {"M140 S0 ; off", USE, USE}, {"N7 M140 S50", USE, USE},
        {"M109 S0", USE, USE}, {"M190 S0", USE, USE}, {"M104", OTHER, OTHER}, {"M104 ; S200", OTHER, OTHER},
        {"m104 S200", OTHER, OTHER}, {"M105 S104", OTHER, OTHER}, {"M106 S140", OTHER, OTHER},
        {"M107", OTHER, OTHER}, {"M142 w50 ; SHINE", OTHER, OTHER}, {"M117 M104 S200", OTHER, OTHER},
        {"M83", OTHER, OTHER}, {"M203 E45", OTHER, REFUSED}, {"T0 E5", OTHER, REFUSED},
        {"M104e-1 S200", OTHER, REFUSED}, {"N7 M104e-1 S200", OTHER, REFUSED},
        {"M1400e-1 S60", USE, REFUSED}, {"N7 M1400E-1 S60", USE, REFUSED},
        {"M104E0 S200", USE, REFUSED}, {"M00104e+0 S200", USE, REFUSED}, {"M1e2 S200", OTHER, REFUSED},
        {"M6564E1 S200", USE, REFUSED}, {"M65640 S200", REFUSED, REFUSED}, {"M109E0 S200", OTHER, REFUSED},
        {"M104.0 S200", REFUSED, REFUSED}, {"M1.04e2 S200", REFUSED, REFUSED},
        {"M+104 S200", REFUSED, REFUSED}, {"M-104 S200", REFUSED, REFUSED},
        {"M 104 S200", REFUSED, REFUSED}, {"M10 4 S200", REFUSED, REFUSED},
        {"M0x68 S200", OTHER, OTHER}, {"M0X8C S60", OTHER, OTHER}, {"M00140 S60", USE, USE},
        {"M104 S+200", USE, USE}, {"M104 S 200", USE, USE}, {"M104 S0200.0", USE, USE},
        {"M104 S2e2", USE, REFUSED}, {"M104 S", USE, USE}, {"M104 s200", OTHER, OTHER},
        {"M104 T0 S200", USE, USE}, {"M104 T1 S200", OTHER, OTHER}, {"M104 T0.5 S200", USE, USE},
        {"M104 T10e-1 S200", OTHER, REFUSED}, {"M140 T1 S60", USE, USE},
        {"G1e1 E5", REFUSED, REFUSED}, {"G10e-1 E5", REFUSED, REFUSED}, {"G92e-1 E5", REFUSED, REFUSED},
        {"G01.0 E5", REFUSED, REFUSED}, {"G+1 E5", REFUSED, REFUSED}, {"G 1 E5", REFUSED, REFUSED},
        {"G0x1 E5", REFUSED, REFUSED}, {"G00001 E5", REFUSED, REFUSED}
    };
    for (size_t i = 0; i < 2 * sizeof(command) / sizeof(command[0]); ++i) {
        const char *line = command[i / 2].line;
        int expect = i % 2 ? command[i / 2].manual : command[i / 2].macro;
        char frame[128], reply[256];
        int rc;
        start();
        set("M104 S200");
        set("M140 S60");
        run(29 * MINUTE);
        if (i % 2) {
            snprintf(frame, sizeof(frame), "GCODE<[\"%s\"]", line);
            rc = strchr(line, '\t') ? -1 : fake_send(&svc, frame, reply, sizeof(reply));
        } else {
            FILE *file = fopen(path, "w");
            assert(file && fprintf(file, "%s\n", line) > 0 && !fclose(file));
            rc = deneb_gcode_control_run_file(&svc, path, reply, sizeof(reply));
            assert(!unlink(path));
        }
        run(2 * MINUTE);
        bool on = f.target[0] || f.target[1];
        if ((rc != 0) != (expect == REFUSED) || on != (expect == USE) || on == !!svc.status.heat_off_id) {
            fprintf(stderr, "%s %s: rc %d on %d\n", i % 2 ? "manual" : "macro", line, rc, on);
            abort();
        }
        fake_stop(&f, &svc);
    }
}

/* Pushing filament through the hot nozzle is use, however long it takes. */
static void test_material(void)
{
    start();
    material("set", 210, 0);
    run(29 * MINUTE);
    material("set", 210, 210);
    run(29 * MINUTE);
    material("feed", 210, 210);
    run(29 * MINUTE + 50 * STEP);
    material("unload", 210, 210);
    assert(svc.gcode_queue_active);
    run(30 * STEP);
    assert(svc.gcode_queue_active && f.target[0] == 210);
    while (svc.gcode_queue_active)
        run(STEP);
    assert(svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    expect_off(0, 210, 0);

    /* The head may have been moved since, so it comes back to the front
     * before the nozzle heats again. */
    size_t from = f.count;
    material("set", 210, 0);
    run(5 * STEP);
    assert(fake_find(&f, from, "G28 Z") < fake_find(&f, from, "M104 S210") && f.target[0] == 210);

    /* A load that starts in the last seconds runs its whole time. It ends
     * with the nozzle off, so there is nothing to tell later. */
    run(30 * MINUTE - 15 * STEP);
    from = f.count;
    double fed = f.fed;
    material("load", 210, 210);
    run(MINUTE);
    assert(svc.gcode_queue_active && f.target[0] == 210);
    while (svc.gcode_queue_active)
        run(STEP);
    assert(svc.status.manual_state == DENEB_MANUAL_COMPLETE && !f.target[0]);
    assert(f.fed > fed + 100 && fake_find(&f, from, "M140 S0") == f.count);
    run(60 * MINUTE);
    assert(!report().heat_off_id && svc.status.state == DENEB_PRINT_STATE_IDLE);

    /* The way to the front before a new target may go past the limit. */
    set("M84\",\"M104 S200");
    run(30 * MINUTE - 10 * STEP);
    from = f.count;
    material("set", 210, 200);
    for (int i = 0; i < 10; ++i) {
        fake_now_ms += STEP;
        (void)deneb_print_service_poll_motion(&svc); /* the controller is busy */
    }
    run(5 * STEP);
    assert(fake_find(&f, from, "G28 Z") < f.count && fake_find(&f, from, "M104 S0") == f.count);
    expect_off(5 * STEP, 210, 0);

    /* A target in a queue is use as well. */
    set("M104 S200");
    run(29 * MINUTE);
    set("M106 S0\",\"M104 S210");
    expect_off(5 * STEP, 210, 0);
    fake_stop(&f, &svc);
}

/* Heaters that are on without a command that this service knows of. */
static void test_restart(void)
{
    fake_start(&f, &svc);
    f.target[0] = 200;
    f.target[1] = 60;
    run(5 * STEP);
    expect_off(5 * STEP, 200, 60);
    fake_stop(&f, &svc);
}

/* A job owns its heaters, also through a long pause. Its heat ends the notice. */
static void test_job(void)
{
    FILE *file = fopen(path, "w");
    assert(file && fputs("M140 S60\nM104 S200\nM190 S60\nM109 S200\n", file) >= 0);
    for (int i = 0; i < 400; ++i)
        assert(fputs("G1 X20\nG1 X10\n", file) >= 0);
    assert(!fclose(file));
    start();
    set("M104 S200");
    expect_off(5 * STEP, 200, 0);
    send_ok("JOB<{\"file\":\"manual.gcode\",\"uuid\":\"12345678-1234-4123-8123-123456789abc\"}");
    for (int i = 0; i < 60 && fake_find(&f, 0, "G1 X20") == f.count; ++i)
        run(STEP);
    assert(fake_find(&f, 0, "G1 X20") < f.count && !report().heat_off_id);
    send_ok("PAUSE<{}");
    run(180 * MINUTE);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED && f.target[1] == 60);
    assert(!report().heat_off_id);
    fake_stop(&f, &svc);
    assert(!unlink(path));
}

int main(void)
{
    char dir[] = "./manual-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir) && !setenv("PATH", ".", 1));
    /* The touchscreen has recorded the unload in the settings. */
    FILE *uci = fopen("uci", "w");
    assert(uci && fputs("#!/bin/sh\n[ \"$2\" != show ] || echo \"" DENEB_PROFILE_NOZZLE_MATERIAL_KEY
                        "='" DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID "'\"\n", uci) >= 0);
    assert(!fclose(uci) && !chmod("uci", 0700));
    test_targets();
    test_confirmation();
    test_commands();
    test_material();
    test_restart();
    test_job();
    assert(!unlink("uci") && !chdir("..") && !rmdir(dir));
    return 0;
}
