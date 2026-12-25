/* SPDX-License-Identifier: MPL-2.0 */
#include "command_format.h"
#include "manual_request.h"
#include "crc.h"
#include <stdio.h>
#include "gcode_control.h"
#include "ipc_zmq.h"
#include "job_control.h"
#include "material_workflow.h"
#include "print_profile.h"
#include "service_context.h"
#include "status_state.h"

#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static deneb_print_service_t svc;
static int wire[2];

static char last_frame[160];

static int submit(const char *frame)
{
    char reply[256];
    return deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply));
}

static int action(const char *action, int target, int previous)
{
    char payload[128];
    uint64_t request = deneb_manual_request_now();
    assert(!deneb_material_payload(payload, sizeof(payload), action, target, previous, request));
    assert(deneb_command_format_raw(DENEB_COMMAND_VERB_MACRO, payload, last_frame, sizeof(last_frame)) > 0);
    int result = submit(last_frame);
    /* Switching off and ending a load early are no operations of their own. */
    if (!result && target && strcmp(action, "finish"))
        assert(svc.status.manual_id == request);
    return result;
}

static void sample(const char *line)
{
    deneb_motion_runtime_t runtime;
    assert(!deneb_service_context_motion_runtime(&svc, &runtime));
    assert(write(wire[1], line, strlen(line)) == (ssize_t)strlen(line));
    assert(deneb_motion_runtime_poll(&runtime) > 0);
}

static void ack(void)
{
    while (deneb_flow_inflight(&svc.flow))
        assert(deneb_flow_handle_response(&svc.flow, "ok", NULL) == 1);
    svc.flow.moves_made = svc.move_check.waiting; /* so its report says */
}

static void measured(const char *line)
{
    svc.last_status_probe_ms = 0;
    assert(deneb_print_service_poll_motion(&svc) >= 0);
    assert(svc.status.material_probe_ms > 0);
    char response[96], packet[10];
    snprintf(packet, sizeof(packet), "o%02X20", svc.status.material_probe_sequence);
    snprintf(packet + 5, 5, "%02X\n", deneb_crc8((const uint8_t *)packet, 5));
    snprintf(response, sizeof(response), "%s%s", line, packet);
    sample(response);
    ack();
}

static void check_panel_sample(bool ready)
{
    char frame[1536];
    deneb_backend_status_state_t panel = {0};
    int n = deneb_status_serialize_frame(&svc.status, frame, sizeof(frame));
    assert(n > 6 && !strncmp(frame, "10001<", 6));
    assert(!deneb_status_state_apply_json_span(&panel, NULL, frame + 6, n - 6,
                                               NULL, 0, NULL, 0));
    assert(panel.material_sample_ms == (ready ? (uint64_t)svc.status.material_sample_ms : 0));
    assert(!!panel.material_sample_ms == ready);
    if (ready) {
        /* A full frame must still deliver Stop and the actual heater targets.
         * An omitted probe must clear the previous sample on the panel. */
        int shorter = deneb_status_serialize_frame(&svc.status, frame, (size_t)n);
        assert(shorter > 6 && shorter < n && frame[shorter - 1] == '}');
        assert(!deneb_status_state_apply_json_span(&panel, NULL, frame + 6, shorter - 6,
                                                   NULL, 0, NULL, 0));
        assert(!panel.material_sample_ms && panel.nozzle_temp_set == 210 && panel.native_stop_allowed);
    }
}

/* What the panel is told that the running operation does */
static int panel_phase(void)
{
    char frame[1536];
    deneb_backend_status_state_t panel = {0};
    int n = deneb_status_serialize_frame(&svc.status, frame, sizeof(frame));
    assert(n > 6 && !deneb_status_state_apply_json_span(&panel, NULL, frame + 6, n - 6,
                                                        NULL, 0, NULL, 0));
    assert(!panel.material_phase || panel.manual_state == DENEB_MANUAL_RUNNING);
    return panel.material_phase;
}

