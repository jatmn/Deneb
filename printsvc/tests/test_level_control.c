/* SPDX-License-Identifier: MPL-2.0 */
#include "buildplate_level.h"
#include "command_format.h"
#include "manual_request.h"
#include "gcode_control.h"
#include "ipc_zmq.h"
#include "job_control.h"
#include "macro_registry.h"
#include "status_state.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Read the tracked macro files, send only into a private pipe. */
int __wrap_deneb_macro_resolve(const char *name, char *path, size_t size)
{
    return deneb_macro_resolve_from_dir(name, ".", path, size);
}

static char last_frame[160];

static int submit(deneb_print_service_t *svc, const char *frame)
{
    char reply[256];
    return deneb_printsvc_ipc_handle_frame(svc, frame, reply, sizeof(reply));
}

static int send_request(deneb_print_service_t *svc, unsigned index, uint64_t previous,
                        uint64_t request)
{
    char payload[128];
    assert(!deneb_buildplate_level_payload(index, previous, request, payload, sizeof(payload)));
    assert(deneb_command_format_raw(DENEB_COMMAND_VERB_MACRO, payload, last_frame, sizeof(last_frame)) > 0);
    int result = submit(svc, last_frame);
    if (!result)
        assert(svc->status.manual_id == request);
    return result;
}

static int step(deneb_print_service_t *svc, unsigned index, uint64_t previous)
{
    return send_request(svc, index, previous, deneb_manual_request_now());
}

static void cancel(deneb_print_service_t *svc)
{
    char frame[128];
    snprintf(frame, sizeof(frame), "CANCEL_MANUAL<{\"operation\":\"%" PRIu64 "\"}",
             svc->status.manual_id);
    assert(!submit(svc, frame));
}

static void drain(deneb_print_service_t *svc)
{
    for (int i = 0; i < 16 && svc->gcode_queue_active; ++i) {
        assert(deneb_gcode_control_poll(svc) >= 0);
        while (deneb_flow_inflight(&svc->flow))
            assert(deneb_flow_handle_response(&svc->flow, "ok", NULL) == 1);
        svc->flow.moves_made = svc->move_check.waiting; /* so its report says */
    }
    assert(svc->status.manual_state == DENEB_MANUAL_COMPLETE);
}

/* The tracked macros have three paths. Check every queued command, including
 * clearance before crossing a clip, approach speed and release after M400. */
static void run_level_step(deneb_print_service_t *svc, unsigned index, uint64_t previous,
                           bool expect_reset)
{
    static const char *const wheel[] = {
        "G1 X122 Y216 F6000", "G1 X222 Y40 F6000", "G1 X23 Y40 F6000", "G1 X122 Y216 F6000"
    };
    bool first = index == DENEB_BUILDPLATE_LEVEL_STEP_1;
    bool finish = index == DENEB_BUILDPLATE_LEVEL_STEP_FINISH;
    assert(!step(svc, index, previous));
    size_t i = 0;
    if (expect_reset) {
        assert(!strcmp(svc->gcode_queue[i++], "G90"));
        assert(!strcmp(svc->gcode_queue[i++], "M206 X0 Y0 Z0"));
    }
    assert(!strcmp(svc->gcode_queue[i++], "G90"));
    if (first || finish) {
        assert(!strcmp(svc->gcode_queue[i++], "G28 Z"));
        assert(!strcmp(svc->gcode_queue[i++], "G28 X Y"));
    }
    if (!finish) {
        if (!first)
            assert(!strcmp(svc->gcode_queue[i++], "G1 Z5 F6000"));
        assert(!strcmp(svc->gcode_queue[i++], wheel[index]));
        if (first)
            assert(!strcmp(svc->gcode_queue[i++], "G1 Z5 F6000"));
        assert(!strcmp(svc->gcode_queue[i++], "G1 Z0.1 F300"));
    }
    assert(!strcmp(svc->gcode_queue[i++], "M400"));
    if (finish)
        assert(!strcmp(svc->gcode_queue[i++], "M18"));
    /* The service adds a final drain after the macro's own stop. */
    assert(!strcmp(svc->gcode_queue[i++], "M400"));
    assert(i == svc->gcode_queue_count);
    drain(svc);
}

