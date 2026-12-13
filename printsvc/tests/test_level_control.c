/* SPDX-License-Identifier: MPL-2.0 */
#include "buildplate_level.h"
#include "command_format.h"
#include "gcode_control.h"
#include "ipc_zmq.h"
#include "job_control.h"
#include "macro_registry.h"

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

static int submit(deneb_print_service_t *svc, const char *frame)
{
    char reply[256];
    return deneb_printsvc_ipc_handle_frame(svc, frame, reply, sizeof(reply));
}

static int step(deneb_print_service_t *svc, unsigned index, uint64_t previous)
{
    char payload[128], frame[160];
    assert(!deneb_buildplate_level_payload(index, previous, payload, sizeof(payload)));
    assert(deneb_command_format_raw(DENEB_COMMAND_VERB_MACRO, payload, frame, sizeof(frame)) > 0);
    return submit(svc, frame);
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
    }
    assert(svc->status.manual_state == DENEB_MANUAL_COMPLETE);
}

int main(void)
{
    deneb_print_service_t svc;
    int fd[2];
    assert(!pipe(fd));
    deneb_print_service_init(&svc);
    svc.serial.fd = fd[1];
    svc.serial_ready = 1;
    assert(step(&svc, 1, 4) < 0);
    assert(!step(&svc, 0, 0));
    assert(!strcmp(svc.gcode_queue[0], "G90"));
    assert(!strcmp(svc.gcode_queue[1], "G28"));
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
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLED);
    assert(step(&svc, 1, first) < 0);

    /* Between steps Cancel retires the successor without any serial I/O. */
    assert(!step(&svc, 0, 0));
    drain(&svc);
    first = svc.status.manual_id;
    unsigned sent = svc.flow.sent_count;
    cancel(&svc);
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLED);
    assert(svc.flow.sent_count == sent && !svc.abort_cleanup_pending);
    assert(step(&svc, 1, first) < 0);

    assert(!step(&svc, 0, 0));
    drain(&svc);
    first = svc.status.manual_id;
    assert(!submit(&svc, "GCODE<[\"G90\"]"));
    drain(&svc);
    assert(step(&svc, 1, first) < 0);
    assert(step(&svc, 1, svc.status.manual_id) < 0);

    assert(!step(&svc, 0, 0));
    drain(&svc);
    svc.manual_deadline_ms = 1;
    assert(step(&svc, 1, svc.status.manual_id) < 0);

    assert(!step(&svc, 0, 0));
    drain(&svc);
    assert(step(&svc, 1, first) < 0);
    assert(step(&svc, 2, svc.status.manual_id) < 0);
    assert(submit(&svc, "MACRO<{\"macro\":\"buildplate_level_step2.gcode\"}") < 0);
    for (int i = 1; i <= DENEB_BUILDPLATE_LEVEL_STEP_FINISH; ++i) {
        assert(!step(&svc, i, svc.status.manual_id));
        drain(&svc);
    }
    assert(!svc.next_level_step);
    svc.status.head_t_set = 100;
    assert(step(&svc, 0, 0) < 0);
    close(fd[0]);
    deneb_print_service_close(&svc);
    return 0;
}