/* What the controller has received since the last call */
static const char *sent_lines(void)
{
    static char buf[2048];
    ssize_t n = read(wire[1], buf, sizeof(buf) - 1);
    if (n < 0) n = 0;
    for (ssize_t i = 0; i < n; i++)
        if (!buf[i]) buf[i] = ' ';
    buf[n] = 0;
    return buf;
}

/* M400 holds the controller until the move ends, and Stop behind it. */
static void hold(void)
{
    sent_lines();
    for (int i = 0; i < 6; ++i) {
        assert(!deneb_gcode_control_poll(&svc));
        ack();
    }
    const char *sent = sent_lines();
    /* The planned time counts only with the limits that a print may change. */
    const char *move = strstr(sent, "G1 E");
    assert(move && strstr(sent, "M203 E45") && strstr(sent, "M203 E45") < move);
    assert(strstr(sent, "M221 S100") && strstr(sent, "M221 S100") < move);
    assert(!strstr(sent, "M400"));
    assert(svc.gcode_queue_active && svc.status.manual_state == DENEB_MANUAL_RUNNING);
    /* The controller still answers, so the shown temperature stays live. */
    assert(deneb_print_service_poll_motion(&svc) >= 0); /* the queue had its turn */
    measured("T0:211/210\n");
    assert(svc.status.head_t_cur == 211 && svc.status.material_sample_ms);
}

static void drain(void)
{
    for (int i = 0; i < 16 && svc.gcode_queue_active; ++i) {
        assert(deneb_gcode_control_poll(&svc) >= 0);
        if (deneb_flow_inflight(&svc.flow))
            assert(svc.status.manual_state == DENEB_MANUAL_RUNNING);
        ack();
    }
    assert(!svc.gcode_queue_active && svc.status.manual_state == DENEB_MANUAL_COMPLETE);
}

/* The settings with this nozzle, and with a material that may still be in it.
 * They answer only a read with a time limit. */
static void write_settings(const char *dir, const char *size, const char *older, const char *first)
{
    char path[128];
    snprintf(path, sizeof(path), "%s/uci", dir);
    FILE *f = fopen(path, "w");
    assert(f);
    fprintf(f, "#!/bin/sh\n%s\n[ \"$2\" = show ] || exit 1\n"
            "echo \"" DENEB_PROFILE_NOZZLE_MATERIAL_KEY "='%s'\"\n"
            "echo \"" DENEB_PROFILE_SECTION "nozzle_size='%s'\"\n", first, older, size);
    assert(!fclose(f) && !chmod(path, 0700));
}

static void set_nozzle(const char *dir, const char *size)
{
    write_settings(dir, size, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, "");
}

/* All lines reached the controller, in this order. */
static void in_order(const char *sent, const char *const *lines)
{
    for (; *lines; ++lines) {
        sent = strstr(sent, *lines);
        assert(sent);
        sent += strlen(*lines);
    }
}

static const char *const park[] = {"G90", "G28 Z", "G28 X Y", "G0 X105 Y0 F9000", "M400", NULL};

static void heat(void)
{
    assert(!action("set", 210, (int)svc.status.head_t_set));
    drain();
    measured("T0:210/210\n");
}

static void cancel(void)
{
    char reply[128];
    assert(!deneb_job_control_cancel_manual(&svc, svc.status.manual_id, reply, sizeof(reply)));
    ack(); /* what the controller was busy with */
    for (int i = 0; i < 16 && svc.abort_cleanup_pending; i++) {
        assert(svc.status.manual_state == DENEB_MANUAL_CANCELLING);
        assert(deneb_job_control_poll_abort_cleanup(&svc) >= 0);
        ack();
    }
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLED && !svc.status.head_t_set);
}

/* A material action brings the head to the front of an empty plate before
 * anything gets hot or moves the filament. */