static void test_manual_travel(int fd)
{
    deneb_print_service_t svc;
    deneb_print_service_init(&svc);
    svc.serial.fd = fd;
    svc.serial_ready = 1;
    const char *travel[] = {
        "MACRO<{\"macro\":\"home_and_center_head.gcode\"}",
        "MACRO<{\"macro\":\"home_release.gcode\"}",
        "MACRO<{\"macro\":\"move_buildplate_up.gcode\"}",
        "MACRO<{\"macro\":\"move_buildplate_down.gcode\"}",
        "MACRO<{\"macro\":\"print_finish.gcode\"}",
        "GCODE<[\"G28 Z\"]", "GCODE<[\"G91\",\"G1 Z1 F300\",\"G90\"]",
        "GCODE<[\"G90\",\"G0 X120 Y110\"]", "GCODE<[\"n3g0028\"]",
        "GCODE<[\"G2 I1 J1\"]", "GCODE<[\"g03x1\"]",
        "GCODE<[\"M104 S180\",\"G1X1\"]"
    };
    for (int failed = 0; failed < 2; ++failed) {
        svc.plate_restore_failed = failed;
        svc.status.plate_id = failed ? 0 : 42;
        for (size_t i = 0; i < sizeof(travel) / sizeof(travel[0]); ++i) {
            assert(submit(&svc, travel[i]) < 0);
            assert(!svc.status.manual_id && !svc.gcode_queue_count && !svc.gcode_queue_active);
            assert(!svc.status.head_t_set && !svc.flow.sent_count);
            assert(svc.status.plate_id == (failed ? 0 : 42));
        }
    }
    /* The controller would home for the letters in a comment. */
    assert(!submit(&svc, "GCODE<[\"M104 S180 ;G28\"]"));
    assert(!strcmp(svc.flow.slots[0].command, "M104 S180"));
    assert(svc.status.head_t_set == 180);
    assert(deneb_flow_handle_response(&svc.flow, "ok", NULL) == 1);
    assert(!submit(&svc, "GCODE<[\"M104 S0\",\"M140 S0\",\"M106 S0\"]"));
    drain(&svc);
    assert(!svc.status.head_t_set && svc.plate_restore_failed);
    svc.plate_restore_failed = false;
    assert(!submit(&svc, travel[0]));
    drain(&svc);
}

