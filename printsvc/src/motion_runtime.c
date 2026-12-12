/* SPDX-License-Identifier: MPL-2.0 */
#include "motion_runtime.h"

#include "config.h"
#include "error_map.h"
#include "job_lifecycle.h"
#include "motion_observer.h"
#include "motion_sender.h"
#include "print_state_rules.h"

#include <ctype.h>
#include <string.h>

static int runtime_valid(const deneb_motion_runtime_t *runtime)
{
    return runtime && runtime->status && runtime->heater_wait &&
           runtime->flow && runtime->serial && runtime->serial_ready;
}

int deneb_motion_runtime_open(deneb_motion_runtime_t *runtime)
{
    if (!runtime_valid(runtime))
        return -1;

    if (deneb_serial_open(runtime->serial, DENEB_PRINTSVC_SERIAL_DEVICE,
                          DENEB_PRINTSVC_SERIAL_BAUD) == 0) {
        *runtime->serial_ready = 1;
        return 0;
    }

    *runtime->serial_ready = 0;
    return -1;
}

/* Connect prints one unnumbered temperature line immediately before the
 * numbered ACK. Accept only that order, with no second or late reading.
 * ACK-through, legacy "ok" and resend cannot substitute for this ACK. */
static void observe_resume_probe(deneb_resume_probe_t *probe, const char *line,
                                 bool head, bool bed, bool acknowledged)
{
    if (!probe)
        return;
    if (probe->pending && !probe->has_head && head && !acknowledged &&
        strncmp(line, "T0:", 3) == 0) {
        probe->has_head = true;
        probe->has_bed = bed;
        return;
    }
    if (probe->pending && probe->has_head && acknowledged &&
        deneb_flow_matches_ack(line, probe->sequence)) {
        probe->pending = false;
        probe->confirmed = true;
    } else if (probe->pending || head || bed) {
        probe->pending = probe->confirmed = probe->previous_hot = false;
    }
}

static int looks_like_position(const char *line)
{
    while (isspace((unsigned char)*line))
        line++;
    return *line && strchr("XYZE", *line) &&
           (line[1] == ':' || line[1] == '=' || isspace((unsigned char)line[1]));
}

int deneb_motion_runtime_poll(deneb_motion_runtime_t *runtime)
{
    char line[DENEB_PRINTSVC_SERIAL_LINE];
    uint8_t resend_sequence = 0;
    int handled = 0;

    if (!runtime_valid(runtime))
        return -1;
    if (!*runtime->serial_ready)
        return 0;

    const deneb_status_t *status = runtime->status;
    const float x = status->x, y = status->y, z = status->z, e = status->e;
    /* Standalone heat still requires serial fault handling after a manual
     * operation has drained and is no longer running. */
    int manual_pending = runtime->status->state == DENEB_PRINT_STATE_MANUAL_HEATING ||
                         deneb_print_req_is_manual_stopping(runtime->status->req) ||
                         runtime->status->manual_state == DENEB_MANUAL_RUNNING ||
                         runtime->status->manual_state == DENEB_MANUAL_CANCELLING;
    for (;;) {
        int n = deneb_serial_read_line(runtime->serial, line, sizeof(line));
        if (n < 0) {
            if ((manual_pending || deneb_status_has_active_print(runtime->status)) &&
                !runtime->status->fault &&
                runtime->status->state != DENEB_PRINT_STATE_ERROR) {
                runtime->status->state = DENEB_PRINT_STATE_ERROR;
                runtime->status->error = deneb_error_make(DENEB_ERROR_SERIAL,
                                                          "active serial read failed");
            }
            return -1;
        }
        if (n == 0)
            break;

        handled++;
        unsigned int positions = status->position_report_count;
        unsigned int heads = status->head_report_count, beds = status->bed_report_count;
        unsigned int acks = runtime->flow->ack_count;
        int flow_rc = deneb_motion_observer_handle_line(
            runtime->status, runtime->heater_wait, runtime->flow, line,
            &resend_sequence);
        /* Faults dominate all subsequent transport recovery, including lines
         * in this same read batch. ACKs/temperatures may still be observed. */
        if (runtime->status->fault || runtime->status->state == DENEB_PRINT_STATE_ERROR)
            continue;
        if ((runtime->hold_position || status->state == DENEB_PRINT_STATE_PAUSING) &&
            looks_like_position(line) && status->position_report_count == positions) {
            deneb_job_lifecycle_error(runtime->status,
                deneb_error_make(DENEB_ERROR_SERIAL, "invalid pause position"));
            return -1;
        }
        observe_resume_probe(runtime->resume_probe, line,
                             status->head_report_count != heads,
                             status->bed_report_count != beds,
                             runtime->flow->ack_count != acks);
        /* A second position report in this same read batch must not hide
         * a change seen while paused or waiting for a reheat. */
        if (runtime->hold_position &&
            (x != status->x || y != status->y || z != status->z || e != status->e)) {
            runtime->status->state = DENEB_PRINT_STATE_ERROR;
            runtime->status->error = deneb_error_make(
                DENEB_ERROR_SERIAL, "position changed while paused");
            return -1;
        }
        int fatal = manual_pending || deneb_status_has_active_print(runtime->status);
        if (flow_rc == 2) {
            (void)resend_sequence;
            /* A resend rewrites every unacknowledged packet. Cancelled print or manual
             * motion cannot be replayed, so the cancellation is unconfirmed. */
            if (deneb_flow_has_pending_cancelled(runtime->flow)) {
                runtime->status->state = DENEB_PRINT_STATE_ERROR;
                runtime->status->error = deneb_error_make(
                    DENEB_ERROR_SERIAL, "cancelled motion resend refused");
                return -1;
            }
            if (deneb_motion_sender_resend_pending(runtime->flow,
                                                   runtime->serial,
                                                   *runtime->serial_ready) != 0) {
                if (!fatal)
                    continue;
                runtime->status->state = DENEB_PRINT_STATE_ERROR;
                runtime->status->error = deneb_error_make(DENEB_ERROR_SERIAL,
                                                          "resend failed");
                return -1;
            }
        } else if (flow_rc == 3) {
            /* Resync discards pending packets. That cannot be mistaken for
             * acknowledgment of a manual command or its drain barrier. */
            int would_drop_manual_work = manual_pending &&
                                         deneb_flow_inflight(runtime->flow) != 0;
            if (!would_drop_manual_work)
                deneb_flow_resync_to_expected(runtime->flow);
            if (would_drop_manual_work || (fatal && !runtime->allow_sequence_resync)) {
                runtime->status->state = DENEB_PRINT_STATE_ERROR;
                runtime->status->error = deneb_error_make(
                    DENEB_ERROR_SERIAL, "flow control sequence desync");
                return -1;
            }
        } else if (flow_rc < 0 && fatal) {
            runtime->status->state = DENEB_PRINT_STATE_ERROR;
            runtime->status->error = deneb_error_make(
                DENEB_ERROR_SERIAL, "flow control rejected response");
            return -1;
        }
    }

    return handled;
}

void deneb_motion_runtime_close(deneb_motion_runtime_t *runtime)
{
    if (!runtime_valid(runtime))
        return;

    deneb_serial_close(runtime->serial);
    *runtime->serial_ready = 0;
}