static void check_park(const char *dir)
{
    static const char *const heated[] = {"M400", "M104 S210", "M400", NULL};
    static const char *const fed[] = {"M400", "G92 E0", "G1 E1 F60", "M400", NULL};

    /* Homing is under way: the nozzle stays cold and Stop still works. */
    sent_lines();
    assert(!action("set", 210, 0));
    assert(panel_phase() == DENEB_MATERIAL_PHASE_PARK);
    assert(!svc.status.head_t_set);
    assert(!deneb_gcode_control_poll(&svc));
    ack(); /* G90 */
    for (int i = 0; i < 4; ++i)
        assert(!deneb_gcode_control_poll(&svc));
    const char *sent = sent_lines();
    assert(strstr(sent, "G28 Z") && !strstr(sent, "G28 X") && !strstr(sent, "M104"));
    assert(panel_phase() == DENEB_MATERIAL_PHASE_PARK);
    cancel();
    assert(!panel_phase());
    sent = sent_lines();
    assert(strstr(sent, "M401") && strstr(sent, "M104 S0") && !strstr(sent, "M104 S210"));
    assert(!strstr(sent, "G28 X"));

    assert(!action("set", 210, 0));
    drain();
    sent = sent_lines();
    in_order(sent, park);
    in_order(strstr(sent, "G0 X105"), heated);
    assert(svc.status.head_t_set == 210 && svc.status.state == DENEB_PRINT_STATE_MANUAL_HEATING);

    /* The head stays in front, so another target needs no second homing. */
    assert(!action("set", 220, 210));
    drain();
    assert(!strstr(sent_lines(), "G28") && svc.status.head_t_set == 220);
    heat();
    sent_lines();

    /* Another motion ends that. The next action homes again. */
    assert(!submit("GCODE<[\"G91\",\"G1 X1 F300\",\"G90\"]"));
    drain();
    measured("T0:210/210\n");
    sent_lines();
    assert(!action("feed", 210, 210));
    drain(); /* the report from before the homing is still fresh here */
    sent = sent_lines();
    in_order(sent, park);
    in_order(strstr(sent, "G0 X105"), fed);

    /* The same after switching off, also when the Web UI heats the nozzle. */
    assert(!action("set", 0, 210));
    ack();
    assert(!submit("GCODE<[\"M104 S210\"]"));
    ack();
    for (int late = 0; late < 3; ++late) {
        measured("T0:210/210\n");
        sent_lines();
        deneb_gcode_control_position_lost(&svc);
        assert(!action(late ? "load" : "feed", 210, 210));
        for (int i = 0; i < 5; ++i) {
            /* The controller reports nothing while it homes. */
            svc.status.material_sample_ms -= DENEB_STATUS_STALE_MS;
            assert(!deneb_gcode_control_poll(&svc));
            assert(panel_phase() == (svc.material_parked_ms ? DENEB_MATERIAL_PHASE_NONE :
                                                              DENEB_MATERIAL_PHASE_PARK));
            assert(action("finish", 210, 210) < 0);
            ack();
        }
        assert(!deneb_gcode_control_poll(&svc) && svc.material_parked_ms);
        assert(!panel_phase() && action("finish", 210, 210) < 0);
        in_order(sent_lines(), park);
        if (late < 2) {
            assert(!deneb_print_service_poll_motion(&svc));
            measured(late ? "T0:190/210\n" : "T0:211/210\n");
            assert(!strstr(sent_lines(), "G1 E"));
        } else {
            svc.material_parked_ms -= DENEB_STATUS_STALE_MS;
        }
        if (late) {
            assert(deneb_gcode_control_poll(&svc) < 0 && !strstr(sent_lines(), "G1 E"));
            assert(svc.status.manual_state == DENEB_MANUAL_ERROR);
        } else {
            drain();
            assert(strstr(sent_lines(), "G1 E1 F60"));
        }
    }

    /* A macro cannot get around it. */
    static const char *const extrusions[] = {"M83\nG1 E20 F300\nM82\n", "G92 E0\nG1 E1\n",
                                             "G92 E5\n", "G92 E0 E5\n", "G92 X0 E0\n"};
    char path[128], reply[128];
    snprintf(path, sizeof(path), "%s/feed.gcode", dir);
    for (size_t i = 0; i < sizeof(extrusions) / sizeof(extrusions[0]); i++) {
        FILE *f = fopen(path, "w");
        assert(f && fputs(extrusions[i], f) >= 0 && !fclose(f));
        assert(deneb_gcode_control_run_file(&svc, path, reply, sizeof(reply)) < 0);
        assert(!svc.gcode_queue_active && !*sent_lines() && !unlink(path));
    }
    assert(!action("set", 0, 210));
    ack();
}

