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
    if (!result && strcmp(action, "set"))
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

/* What the controller has received since the last call */
static const char *sent_lines(void)
{
    static char buf[1024];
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
    for (int i = 0; i < 8 && svc.gcode_queue_active; ++i) {
        assert(deneb_gcode_control_poll(&svc) >= 0);
        if (deneb_flow_inflight(&svc.flow))
            assert(svc.status.manual_state == DENEB_MANUAL_RUNNING);
        ack();
    }
    assert(!svc.gcode_queue_active && svc.status.manual_state == DENEB_MANUAL_COMPLETE);
}

/* The nozzle size that the owner has set, as uci returns it */
static void set_nozzle(const char *dir, const char *size)
{
    char path[128];
    snprintf(path, sizeof(path), "%s/uci", dir);
    FILE *f = fopen(path, "w");
    assert(f);
    fprintf(f, "#!/bin/sh\n[ \"$3\" = " DENEB_PROFILE_SECTION "nozzle_size ] && echo %s\n", size);
    assert(!fclose(f) && !chmod(path, 0700));
}

int main(void)
{
    char tools[] = "/tmp/deneb-material-nozzle-XXXXXX";
    assert(mkdtemp(tools) && !setenv("PATH", tools, 1));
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
    assert(!action("set", 210, 0));
    ack();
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
    /* Removal confirmation gates XYZ travel, not filament-only service or Stop. */
    svc.status.plate_id = 27;
    for (int direction = 0; direction < 2; direction++) {
        assert(!action(direction ? "feed" : "retract", 210, 210));
        assert(!strcmp(svc.gcode_queue[2], "G92 E0"));
        assert(!strcmp(svc.gcode_queue[3], direction ? "G1 E1 F60" : "G1 E-1 F60"));
        assert(!strcmp(svc.gcode_queue[4], "M400"));
        drain();
        assert(submit(last_frame) < 0 && !svc.gcode_queue_active);
    }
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
    long long now = deneb_service_context_monotonic_ms();
    assert(svc.material_drain_ms > now + 175000 && svc.material_drain_ms <= now + 182000);
    hold();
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
    assert(!action("set", 210, 0));
    ack();
    measured("T0:210/210\n");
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
        svc.material_drain_ms = 1;
        drain();
        measured("T0:210/210\n");
        assert(!action("feed", 210, 210) && !strcmp(svc.gcode_queue[3], sizes[i][2]));
        drain();
        measured("T0:210/210\n");
        /* Unloading does not press filament through the nozzle. */
        assert(!action("unload", 210, 210) && !strcmp(svc.gcode_queue[3], "G1 E-360 F300"));
        svc.material_drain_ms = 1;
        drain();
        measured("T0:210/210\n");
    }
    assert(!action("load", 210, 210));
    svc.status.material_sample_ms -= DENEB_STATUS_STALE_MS;
    assert(deneb_gcode_control_poll(&svc) < 0 && !deneb_flow_inflight(&svc.flow));
    assert(!svc.gcode_queue_active && svc.status.manual_state == DENEB_MANUAL_ERROR);
    /* Also when only the move itself is left to send */
    assert(!action("set", 0, 210) && !action("set", 210, 0));
    ack();
    ack();
    measured("T0:210/210\n");
    assert(!action("load", 210, 210));
    while (*sent_lines()) {}
    svc.gcode_queue_index = svc.gcode_queue_count - 2;
    assert(!strcmp(svc.gcode_queue[svc.gcode_queue_index], "G1 E180 F60"));
    svc.status.material_sample_ms -= DENEB_STATUS_STALE_MS;
    assert(deneb_gcode_control_poll(&svc) < 0 && !*sent_lines());
    assert(!svc.gcode_queue_active && svc.status.manual_state == DENEB_MANUAL_ERROR);
    assert(action("set", 0, 190) < 0);
    assert(!action("set", 0, 210));
    assert(!svc.status.head_t_set);
    assert(svc.status.plate_id == 27);
    close(wire[0]);
    close(wire[1]);
    char uci[64];
    snprintf(uci, sizeof(uci), "%s/uci", tools);
    assert(!unlink(uci) && !rmdir(tools));
    return 0;
}
