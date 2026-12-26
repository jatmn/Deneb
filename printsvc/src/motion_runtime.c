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
#include <math.h>
#include <stdio.h>
#include <string.h>

/* The time doubles with each request that gets no answer, so they do not fill
 * the controller's receive buffer of 128 bytes: eight take 80 bytes, and that is
 * after 64 seconds. */
#define SILENCE_LIMIT_MS 32000
#define FIRST_SILENCE_LIMIT_MS 4000
/* A controller with a nozzle or plate above 50 degrees that gets no command for
 * five minutes switches the heaters off and ignores all moves from then on, but it
 * still acknowledges them. It says so only once, and nobody hears that while the
 * link is down. Only a command that waits for up to 15 moves can keep it silent for
 * that long. */
#define CONTROLLER_STOPS_MS 290000
#define LONG_COMMAND_LIMIT_MS 3600000
#define NO_ANSWER "controller did not answer for too long"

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
        s->cold_report = s->heat_off_report = false;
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
            s->heat_off_report = bed && target == 0 && s->bed_t_set == 0;
            return;
        }
    }
    if (s->material_probe_ms > 0 &&
        deneb_flow_matches_ack(line, s->material_probe_sequence)) {
        s->material_sample_ms = s->material_probe_seen && acknowledged ?
                                s->material_probe_ms : 0;
        s->material_probe_ms = 0;
    }
    /* Answers to earlier packets can come first, also to an earlier M105. */
    s->material_probe_seen = false;
}

typedef enum { MOVES_UNKNOWN, MOVES_MADE, MOVES_IGNORED } moves_t;

/* A controller that has stopped itself still acknowledges every command. The place that
 * it reports first follows the commands, and the count behind it follows the motors. Both
 * are the same when no move waits, except for up to 0.07 mm from rounding and from moves
 * that are too short. G28 makes them the same as well, but leaves Y and Z at 0 or below
 * instead of at 220 and 207. After a command that is not known here nothing can be told,
 * and the moves count as made. */
static moves_t judge_moves(const deneb_motion_runtime_t *runtime, const char *line,
                           const deneb_flow_slot_t *request)
{
    const float at[] = {runtime->status->x, runtime->status->y, runtime->status->z};
    const char *count = strstr(line, " count ");
    float steps[3];
    int end = 0;

    if (!request || request->sequence + 1 != runtime->flow->rest_sequence)
        return MOVES_UNKNOWN;
    if (!request->exact)
        return MOVES_MADE;
    if (!count ||
        sscanf(count, " count X:%f Y:%f Z:%f%n", &steps[0], &steps[1], &steps[2], &end) != 3)
        return MOVES_UNKNOWN;
    /* Damaged, or cut off: it has two decimals */
    if (!isfinite(steps[0]) || !isfinite(steps[1]) || count[end - 3] != '.')
        return MOVES_UNKNOWN;
    for (int axis = 0; axis < 3; axis++) {
        if (fabsf(at[axis] - steps[axis]) > 0.5f)
            return MOVES_IGNORED;
        if (runtime->end && !runtime->flow->position.home_offset[axis] &&
            runtime->end->at[axis] - at[axis] > 100)
            return MOVES_IGNORED;
    }
    return MOVES_MADE;
}

static int looks_like_position(const char *line)
{
    while (isspace((unsigned char)*line))
        line++;
    return *line && strchr("XYZE", *line) &&
           (line[1] == ':' || line[1] == '=' || isspace((unsigned char)line[1]));
}

static int transfer_failed(deneb_status_t *status, const char *detail)
{
    status->state = DENEB_PRINT_STATE_ERROR;
    status->error = deneb_error_make(DENEB_ERROR_SERIAL, detail);
    return -1;
}

/* Ask for an answer. Its temperature counts like that of a status request, so a
 * short gap does not end a material load. */
static int send_check(deneb_motion_runtime_t *runtime, long long now)
{
    deneb_status_t *status = runtime->status;
    uint8_t sequence = runtime->flow->next_sequence;
    int rc = deneb_motion_sender_send_check(runtime->flow, runtime->serial, 1);

    if (runtime->flow->next_sequence != sequence) { /* no repeated one */
        status->material_probe_ms = now;
        status->material_probe_sequence = sequence;
        status->material_probe_seen = false;
    }
    return rc;
}