/* Every macro that ships still runs, up to its last line. */
static void check_installed_macros(const char *dir)
{
    DIR *macros = opendir(dir);
    assert(macros);
    int count = 0, resets = 0;
    for (struct dirent *entry; (entry = readdir(macros)); ) {
        const char *end = strrchr(entry->d_name, '.');
        if (!end || strcmp(end, ".gcode"))
            continue;
        char path[512], line[160], last[160] = "", reply[128], sent[2048] = "";
        assert(snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name) < (int)sizeof(path));
        FILE *f = fopen(path, "r");
        assert(f);
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, ";\r\n")] = '\0';
            if (*line)
                strcpy(last, line);
        }
        assert(!fclose(f));
        while (*sent_lines()) {}
        if (deneb_gcode_control_run_file(&svc, path, reply, sizeof(reply))) {
            fprintf(stderr, "%s: %s\n", entry->d_name, reply);
            abort();
        }
        for (int i = 0; i < 64 && svc.gcode_queue_active; i++) {
            assert(deneb_gcode_control_poll(&svc) >= 0);
            ack();
            const char *more = sent_lines();
            assert(strlen(sent) + strlen(more) < sizeof(sent));
            strcat(sent, more);
        }
        assert(svc.status.manual_state == DENEB_MANUAL_COMPLETE && strstr(sent, last));
        resets += strstr(sent, "G92 E0") != NULL;
        count++;
    }
    assert(!closedir(macros) && count >= 13 && resets == 1);
}

/* With a part on the plate the head would run into it, and the filament would
 * land on it. Only switching off is left. */
static void check_occupied_plate(void)
{
    static const char *const moves[] = {"feed", "retract", "load", "unload"};
    heat();
    sent_lines();
    for (int failed = 0; failed < 2; failed++) {
        svc.status.plate_id = failed ? 0 : 27;
        svc.plate_restore_failed = failed;
        for (int parked = 1; parked >= 0; parked--) {
            if (!parked)
                deneb_gcode_control_position_lost(&svc);
            assert(action("set", 200, 210) < 0);
            for (size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); i++)
                assert(action(moves[i], 210, 210) < 0);
        }
        assert(!svc.gcode_queue_active && !*sent_lines() && svc.status.head_t_set == 210);
    }
    assert(!action("set", 0, 210));
    ack();
    assert(strstr(sent_lines(), "M104 S0") && !svc.status.head_t_set);
    assert(action("set", 210, 0) < 0 && !*sent_lines());
    svc.plate_restore_failed = false;
}

/* A load ends with a short retract and a cold nozzle, at the planned end or
 * when the person sees clean filament. */
