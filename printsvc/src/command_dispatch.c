/* SPDX-License-Identifier: MPL-2.0 */
#include "command_dispatch.h"

#include "command_reply.h"
#include "gcode_control.h"
#include "job_control.h"
#include "macro_control.h"
#include "pause_resume_control.h"

#include <string.h>

int deneb_command_dispatch_handle(deneb_print_service_t *svc,
                                  const deneb_command_t *cmd,
                                  char *reply, size_t reply_sz)
{
    if (!svc || !cmd || !reply || reply_sz == 0)
        return -1;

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
    switch (cmd->type) {
        case DENEB_COMMAND_CHECK_IDLE:
            if (svc->status.fault || deneb_print_service_has_active_work(svc) ||
                (svc->status.state != DENEB_PRINT_STATE_IDLE &&
                 svc->status.state != DENEB_PRINT_STATE_COMPLETE)) {
                deneb_command_reply_json(reply, reply_sz, "stale", "Printer is busy");
                return -1;
            }
            return deneb_command_reply_ok(reply, reply_sz, "idle");

        case DENEB_COMMAND_DISMISS_NOTICE:
            /* Only forgets the notice. The job stays over: no resume, motion or heat. */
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