int main(void)
{
    deneb_print_service_t svc;
    int fd[2];
    assert(!pipe(fd));
    test_manual_travel(fd[1]);
    uint64_t before_startup = deneb_manual_request_now();
    deneb_print_service_init(&svc);
    svc.serial.fd = fd[1];
    svc.serial_ready = 1;
    assert(send_request(&svc, 0, 0, before_startup) < 0);
    uint64_t startup = svc.last_ui_request;
    /* Advance the apparent age without sleeping in the host test. */
    if (startup > DENEB_MANUAL_REQUEST_BIT + UINT64_C(5000000001)) {
        svc.last_ui_request = startup - UINT64_C(5000000001);
        assert(send_request(&svc, 0, 0, startup - UINT64_C(5000000000)) < 0);
        svc.last_ui_request = startup;
    }
    assert(submit(&svc, "MACRO<{\"macro\":\"buildplate_level_step1.gcode\"}") < 0);
    assert(submit(&svc, "MACRO<{\"macro\":\"buildplate_level_step1.gcode\",\"request\":\"4\"}") < 0);
    assert(submit(&svc, "MACRO<{\"macro\":\"buildplate_level_step1.gcode\",\"request\":\"18446744073709551615\"}") < 0);
    assert(step(&svc, 1, 4) < 0);
    /* A cached clear screen cannot start a new home on an occupied plate.
     * Clearing it later must not make the rejected request replayable. */
    svc.status.plate_id = 91;
    assert(step(&svc, 0, 0) < 0);
    assert(svc.status.plate_id == 91 && !svc.gcode_queue_active && !svc.flow.sent_count);
    svc.status.plate_id = 0;
    assert(submit(&svc, last_frame) < 0);
    svc.plate_restore_failed = true;
    assert(step(&svc, 0, 0) < 0 && !svc.gcode_queue_active);
    svc.plate_restore_failed = false;
    svc.manual_position.ready = true;
    assert(!step(&svc, 0, 0));
    assert(!strcmp(svc.gcode_queue[0], "G90"));
    assert(!strcmp(svc.gcode_queue[1], "G28 Z"));
    assert(!deneb_gcode_control_poll(&svc));
    assert(deneb_flow_handle_response(&svc.flow, "ok", NULL) == 1);
    assert(!deneb_gcode_control_poll(&svc));
    assert(svc.gcode_queue_index == 2 && deneb_flow_has_pending_barrier(&svc.flow));
    assert(!deneb_gcode_control_poll(&svc));
    assert(svc.gcode_queue_index == 2);
    uint64_t first = svc.status.manual_id;
    assert(step(&svc, 1, first) < 0);
    cancel(&svc);
    assert(!svc.gcode_queue_active && svc.abort_cleanup_pending);
    char frame[1536];
    deneb_backend_status_state_t panel = {0};
    assert(deneb_status_serialize_payload(&svc.status, frame, sizeof(frame)) > 0);
    assert(!deneb_status_state_apply_json(&panel, NULL, frame, NULL, 0, NULL, 0));
    assert(!panel.is_printing && !panel.native_active && !panel.native_stop_allowed);
    assert(panel.manual_id == first && panel.manual_state == DENEB_MANUAL_CANCELLING);
    assert(deneb_status_state_manual_busy(&panel));
    assert(!deneb_job_control_poll_abort_cleanup(&svc));
    assert(svc.abort_cleanup_index == 0);
    assert(deneb_flow_handle_response(&svc.flow, "ok", NULL) == 1);
    for (int i = 0; i < 16 && svc.abort_cleanup_pending; ++i) {
        assert(svc.status.manual_state == DENEB_MANUAL_CANCELLING);
        assert(deneb_job_control_poll_abort_cleanup(&svc) >= 0);
        if (deneb_flow_inflight(&svc.flow)) {
            const char *cmd = svc.abort_cleanup_policy.commands[svc.abort_cleanup_index - 1];
            assert(!strncmp(cmd, "M", 1) || !strcmp(cmd, "G90") || !strcmp(cmd, "G92 E0"));
            assert(deneb_flow_handle_response(&svc.flow, "ok", NULL) == 1);
        }
    }
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLED && !svc.next_level_step);
    assert(step(&svc, 1, first) < 0);

    /* Only the interrupted move above invalidated the manual position.
     * Between steps Cancel retires the successor without any serial I/O. */
    run_level_step(&svc, 0, 0, true);
    first = svc.status.manual_id;
    unsigned sent = svc.flow.sent_count;
    assert(submit(&svc, last_frame) < 0);
    assert(!svc.gcode_queue_active && svc.flow.sent_count == sent);
    assert(svc.status.manual_id == first && svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    svc.status.plate_id = 92;
    assert(step(&svc, 1, first) < 0 && !svc.gcode_queue_active);
    cancel(&svc);
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLED);
    assert(svc.status.plate_id == 92 && !svc.next_level_step);
    svc.status.plate_id = 0;
    assert(svc.flow.sent_count == sent && !svc.abort_cleanup_pending);
    assert(step(&svc, 1, first) < 0);

    run_level_step(&svc, 0, 0, false);
    first = svc.status.manual_id;
    assert(!submit(&svc, "GCODE<[\"G90\"]"));
    assert(!(svc.status.manual_id & DENEB_MANUAL_REQUEST_BIT));
    char reply[128];
    assert(deneb_job_control_cancel_manual(&svc, first, reply, sizeof(reply)) < 0);
    assert(svc.gcode_queue_active);
    drain(&svc);
    assert(step(&svc, 1, first) < 0);
    assert(step(&svc, 1, svc.status.manual_id) < 0);

    run_level_step(&svc, 0, 0, false);
    svc.manual_deadline_ms = 1;
    assert(step(&svc, 1, svc.status.manual_id) < 0);

    /* The wizard disappeared after Step 1. No Next or Cancel arrives. */
    run_level_step(&svc, 0, 0, false);
    uint64_t abandoned = svc.status.manual_id;
    sent = svc.flow.sent_count;
    deneb_gcode_control_refresh_manual_status(&svc);
    assert(svc.next_level_step == 1 && svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    svc.manual_deadline_ms = 0;
    deneb_gcode_control_refresh_manual_status(&svc);
    assert(svc.next_level_step == 1 && svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    svc.manual_deadline_ms = 1;
    deneb_gcode_control_refresh_manual_status(&svc);
    assert(!svc.next_level_step && svc.status.manual_state == DENEB_MANUAL_CANCELLED);
    assert(svc.status.manual_id == abandoned && !svc.abort_cleanup_pending);
    assert(!svc.gcode_queue_active && svc.flow.sent_count == sent);
    assert(step(&svc, 1, abandoned) < 0);

    run_level_step(&svc, 0, 0, false);
    assert(step(&svc, 1, first) < 0);
    assert(step(&svc, 2, svc.status.manual_id) < 0);
    assert(submit(&svc, "MACRO<{\"macro\":\"buildplate_level_step2.gcode\"}") < 0);
    for (int i = 1; i <= DENEB_BUILDPLATE_LEVEL_STEP_FINISH; ++i)
        run_level_step(&svc, i, svc.status.manual_id, false);
    assert(!svc.next_level_step);
    svc.status.head_t_set = 100;
    assert(step(&svc, 0, 0) < 0);
    close(fd[0]);
    deneb_print_service_close(&svc);
    return 0;
}