static void check_load_end(void)
{
    static const char *const planned[] = {"M400", "G92 E0", "G1 E-2 F1500", "M400",
                                          "M104 S0", "M400", NULL};
    static const char *const early[] = {"M401", "G92 E0", "G1 E-2 F1500", "M400",
                                        "M104 S0", "M400", NULL};
    for (int run = 0; run < 4; run++) {
        bool done = run & 1, lost = run & 2;
        heat();
        if (lost) /* as after a controller restart: more lines go in front */
            deneb_gcode_control_position_lost(&svc);
        assert(!action("load", 210, 210));
        assert(panel_phase() == (lost ? DENEB_MATERIAL_PHASE_PARK : DENEB_MATERIAL_PHASE_NONE));
        assert(action("finish", 210, 210) < 0); /* nothing has moved yet */
        while (svc.gcode_queue_index < svc.material_park_count) {
            assert(!deneb_gcode_control_poll(&svc));
            ack();
        }
        hold();
        /* The panel offers Done now, and only now. */
        assert(panel_phase() == DENEB_MATERIAL_PHASE_FEED);
        assert(action("finish", 0, 0) < 0);
        sent_lines();
        if (done) {
            uint64_t id = svc.status.manual_id;
            assert(!action("finish", 210, 210));
            assert(svc.status.manual_id == id && !panel_phase());
            assert(action("finish", 210, 210) < 0);
        } else {
            svc.material_drain_ms = 1; /* the planned time is over */
            assert(!deneb_gcode_control_poll(&svc) && !panel_phase());
            assert(action("finish", 210, 210) < 0);
        }
        for (int i = 0; i < 6 && svc.status.head_t_set; i++) {
            ack();
            assert(!deneb_gcode_control_poll(&svc));
        }
        /* The controller wrote this before it read M104 S0. The page that
         * waits for the end must not take the old target for a hot nozzle. */
        sample("T0:209/210\n");
        assert(svc.gcode_queue_active && svc.status.head_t_set == 210);
        drain();
        const char *sent = sent_lines();
        in_order(sent, done ? early : planned);
        assert(done || !strstr(sent, "M401"));
        assert(!svc.status.head_t_set && svc.status.state == DENEB_PRINT_STATE_IDLE);
        assert(action("finish", 0, 0) < 0);
    }
    heat();
    assert(!action("unload", 210, 210));
    hold();
    assert(action("finish", 210, 210) < 0); /* an unload has no early end */
    cancel();
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    char tools[] = "/tmp/deneb-material-nozzle-XXXXXX";
    assert(mkdtemp(tools) && !setenv("PATH", tools, 1));
    set_nozzle(tools, "0.4");
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire));
    deneb_print_service_init(&svc);
    svc.serial.fd = wire[0];
    svc.serial_ready = 1;
    assert(submit("GCODE<[\"G92 E0\",\"G1 E360 F90\"]") < 0);
    assert(submit("GCODE<[\"n50g1e-1f60\"]") < 0);
    assert(submit("GCODE<[\"G280\"]") < 0);
    assert(submit("GCODE<[\"G1 X1\",\"G1E1\"]") < 0);
    assert(submit("GCODE<[\"G0 10\"]") < 0);
    assert(submit("GCODE<[\"G 0 280\"]") < 0);
    assert(submit("GCODE<[\"G0 11\"]") < 0);
    assert(submit("GCODE<[\"M0 302\"]") < 0);
    assert(submit("GCODE<[\"M3 02 S0\"]") < 0);
    assert(submit("GCODE<[\"G1 0\"]") < 0);
    assert(submit("GCODE<[\"G1 1\"]") < 0);
    assert(submit("GCODE<[\"M65838\"]") < 0);
    assert(submit("GCODE<[\"G+010\"]") < 0);
    assert(submit("GCODE<[\"M302 S0\"]") < 0);
    assert(submit("GCODE<[\"M92 X40\"]") < 0);
    assert(submit("GCODE<[\"G90\",\"m092Z800\"]") < 0);
    assert(submit("GCODE<[\"G1 X1 M302 S0\"]") < 0);
    assert(submit("GCODE<[\"G1X1G10\"]") < 0);
    assert(submit("GCODE<[\"M105 G90\"]") < 0);
    assert(submit("GCODE<[\"n3m0302s0\"]") < 0);
    assert(submit("GCODE<[\"G1 X1 ;comment\nG1 E1\"]") < 0);
    assert(submit("GCODE<[\"M117 hello\rG1 E1\"]") < 0);
    assert(!svc.gcode_queue_active && !svc.flow.sent_count);
    assert(submit("GCODE<[\"G92 E0\",\"G1 E360 F60\"]") < 0);
    assert(submit("GCODE<[\"G92 E0\",\"G1 E-360 F300\"]") < 0);
    assert(submit("MACRO<{\"macro\":\"deneb_material\",\"action\":\"set\",\"target\":210,\"previous\":0}x") < 0);
    assert(action("load", 0, 0) < 0);
    svc.job_active = 1;
    assert(action("set", 210, 0) < 0);
    svc.job_active = 0;
    assert(submit(last_frame) < 0 && !svc.status.head_t_set);
    check_installed_macros(argv[1]);
    check_park(tools);
    check_occupied_plate();
    check_load_end();
    assert(!action("set", 210, 0));
    drain();
    check_panel_sample(false);
    assert(action("feed", 210, 210) < 0);
    assert(action("retract", 210, 210) < 0);
    assert(action("load", 210, 210) < 0);
    sample("T0:210/210\n"); /* unsolicited */
    check_panel_sample(false);
    assert(action("load", 210, 210) < 0);
    measured("T0:210/210\nok\n"); /* unnumbered ACK */
    check_panel_sample(false);
    assert(action("load", 210, 210) < 0);
    measured("T0:210/210\nT0:210/210\n");
    assert(action("load", 210, 210) < 0);
    const char *bad[] = {"T0:207/210\n", "T0:235.1/210\n", "T0:210/0\n",
        "T0:207.99/210\n", "T0:210/210.01\n", /* display rounding must not authorize a move */
        "T0:210\n", "T0:210/210x\n", "T0:nan/210\n", "T0:inf/210\n", "T0:bad\n"};
    for (unsigned i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        svc.status.head_t_set = 210;
        measured("T0:210/210\n");
        measured(bad[i]);
        check_panel_sample(false);
        assert(action("unload", 210, 210) < 0 && !svc.gcode_queue_active);
    }
    assert(!deneb_material_temperature_ready(169, 170));
    /* A nozzle that is too hot does not hold up filament as a cold one does. */
    assert(deneb_material_temperature_ready(208, 210) && !deneb_material_temperature_ready(207.9f, 210));
    assert(deneb_material_temperature_ready(235, 210) && !deneb_material_temperature_ready(235.1f, 210));
    assert(deneb_material_temperature_ready(262.1f, 260));
    assert(!deneb_material_temperature_ready(261, 261));
    assert(!deneb_material_temperature_ready(210, NAN));
    measured("T0:213/210@0 B25/0@0\n");
    check_panel_sample(true);
    measured("T0:208/210@0 B25/0@0\n");
    check_panel_sample(true);
    svc.status.material_sample_ms -= DENEB_STATUS_STALE_MS;
    check_panel_sample(false);
    assert(action("unload", 210, 210) < 0);
    measured("T0:208/210@0 B25/0@0\n");
    svc.serial_ready = 0;
    assert(action("unload", 210, 210) < 0);
    svc.serial_ready = 1;
    assert(action("unload", 209, 209) < 0);
    assert(action("feed", 209, 209) < 0);
    for (int direction = 0; direction < 2; direction++) {
        assert(!action(direction ? "feed" : "retract", 210, 210));
        assert(!strcmp(svc.gcode_queue[2], "G92 E0"));
        assert(!strcmp(svc.gcode_queue[3], direction ? "G1 E1 F60" : "G1 E-1 F60"));
        assert(!strcmp(svc.gcode_queue[4], "M400"));
        drain();
        assert(submit(last_frame) < 0 && !svc.gcode_queue_active);
    }
    /* Without the record, a print could start with an empty nozzle or with
     * another material. Settings that fail or hang do not show it. */
    enum { NOT_RECORDED, FAILS, HANGS };
    for (int settings = NOT_RECORDED; settings <= HANGS; ++settings) {
        write_settings(tools, "0.4", settings ? DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID : "",
                       settings == HANGS ? "sleep 10" : settings ? "exit 1" : "");
        uint64_t before = svc.status.manual_id;
        for (int load = 0; load < 2; ++load) {
            long long asked = deneb_service_context_monotonic_ms();
            assert(action(load ? "load" : "unload", 210, 210) < 0 && !svc.gcode_queue_active);
            assert(deneb_service_context_monotonic_ms() - asked < 4000);
            assert(svc.status.manual_id == before && svc.status.head_t_set == 210);
            measured("T0:210/210\n");
        }
    }
    set_nozzle(tools, "0.4");
    assert(!action("unload", 210, 210));
    char retry[sizeof(last_frame)];
    strcpy(retry, last_frame);
    assert(!strcmp(svc.gcode_queue[3], "G1 E-360 F300"));
    assert(!strcmp(svc.gcode_queue[4], "M400"));
    assert(action("set", 0, 210) < 0 && action("load", 210, 210) < 0);
    hold();
    svc.material_drain_ms = 1; /* the planned time is over */
    drain();
    assert(strstr(sent_lines(), "M400"));
    uint64_t prior = svc.status.manual_id;
    unsigned sent = svc.flow.sent_count;
    assert(submit(retry) < 0);
    assert(!svc.gcode_queue_active && svc.flow.sent_count == sent);
    assert(svc.status.manual_id == prior && svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    assert(!action("load", 210, 210));
    assert(!strcmp(svc.gcode_queue[3], "G1 E180 F60")); /* three minutes */
    assert(svc.status.manual_id != prior);
    char reply[128];
    hold();
    long long now = deneb_service_context_monotonic_ms();
    assert(svc.material_drain_ms > now + 175000 && svc.material_drain_ms <= now + 182000);
    assert(deneb_job_control_cancel_manual(&svc, prior, reply, sizeof(reply)) < 0);
    assert(!deneb_job_control_cancel_manual(&svc, svc.status.manual_id, reply, sizeof(reply)));
    for (int i = 0; i < 16 && svc.abort_cleanup_pending; i++) {
        assert(svc.status.manual_state == DENEB_MANUAL_CANCELLING);
        assert(deneb_job_control_poll_abort_cleanup(&svc) >= 0);
        if (!i) assert(strstr(sent_lines(), "M401"));
        ack();
    }
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLED && svc.status.head_t_set == 0);
    check_panel_sample(false);
    heat();
    assert(!action("feed", 210, 210)); /* does not wait for the stopped load */
    drain();
    measured("T0:210/210\n");
    static const char *const sizes[][3] = {
        {"0.25", "G1 E112.5 F37.5", "G1 E1 F37.5"}, {"0.6", "G1 E270 F90", "G1 E1 F90"},
        {"0.80", "G1 E360 F120", "G1 E1 F120"}, {"1.2", "G1 E180 F60", "G1 E1 F60"}
    };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        set_nozzle(tools, sizes[i][0]);
        assert(!action("load", 210, 210));
        assert(!strcmp(svc.gcode_queue[3], sizes[i][1]));
        hold();
        svc.material_drain_ms = 1;
        drain();
        heat();
        assert(!action("feed", 210, 210) && !strcmp(svc.gcode_queue[3], sizes[i][2]));
        drain();
        measured("T0:210/210\n");
        /* Unloading does not press filament through the nozzle. */
        assert(!action("unload", 210, 210) && !strcmp(svc.gcode_queue[3], "G1 E-360 F300"));
        hold();
        svc.material_drain_ms = 1;
        drain();
        measured("T0:210/210\n");
    }
    assert(!action("load", 210, 210));
    svc.status.material_sample_ms -= DENEB_STATUS_STALE_MS;
    assert(deneb_gcode_control_poll(&svc) < 0 && !deneb_flow_inflight(&svc.flow));
    assert(!svc.gcode_queue_active && svc.status.manual_state == DENEB_MANUAL_ERROR);
    /* Also when only the move itself is left to send */
    assert(!action("set", 0, 210));
    ack();
    heat();
    assert(!action("load", 210, 210));
    while (*sent_lines()) {}
    svc.gcode_queue_index = 3;
    assert(!strcmp(svc.gcode_queue[svc.gcode_queue_index], "G1 E180 F60"));
    svc.status.material_sample_ms -= DENEB_STATUS_STALE_MS;
    assert(deneb_gcode_control_poll(&svc) < 0 && !*sent_lines());
    assert(!svc.gcode_queue_active && svc.status.manual_state == DENEB_MANUAL_ERROR);
    assert(action("set", 0, 190) < 0);
    assert(!action("set", 0, 210));
    assert(!svc.status.head_t_set);
    close(wire[0]);
    close(wire[1]);
    char uci[64];
    snprintf(uci, sizeof(uci), "%s/uci", tools);
    assert(!unlink(uci) && !rmdir(tools));
    return 0;
}