/* Send refused packets again, and look for lost ones. */
static int poll_unanswered(deneb_motion_runtime_t *runtime, int fatal)
{
    deneb_flow_control_t *flow = runtime->flow;
    long long now = deneb_service_context_monotonic_ms();
    const deneb_flow_slot_t *oldest = deneb_flow_oldest(flow);
    /* When the planner is no longer full, the controller says so only once. */
    int waiting = oldest || (flow->controller_free_space_known && !flow->controller_free_space);
    int rc = 0;

    if (now < 0)
        return 0;
    if (!waiting || !flow->quiet_since_ms) {
        flow->quiet_since_ms = now;
        flow->silence_ms = DENEB_FLOW_SILENCE_MS;
    }
    long long silent = now - flow->quiet_since_ms;
    if (flow->handling_resend) {
        if (silent < DENEB_FLOW_RESEND_QUIET_MS)
            return 0;
        /* A resend repeats every waiting packet. Cancelled print or manual
         * motion cannot be replayed, so the cancellation is unconfirmed. */
        if (deneb_flow_has_pending_cancelled(flow))
            return transfer_failed(runtime->status, "cancelled motion resend refused");
        flow->handling_resend = 0;
        flow->quiet_since_ms = now;
        rc = deneb_motion_sender_resend_pending(flow, runtime->serial, 1);
    } else if (flow->unsynced && !waiting) {
        rc = send_check(runtime, now);
    } else if (fatal && silent >= (oldest && deneb_flow_waits_for_moves(oldest->command) ?
                                   LONG_COMMAND_LIMIT_MS : CONTROLLER_STOPS_MS)) {
        return transfer_failed(runtime->status, NO_ANSWER);
    } else if (silent >= flow->silence_ms) {
        long long limit = flow->unsynced ? FIRST_SILENCE_LIMIT_MS : SILENCE_LIMIT_MS;
        do {
            long long wait = flow->silence_ms + DENEB_FLOW_SILENCE_MS;
            flow->silence_ms += wait < limit ? wait : limit;
        } while (flow->silence_ms <= silent); /* one request after a pause of ours */
        rc = send_check(runtime, now);
    }
    return rc && fatal ? transfer_failed(runtime->status, "resend failed") : 0;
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
        if (n == 0) {
            /* An empty line comes before every answer of the controller. */
            if (runtime->serial->rx_pending_pos < runtime->serial->rx_pending_len)
                continue;
            break;
        }

        handled++;
        unsigned int rejects = runtime->flow->reject_count;
        unsigned int positions = status->position_report_count;
        unsigned int heads = status->head_report_count, beds = status->bed_report_count;
        unsigned int acks = runtime->flow->ack_count;
        const deneb_flow_slot_t *oldest = deneb_flow_oldest(runtime->flow);
        bool long_command = oldest && deneb_flow_waits_for_moves(oldest->command) &&
                            deneb_flow_matches_ack(line, oldest->sequence);
        bool too_late = false;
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
        if (runtime->flow->ack_count != acks || runtime->flow->reject_count != rejects) {
            long long now = deneb_service_context_monotonic_ms();
            too_late = !long_command && runtime->flow->quiet_since_ms &&
                       now - runtime->flow->quiet_since_ms >= CONTROLLER_STOPS_MS;
            runtime->flow->quiet_since_ms = now;
            runtime->flow->silence_ms = DENEB_FLOW_SILENCE_MS;
        }
        if (runtime->flow->unsynced && runtime->flow->ack_count != acks) {
            /* The heater shutdown after a start does not wait for a free place
             * in the planner. */
            runtime->flow->unsynced = 0;
            runtime->flow->controller_free_space_known = 0;
        }
        /* Faults dominate all subsequent transport recovery, including lines
         * in this same read batch. ACKs/temperatures may still be observed. */
        if (runtime->status->fault || runtime->status->state == DENEB_PRINT_STATE_ERROR) {
            if (*line == 'o') /* also the late answer to a retired command */
                runtime->flow->quiet_since_ms = deneb_service_context_monotonic_ms();
            continue;
        }
        if (strstr(line, "Marlin started")) {
            /* It counts from zero again and has forgotten all commands. A number
             * that one of them has by chance must not bring them back. */
            runtime->position_lost = 1;
            deneb_flow_clear_inflight(runtime->flow);
            runtime->flow->next_sequence = DENEB_FLOW_INITIAL_SEQUENCE;
            runtime->flow->unsynced = 1;
            continue;
        }
        if (status->position_report_count != positions) {
            moves_t moves = judge_moves(runtime, line, oldest);
            int *ignored = &runtime->flow->ignored_moves;
            *ignored = moves == MOVES_IGNORED ? *ignored + 1 : 0;
            runtime->flow->moves_made = moves == MOVES_MADE;
            if (*ignored > 1) { /* one can be damaged, it has no checksum */
                deneb_job_lifecycle_error(runtime->status,
                    deneb_error_make(DENEB_ERROR_CONTROLLER_STOPPED,
                                     "controller has stopped itself and ignores moves"));
                return -1;
            }
        }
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
        if (flow_rc == 3 && runtime->flow->unsynced) {
            /* So far only the first request went out, and it was not taken. */
            deneb_flow_resync_to_expected(runtime->flow);
        } else if (flow_rc == 3) {
            /* What the controller has done with the waiting packets is unknown.
             * Without any work these are only status requests. */
            runtime->position_lost = 1;
            deneb_flow_resync_to_expected(runtime->flow);
            if (fatal)
                return transfer_failed(runtime->status, "flow control sequence desync");
        } else if (flow_rc < 0 && fatal) {
            return transfer_failed(runtime->status, "flow control rejected response");
        } else if (too_late && fatal) {
            return transfer_failed(runtime->status, NO_ANSWER);
        }
    }

    if (runtime->status->fault || runtime->status->state == DENEB_PRINT_STATE_ERROR)
        return handled;
    int fatal = manual_pending || deneb_status_has_active_print(runtime->status);
    return poll_unanswered(runtime, fatal) != 0 ? -1 : handled;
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
