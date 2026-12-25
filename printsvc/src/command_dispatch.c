/* SPDX-License-Identifier: MPL-2.0 */
#include "command_dispatch.h"

#include "command_format.h"
#include "command_reply.h"
#include "background_action.h"
#include "gcode_control.h"
#include "job_control.h"
#include "plate.h"
#include "macro_control.h"
#include "marlin_packet.h"
#include "pause_resume_control.h"
#include "service_context.h"
#include "status_state.h"

#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* The RPC runs before the motion tick. Leave controller input to its
 * normal reader, but never grant clearance over an unprocessed line. */
static bool controller_quiet(deneb_print_service_t *svc)
{
    const deneb_serial_transport_t *serial = &svc->serial;
    struct pollfd fd = {.fd = serial->fd, .events = POLLIN};
    if (fd.fd < 0 || poll(&fd, 1, 0) < 0 || (fd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
        deneb_status_invalidate_probe(&svc->status);
        return false;
    }
    return !fd.revents && !serial->rx_len && serial->rx_pending_pos == serial->rx_pending_len;
}

/* Formatting must also wait for immediate adjustments that bypass the
 * manual queue. Read-only probes can remain outstanding. */
static bool controller_work_pending(const deneb_flow_control_t *flow)
{
    for (size_t i = 0; i < DENEB_FLOW_WINDOW; ++i) {
        const deneb_flow_slot_t *slot = &flow->slots[i];
        if (slot->occupied && !slot->acknowledged &&
            !deneb_marlin_is_status_probe(slot->command))
            return true;
    }
    return false;
}

/* Called by the maintenance owner under the queue and maintenance locks.
 * Only an actual controller sample can authorize restart, never the
 * periodically republished status frame or an idle-looking boot state. */
static bool cold_idle(deneb_print_service_t *svc)
{
    const deneb_status_t *s = &svc->status;
    long long now = deneb_service_context_monotonic_ms();
    return svc->serial_ready && !svc->startup_heat_off && !svc->startup_status_probe_pending &&
           !svc->job_check && !svc->upload.attempt.high && !svc->abort_requested &&
           !svc->next_level_step &&
           !deneb_print_service_has_active_work(svc) && !svc->gcode_queue_count &&
           !deneb_flow_inflight(&svc->flow) && !svc->flow.handling_resend &&
           (s->state == DENEB_PRINT_STATE_IDLE || s->state == DENEB_PRINT_STATE_COMPLETE) &&
           (!s->req[0] || !strcmp(s->req, deneb_status_state_name(s->state))) &&
           (s->manual_state == DENEB_MANUAL_NONE || s->manual_state == DENEB_MANUAL_COMPLETE ||
            s->manual_state == DENEB_MANUAL_CANCELLED) &&
           !s->fault && s->error.code == DENEB_ERROR_NONE &&
           s->head_t_set == 0 && s->bed_t_set == 0 && s->cold_report &&
           s->material_sample_ms > 0 && now >= s->material_sample_ms &&
           now - s->material_sample_ms < DENEB_STATUS_STALE_MS &&
           deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_ABSENT &&
           controller_quiet(svc);
}

int deneb_command_dispatch_handle(deneb_print_service_t *svc,
                                  const deneb_command_t *cmd,
                                  char *reply, size_t reply_sz)
{
    if (!svc || !cmd || !reply || reply_sz == 0)
        return -1;

    /* A service that has just started has no job, whatever the caller still
     * shows, and the shutdown that runs is all that Stop could add. */
    if (cmd->type == DENEB_COMMAND_ABORT && svc->startup_heat_off && !svc->status.fault &&
        svc->status.state != DENEB_PRINT_STATE_ERROR) {
        int n = snprintf(reply, reply_sz, "{\"status\":\"ok\",\"message\":\"switching off heaters\","
                         "\"nothingStopped\":\"yes\"}");
        return n >= 0 && (size_t)n < reply_sz ? 0 : -1;
    }
    /* The status seen by the caller can predate a job change. Recheck
     * here in the same service iteration that applies the action. */
    if ((cmd->type == DENEB_COMMAND_PAUSE || cmd->type == DENEB_COMMAND_RESUME ||
         cmd->type == DENEB_COMMAND_ABORT) && cmd->uuid[0] &&
        strcmp(cmd->uuid, svc->status.uuid)) {
        deneb_command_reply_json(reply, reply_sz, "stale", "Print job changed");
        return -1;
    }
    if (cmd->type == DENEB_COMMAND_ACK_FILE_REFUSAL) {
        /* An asynchronous refusal must reach the terminal record poll
         * before it can be acknowledged, even by a very fast caller. */
        if (!cmd->file_refusal_id ||
            cmd->file_refusal_id != deneb_status_file_refusal_id(&svc->status) ||
            svc->job_check || svc->record.tracking || svc->abort_requested ||
            svc->gcode_queue_count || svc->fault_shutdown_started ||
            deneb_print_service_has_active_work(svc)) {
            deneb_command_reply_json(reply, reply_sz, "stale", "File refusal changed");
            return -1;
        }
        deneb_error_clear(&svc->status.error);
        return deneb_command_reply_ok(reply, reply_sz, "file refusal acknowledged");
    }
    if (svc->job_check && cmd->type != DENEB_COMMAND_ABORT &&
        cmd->type != DENEB_COMMAND_CHECK_IDLE &&
        cmd->type != DENEB_COMMAND_DISMISS_NOTICE) {
        deneb_command_reply_error(reply, reply_sz, "checking job file");
        return -1;
    }
    if (cmd->type == DENEB_COMMAND_GCODE || cmd->type == DENEB_COMMAND_MACRO ||
        cmd->type == DENEB_COMMAND_JOB || cmd->type == DENEB_COMMAND_RESUME) {
        /* The shutdown must not undo a target that was set after it began. */
        if (svc->startup_heat_off) {
            deneb_command_reply_error(reply, reply_sz,
                "switching off heaters after a restart, try again");
            return -1;
        }
        /* The controller has started again and has not taken a packet yet. */
        if (svc->flow.unsynced) {
            deneb_command_reply_error(reply, reply_sz, "controller is starting, try again");
            return -1;
        }
#ifdef DENEB_MAINTENANCE_LOCK
        /* Service dispatch is serialized. An owner taking exclusion after
         * this probe cannot obtain CHECK_COLD until this command has run.
         * Emergency abort and cancellation always bypass this gate. */
        int lock = deneb_background_action_share(DENEB_MAINTENANCE_LOCK);
        if (lock < 0) {
            deneb_command_reply_error(reply, reply_sz, "maintenance active");
            return -1;
        }
        close(lock);
#endif
        svc->status.cold_report = false;
    }
    switch (cmd->type) {
        case DENEB_COMMAND_CHECK_COLD:
            if (!cold_idle(svc)) {
                deneb_command_reply_json(reply, reply_sz, "stale", "Cold idle not confirmed");
                return -1;
            }
            return deneb_command_reply_ok(reply, reply_sz, "cold idle");

        case DENEB_COMMAND_CHECK_IDLE:
            if (svc->status.fault || svc->startup_heat_off ||
                deneb_print_service_has_active_work(svc) ||
                (!strcmp(cmd->payload, DENEB_COMMAND_CHECK_IDLE_FORMAT) &&
                 controller_work_pending(&svc->flow)) ||
                (svc->status.state != DENEB_PRINT_STATE_IDLE &&
                 svc->status.state != DENEB_PRINT_STATE_COMPLETE)) {
                deneb_command_reply_json(reply, reply_sz, "stale", "Printer is busy");
                return -1;
            }
            return deneb_command_reply_ok(reply, reply_sz, "idle");

        case DENEB_COMMAND_DISMISS_NOTICE:
            /* Only forgets the notice. The job stays over: no resume, motion or heat. */
            if (cmd->review[0]) {
                char current[65];
                deneb_print_record_review(&svc->record.interrupted, current);
                if (!svc->record.notice || strcmp(current, cmd->review)) {
                    deneb_command_reply_json(reply, reply_sz, "stale", "Notice changed");
                    return -1;
                }
            }
            if (deneb_print_service_dismiss_notice(svc)) {
                deneb_command_reply_error(reply, reply_sz, "no notice");
                return -1;
            }
            return deneb_command_reply_ok(reply, reply_sz, "notice dismissed");

        case DENEB_COMMAND_GCODE:
            return deneb_gcode_control_run(svc, cmd, reply, reply_sz);

        case DENEB_COMMAND_MACRO:
            return deneb_macro_control_run(svc, cmd, reply, reply_sz);

        case DENEB_COMMAND_JOB:
            return deneb_job_control_accept(svc, cmd, reply, reply_sz);

        case DENEB_COMMAND_ABORT:
            return deneb_job_control_abort(svc, reply, reply_sz);

        case DENEB_COMMAND_PLATE_CLEAR:
            if (!deneb_plate_clear(svc, cmd->plate_id)) {
                deneb_command_reply_error(reply, reply_sz, "plate clearance not confirmed");
                return -1;
            }
            return deneb_command_reply_ok(reply, reply_sz, "plate cleared");

        case DENEB_COMMAND_CANCEL_MANUAL: {
            char operation[32];
            if (deneb_command_extract_json_string(cmd->payload, "operation",
                                                   operation, sizeof(operation)) != 0)
                operation[0] = '\0';
            return deneb_job_control_cancel_manual(svc, deneb_manual_id_parse(operation),
                                                   reply, reply_sz);
        }

        case DENEB_COMMAND_PAUSE:
            return deneb_pause_resume_control_pause(svc, reply, reply_sz);

        case DENEB_COMMAND_RESUME:
            return deneb_pause_resume_control_resume(svc, reply, reply_sz);

        default:
            deneb_command_reply_error(reply, reply_sz, "unknown command");
            return -1;
    }
}
