/* SPDX-License-Identifier: MPL-2.0 */
#include "motion_runtime.h"

#include "config.h"
#include "error_map.h"
#include "job_lifecycle.h"
#include "motion_observer.h"
#include "motion_sender.h"
#include "print_state_rules.h"
#include "service_context.h"

#include <ctype.h>
#include <stdio.h>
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

    runtime->status->frame_light_pct = -1;
    runtime->status->material_sample_ms = 0;
    runtime->status->material_probe_ms = 0;
    if (deneb_serial_open(runtime->serial, DENEB_PRINTSVC_SERIAL_DEVICE,
                          DENEB_PRINTSVC_SERIAL_BAUD) == 0) {
        *runtime->serial_ready = 1;
        return 0;
    }

    *runtime->serial_ready = 0;
    runtime->status->material_sample_ms = 0;
    runtime->status->material_probe_ms = 0;
    return -1;
}

/* Connect prints one unnumbered temperature line immediately before the
 * numbered ACK. Accept only that order, with no second or late reading.
 * ACK-through, legacy "ok" and resend cannot substitute for this ACK. */
static void observe_resume_probe(deneb_resume_probe_t *probe, const char *line,
                                 bool head, bool bed, bool position, bool acknowledged)
{
    if (!probe)
        return;
    /* Only the position line following this poll's temperature ACK can
     * corroborate the held position. A bare ACK must never reuse the
     * position cached when Pause started. */
    if (probe->confirmed && probe->position_expected) {
        if (position && !probe->position_seen && !acknowledged) {
            probe->position_seen = true;
            return;
        }
        probe->position_expected = false;
        probe->position_confirmed = probe->position_seen && acknowledged &&
                                   deneb_flow_matches_ack(line, probe->position_sequence);
    } else if (position) {
        probe->position_confirmed = false;
    }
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

/* Require both Connect sensor pairs and zero output in the same M105
 * response. A partial bed report must not reuse a previous zero target. */
static bool cold_response(const deneb_status_t *s, const char *line, int end)
{
    const char *bed = strstr(line + end, " B");
    float current, target;
    int n = 0;
    return s->head_t_cur > 0 && s->head_t_cur < 50 && s->head_report_target == 0 &&
           !strncmp(line + end, "@0", 2) &&
           (line[end + 2] == 'f' || line[end + 2] == ' ') &&
           bed && !strstr(bed + 2, " B") &&
           sscanf(bed, " B%f/%f@0%n", &current, &target, &n) == 2 && n > 0 &&
           (!bed[n] || bed[n] == 't' || isspace((unsigned char)bed[n])) &&
           current > 0 && current < 50 && current == s->bed_t_cur && target == 0;
}

/* Bind a complete Connect T0 pair to the following numbered M105 ACK.
 * Date it from the request so a delayed reply cannot refresh stale heat. */
static void observe_material_probe(deneb_status_t *s, const char *line,
                                   bool head, bool bed, bool acknowledged)
{
    if (bed || head || strstr(line, " B") || strstr(line, "T0:"))
        s->cold_report = false;
    if (head || strstr(line, "T0:") || strstr(line, "T:")) {
        s->material_sample_ms = 0;
        int end = 0;
        float current, target;
        if (s->material_probe_ms > 0 && !s->material_probe_seen && head &&
            sscanf(line, "T0:%f /%f%n", &current, &target, &end) == 2 && end > 0 &&
            (!line[end] || isspace((unsigned char)line[end]) || line[end] == '@') &&
            !strstr(line + end, "T0:") && !strstr(line + end, "T:") &&
            current == s->head_t_cur && target == s->head_report_target) {
            s->material_probe_seen = true;
            s->cold_report = bed && cold_response(s, line, end);
            return;
        }
    }
    if (s->material_probe_ms > 0) {
        s->material_sample_ms = s->material_probe_seen && acknowledged &&
            deneb_flow_matches_ack(line, s->material_probe_sequence) ? s->material_probe_ms : 0;
        s->material_probe_ms = 0;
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
    int manual_work = runtime->status->state == DENEB_PRINT_STATE_MANUAL_HEATING ||
                      deneb_print_req_is_manual_stopping(runtime->status->req) ||
                      runtime->status->manual_state == DENEB_MANUAL_RUNNING ||
                      runtime->status->manual_state == DENEB_MANUAL_CANCELLING;
    int manual_pending = manual_work && !runtime->turning_heat_off;
    for (;;) {
        int n = deneb_serial_read_line(runtime->serial, line, sizeof(line));
        if (n < 0) {
            deneb_status_invalidate_probe(runtime->status);
            if ((manual_work || deneb_status_has_active_print(runtime->status)) &&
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
        if (strstr(line, "Marlin started"))
            runtime->position_lost = 1;
        unsigned int positions = status->position_report_count;
        unsigned int heads = status->head_report_count, beds = status->bed_report_count;
        unsigned int acks = runtime->flow->ack_count;
        int flow_rc = deneb_motion_observer_handle_line(
            runtime->status, runtime->heater_wait, runtime->flow, line,
            &resend_sequence);
        if (status->head_report_count != heads)
            runtime->status->head_report_ms = deneb_service_context_monotonic_ms();
        if (status->bed_report_count != beds)
            runtime->status->bed_report_ms = deneb_service_context_monotonic_ms();
        observe_material_probe(runtime->status, line, status->head_report_count != heads,
                               status->bed_report_count != beds,
                               runtime->flow->ack_count != acks);
        /* Faults dominate all subsequent transport recovery, including lines
         * in this same read batch. ACKs/temperatures may still be observed. */
        if (runtime->status->fault || runtime->status->state == DENEB_PRINT_STATE_ERROR)
            continue;
        if ((runtime->hold_position || runtime->expect_position ||
             status->state == DENEB_PRINT_STATE_PAUSING) &&
            looks_like_position(line) && status->position_report_count == positions) {
            deneb_job_lifecycle_error(runtime->status,
                deneb_error_make(DENEB_ERROR_SERIAL, "invalid pause position"));
            return -1;
        }
        observe_resume_probe(runtime->resume_probe, line,
                             status->head_report_count != heads,
                             status->bed_report_count != beds,
                             status->position_report_count != positions,
                             runtime->flow->ack_count != acks);
        /* A second position report in this same read batch must not hide
         * a change seen while paused or waiting for a reheat. */
        if (runtime->hold_position &&
            (x != status->x || y != status->y || z != status->z ||
             (e != status->e && !runtime->filament_may_move))) {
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
            runtime->position_lost = 1;
            /* Resync discards pending packets. That cannot be mistaken for
             * acknowledgment of a manual command or its drain barrier. */
            int would_drop_manual_work = manual_pending &&
                                         deneb_flow_inflight(runtime->flow) != 0;
            if (!would_drop_manual_work) {
                for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
                    const deneb_flow_slot_t *slot = &runtime->flow->slots[i];
                    if (slot->occupied && !slot->acknowledged)
                        deneb_position_tracker_dropped(&runtime->flow->position);
                }
                deneb_flow_resync_to_expected(runtime->flow);
            }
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
    runtime->status->frame_light_pct = -1;
    *runtime->serial_ready = 0;
    runtime->status->material_sample_ms = 0;
    runtime->status->material_probe_ms = 0;
}
