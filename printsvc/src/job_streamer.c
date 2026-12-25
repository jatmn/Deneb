/* SPDX-License-Identifier: MPL-2.0 */
#include "job_streamer.h"

#include "config.h"
#include "error_map.h"
#include "gcode_command.h"
#include "gcode_control.h"
#include "job_lifecycle.h"
#include "motion_policy.h"
#include "motion_send_error.h"
#include "motion_sender.h"
#include "service_context.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    DENEB_JOB_PREPARE_DONE = 0,
    DENEB_JOB_PREPARE_HOME = 1,
    DENEB_JOB_PREPARE_HOME_DRAIN = 2,
    DENEB_JOB_PREPARE_HEAT = 3,
    DENEB_JOB_PREPARE_STARTUP = 4,
    DENEB_JOB_PREPARE_STARTUP_DRAIN = 5
};

#define DENEB_JOB_STREAM_WINDOW 1

static const char *const DENEB_JOB_PREPARE_HOME_COMMANDS[] = {
    "G90",
    /* The controller keeps the speed, the flow and the feeder limit of the
     * last file, also when Stop or a fault ended it. */
    "M220 S100",
    DENEB_GCODE_DEFAULT_FLOW,
    DENEB_GCODE_DEFAULT_EXTRUDER_LIMIT,
    DENEB_GCODE_NO_HOME_OFFSET,
    "G28 X Y Z", /* the plate first, "G28" alone would move all at once */
    DENEB_GCODE_FRONT_CENTER,
};

static const char *const DENEB_JOB_STARTUP_COMMANDS[] = {
    "G90",
    "M82",
    "G92 E0",
    "G0 F9000",
};

static int streamer_valid(const deneb_job_streamer_t *streamer)
{
    return streamer && streamer->status && streamer->flow && streamer->stream &&
           streamer->heater_wait && streamer->serial && streamer->job_active &&
           streamer->serial_ready && streamer->job_started_at &&
           streamer->job_elapsed_seconds && streamer->job_progress_started &&
           streamer->job_original_time_total && streamer->job_prepare_stage &&
           streamer->job_prepare_index && streamer->job_startup_index &&
           streamer->abort_requested &&
           streamer->finish_cleanup_pending &&
           streamer->finish_cleanup_policy && streamer->finish_cleanup_index &&
           streamer->planner_starvation_count;
}

static void update_job_timing(deneb_job_streamer_t *streamer)
{
    time_t now;
    int elapsed;

    if (!streamer || !streamer->status || !streamer->job_started_at ||
        !streamer->job_elapsed_seconds || !streamer->job_progress_started ||
        streamer->status->time_total <= 0)
        return;

    now = time(NULL);
    if (streamer->status->state == DENEB_PRINT_STATE_PAUSED ||
        streamer->status->state == DENEB_PRINT_STATE_PAUSING ||
        streamer->status->state == DENEB_PRINT_STATE_ABORTING ||
        streamer->status->state == DENEB_PRINT_STATE_COMPLETE ||
        streamer->status->state == DENEB_PRINT_STATE_ERROR ||
        !*streamer->job_active) {
        if (*streamer->job_started_at > 0 && now > *streamer->job_started_at)
            *streamer->job_elapsed_seconds +=
                (int)(now - *streamer->job_started_at);
        *streamer->job_started_at = 0;
        elapsed = *streamer->job_elapsed_seconds;
        if (elapsed >= streamer->status->time_total)
            streamer->status->time_left = 0;
        else
            streamer->status->time_left =
                streamer->status->time_total - elapsed;
        return;
    }

    if (streamer->status->state != DENEB_PRINT_STATE_PRINTING)
        return;

    if (!*streamer->job_progress_started) {
        *streamer->job_started_at = 0;
        streamer->status->time_left = streamer->status->time_total;
        return;
    }

    if (streamer->heater_wait && streamer->heater_wait->active) {
        if (*streamer->job_started_at > 0 && now > *streamer->job_started_at)
            *streamer->job_elapsed_seconds +=
                (int)(now - *streamer->job_started_at);
        *streamer->job_started_at = 0;
        elapsed = *streamer->job_elapsed_seconds;
        if (elapsed >= streamer->status->time_total)
            streamer->status->time_left = 0;
        else
            streamer->status->time_left =
                streamer->status->time_total - elapsed;
        return;
    }

    if (*streamer->job_started_at <= 0)
        *streamer->job_started_at = now;

    if (now <= *streamer->job_started_at)
        elapsed = *streamer->job_elapsed_seconds;
    else if (now - *streamer->job_started_at > 2147483647L)
        elapsed = streamer->status->time_total;
    else
        elapsed = *streamer->job_elapsed_seconds +
                  (int)(now - *streamer->job_started_at);

    if (elapsed >= streamer->status->time_total)
        streamer->status->time_left = 0;
    else
        streamer->status->time_left = streamer->status->time_total - elapsed;
}

static void clear_job_timer(deneb_job_streamer_t *streamer)
{
    if (streamer && streamer->job_started_at)
        *streamer->job_started_at = 0;
    if (streamer && streamer->job_elapsed_seconds)
        *streamer->job_elapsed_seconds = 0;
    if (streamer && streamer->job_progress_started)
        *streamer->job_progress_started = 0;
    if (streamer && streamer->job_original_time_total)
        *streamer->job_original_time_total = 0;
}

static int current_booked_elapsed(const deneb_job_streamer_t *streamer,
                                  time_t now)
{
    if (!streamer || !streamer->job_started_at ||
        !streamer->job_elapsed_seconds)
        return 0;

    if (*streamer->job_started_at <= 0 || now <= *streamer->job_started_at)
        return *streamer->job_elapsed_seconds;
    if (now - *streamer->job_started_at > 2147483647L)
        return 2147483647;
    return *streamer->job_elapsed_seconds +
           (int)(now - *streamer->job_started_at);
}

static void apply_gcode_timing_markers(deneb_job_streamer_t *streamer)
{
    time_t now;
    int elapsed;

    if (!streamer || !streamer->stream || !streamer->status ||
        !streamer->job_progress_started || !streamer->job_started_at ||
        !streamer->job_elapsed_seconds || !streamer->job_original_time_total ||
        streamer->status->time_total <= 0)
        return;

    now = time(NULL);
    if (*streamer->job_original_time_total <= 0)
        *streamer->job_original_time_total = streamer->status->time_total;

    if (streamer->stream->last_layer_zero &&
        !*streamer->job_progress_started) {
        *streamer->job_progress_started = 1;
        *streamer->job_started_at = now;
        *streamer->job_elapsed_seconds = 0;
        streamer->status->time_left = streamer->status->time_total;
    }

    if (!streamer->stream->last_time_elapsed_valid)
        return;

    elapsed = current_booked_elapsed(streamer, now);
    if (elapsed < 0)
        elapsed = 0;

    streamer->status->time_total =
        *streamer->job_original_time_total +
        elapsed - (int)(streamer->stream->last_time_elapsed + 0.5f);
    if (streamer->status->time_total < 1)
        streamer->status->time_total = 1;

    if (elapsed > streamer->status->time_total)
        elapsed = streamer->status->time_total;

    *streamer->job_progress_started = 1;
    *streamer->job_elapsed_seconds = elapsed;
    *streamer->job_started_at = now;
    streamer->status->time_left = streamer->status->time_total - elapsed;
}

/* Keep the normal Stop sequence in charge of outstanding commands. */
static int stop_with_reason(deneb_job_streamer_t *streamer, deneb_error_t reason)
{
    streamer->status->error = reason;
    *streamer->abort_requested = 1;
    return -1;
}

/* 1 when the heaters are ready, 0 while they still have time, else the Stop. */
static int poll_heat(deneb_job_streamer_t *streamer)
{
    if (deneb_heater_wait_ready(streamer->heater_wait, streamer->status)) {
        streamer->heater_wait->active = 0;
        return 1;
    }
    deneb_heater_wait_apply_status(streamer->heater_wait, streamer->status);
    deneb_error_t late = deneb_heater_wait_count(streamer->heater_wait, streamer->status,
                                                 deneb_service_context_monotonic_ms());
    return late.code == DENEB_ERROR_NONE ? 0 : stop_with_reason(streamer, late);
}

static int send_command_list(deneb_job_streamer_t *streamer,
                             const char *const *commands,
                             size_t command_count,
                             size_t *index)
{
    int sent_any = 0;

    while (*index < command_count) {
        int rc;
        if (deneb_flow_has_pending_barrier(streamer->flow) ||
            !deneb_flow_can_send(streamer->flow) ||
            deneb_flow_inflight(streamer->flow) >= DENEB_PRINTSVC_STREAM_WINDOW)
            return sent_any ? 1 : 0;
        rc = deneb_motion_sender_send_gcode(streamer->flow, streamer->serial,
                                            *streamer->serial_ready,
                                            commands[*index]);
        if (rc != 0) {
            char detail[96];
            if (rc == DENEB_MOTION_SEND_FLOW_FULL)
                return 0;
            snprintf(detail, sizeof(detail), "job prepare send failed: %s",
                     deneb_motion_send_error_name(rc));
            deneb_job_lifecycle_error(
                streamer->status,
                deneb_error_make(deneb_motion_send_error_code(rc), detail));
            return -1;
        }
        (*index)++;
        sent_any = 1;
    }
    return 2;
}

static int send_job_startup(deneb_job_streamer_t *streamer)
{
    size_t count = sizeof(DENEB_JOB_STARTUP_COMMANDS) /
                   sizeof(DENEB_JOB_STARTUP_COMMANDS[0]);

    return send_command_list(streamer, DENEB_JOB_STARTUP_COMMANDS, count,
                             streamer->job_startup_index);
}

static int stop_for_storage(deneb_job_streamer_t *streamer, const char *detail)
{
    return stop_with_reason(streamer, deneb_error_make(DENEB_ERROR_STORAGE, detail));
}

/* G92 X or Y moves the origin that M114 counts from, and homing that axis
 * restores it. A number after G28 X is where the controller then says it is.
 * Without a letter G92 changes nothing and G28 homes every axis. Like the
 * controller, take capital letters only. */
static void note_origin(deneb_status_t *status, const char *line)
{
    char code[DENEB_GCODE_CODE_SIZE];

    if (!strncmp(line, "G0 ", 3) || !strncmp(line, "G1 ", 3))
        return;
    (void)deneb_gcode_rule_find(line, code);
    bool home = !strcmp(code, "G28");
    if (!home && strcmp(code, "G92"))
        return;
    bool all = home && !strpbrk(line, "XYZ");
    for (int i = 0; i < 2; ++i) {
        const char *axis = strchr(line, "XY"[i]);
        if (axis || all)
            status->origin_shifted[i] = !home || (axis && strtof(axis + 1, NULL) != 0);
    }
}

static int poll_job_prepare(deneb_job_streamer_t *streamer)
{
    int rc;

    /* A break request after preparation has started needs normal Stop
     * cleanup, including in-flight commands. Before the first send we
     * can still abandon the job without issuing any commands. */
    if ((*streamer->job_prepare_stage != DENEB_JOB_PREPARE_HOME ||
         *streamer->job_prepare_index) && !deneb_gcode_stream_protected(streamer->stream))
        return stop_for_storage(streamer, "print job lost write protection");
    switch (*streamer->job_prepare_stage) {
        case DENEB_JOB_PREPARE_HOME:
            if (!*streamer->job_prepare_index &&
                (!deneb_gcode_stream_current(streamer->stream) ||
                 !deneb_gcode_stream_protected(streamer->stream))) {
                deneb_gcode_stream_close(streamer->stream);
                *streamer->job_active = 0;
                *streamer->job_prepare_stage = DENEB_JOB_PREPARE_DONE;
                streamer->heater_wait->active = 0;
                clear_job_timer(streamer);
                deneb_job_lifecycle_abort(streamer->status);
                streamer->status->error = deneb_error_make(DENEB_ERROR_STORAGE,
                                                            "print job changed or unreadable");
                streamer->status->error.policy_refused = 1; /* Nothing was sent. */
                return -1;
            }
            rc = send_command_list(
                streamer, DENEB_JOB_PREPARE_HOME_COMMANDS,
                sizeof(DENEB_JOB_PREPARE_HOME_COMMANDS) /
                    sizeof(DENEB_JOB_PREPARE_HOME_COMMANDS[0]),
                streamer->job_prepare_index);
            if (rc <= 0)
                return rc;
            if (rc == 1)
                return 1;
            *streamer->job_prepare_index = 0;
            *streamer->job_prepare_stage = DENEB_JOB_PREPARE_HOME_DRAIN;
            return 1;

        case DENEB_JOB_PREPARE_HOME_DRAIN:
            if (deneb_flow_inflight(streamer->flow) != 0)
                return 0;
            memset(streamer->status->origin_shifted, 0,
                   sizeof(streamer->status->origin_shifted));
            *streamer->job_prepare_stage = DENEB_JOB_PREPARE_HEAT;
            return 0;

        case DENEB_JOB_PREPARE_HEAT:
            rc = poll_heat(streamer);
            if (rc <= 0)
                return rc;
            *streamer->job_prepare_stage = DENEB_JOB_PREPARE_STARTUP;
            return 0;

        case DENEB_JOB_PREPARE_STARTUP:
            rc = send_job_startup(streamer);
            if (rc <= 0)
                return rc;
            if (rc == 1)
                return 1;
            *streamer->job_startup_index = 0;
            *streamer->job_prepare_stage = DENEB_JOB_PREPARE_STARTUP_DRAIN;
            return 1;

        case DENEB_JOB_PREPARE_STARTUP_DRAIN:
            if (deneb_flow_inflight(streamer->flow) != 0)
                return 0;
            if (!deneb_gcode_stream_end_prepare(streamer->stream))
                return stop_for_storage(streamer, "cannot release print job read lease");
            *streamer->job_prepare_stage = DENEB_JOB_PREPARE_DONE;
            return 0;

        default:
            *streamer->job_prepare_stage = DENEB_JOB_PREPARE_DONE;
            return 0;
    }
}

int deneb_job_streamer_poll(deneb_job_streamer_t *streamer)
{
    char line[DENEB_PRINTSVC_MAX_GCODE_LINE];
    int rc;

    if (!streamer_valid(streamer))
        return -1;
    if (!*streamer->job_active) {
        *streamer->abort_requested = 0;
        streamer->heater_wait->active = 0;
        return 0;
    }
    update_job_timing(streamer);

    if (streamer->status->state == DENEB_PRINT_STATE_ERROR) {
        deneb_gcode_stream_close(streamer->stream);
        deneb_flow_clear_inflight(streamer->flow);
        streamer->stream->line_number = 0;
        *streamer->job_active = 0;
        clear_job_timer(streamer);
        *streamer->finish_cleanup_pending = 0;
        *streamer->abort_requested = 0;
        *streamer->job_prepare_stage = DENEB_JOB_PREPARE_DONE;
        *streamer->job_prepare_index = 0;
        *streamer->job_startup_index = 0;
        streamer->heater_wait->active = 0;
        return -1;
    }

    if (streamer->status->state == DENEB_PRINT_STATE_PAUSED ||
        streamer->status->state == DENEB_PRINT_STATE_PAUSING)
    {
        update_job_timing(streamer);
        return 0;
    }

    if (*streamer->finish_cleanup_pending) {
        deneb_job_lifecycle_streaming(streamer->status);
        return 0;
    }

    if (*streamer->abort_requested) {
        deneb_gcode_stream_close(streamer->stream);
        deneb_flow_clear_inflight(streamer->flow);
        streamer->stream->line_number = 0;
        *streamer->job_active = 0;
        clear_job_timer(streamer);
        *streamer->finish_cleanup_pending = 0;
        deneb_job_lifecycle_abort(streamer->status);
        *streamer->abort_requested = 0;
        *streamer->job_prepare_stage = DENEB_JOB_PREPARE_DONE;
        *streamer->job_prepare_index = 0;
        *streamer->job_startup_index = 0;
        streamer->heater_wait->active = 0;
        return -2;
    }

    if (*streamer->job_prepare_stage != DENEB_JOB_PREPARE_DONE)
        return poll_job_prepare(streamer);

    rc = poll_heat(streamer);
    if (rc <= 0)
        return rc;

    if (deneb_flow_has_pending_barrier(streamer->flow) ||
        !deneb_flow_can_send(streamer->flow) ||
        deneb_flow_inflight(streamer->flow) >= DENEB_JOB_STREAM_WINDOW)
        return 0;

    rc = deneb_gcode_stream_next(streamer->stream, line, sizeof(line));
    if (rc < 0) {
        deneb_gcode_stream_close(streamer->stream);
        deneb_flow_clear_inflight(streamer->flow);
        streamer->stream->line_number = 0;
        *streamer->job_active = 0;
        clear_job_timer(streamer);
        *streamer->finish_cleanup_pending = 0;
        streamer->heater_wait->active = 0;
        deneb_job_lifecycle_error(streamer->status,
                                  deneb_error_make(DENEB_ERROR_STORAGE,
                                                   "job stream read failed"));
        return -1;
    }

    if (rc == 0) {
        if (deneb_flow_inflight(streamer->flow) != 0) {
            deneb_job_lifecycle_streaming(streamer->status);
            return 0;
        }
        deneb_gcode_stream_close(streamer->stream);
        streamer->heater_wait->active = 0;
        deneb_motion_policy_finish(streamer->finish_cleanup_policy);
        *streamer->finish_cleanup_index = 0;
        *streamer->finish_cleanup_pending = DENEB_FINISH_COOL;
        deneb_job_lifecycle_streaming(streamer->status);
        return 1;
    }

    deneb_job_lifecycle_streaming(streamer->status);
    if (deneb_flow_inflight(streamer->flow) == 0)
        (*streamer->planner_starvation_count)++;
    rc = deneb_motion_sender_send_gcode(streamer->flow, streamer->serial,
                                        *streamer->serial_ready, line);
    if (rc != 0) {
        char detail[96];
        if (rc == DENEB_MOTION_SEND_FLOW_FULL)
            return 0;
        deneb_gcode_stream_close(streamer->stream);
        deneb_flow_clear_inflight(streamer->flow);
        streamer->stream->line_number = 0;
        *streamer->job_active = 0;
        clear_job_timer(streamer);
        *streamer->finish_cleanup_pending = 0;
        streamer->heater_wait->active = 0;
        snprintf(detail, sizeof(detail), "job stream send failed: %s",
                 deneb_motion_send_error_name(rc));
        deneb_job_lifecycle_error(streamer->status,
                                  deneb_error_make(
                                      deneb_motion_send_error_code(rc),
                                      detail));
        return -1;
    }
    /* Capture non-blocking M104/M140 too, including an explicit off before
     * Pause, without waiting for a later temperature poll. */
    if (*line == 'M' || *line == 'm')
        deneb_gcode_note_sent(streamer->status, line);
    else
        note_origin(streamer->status, line);
    {
        int wait_bed = 0;
        int wait_nozzle = 0;
        float wait_target = 0.0f;
        if (deneb_gcode_stream_last_wait(streamer->stream, &wait_bed,
                                         &wait_nozzle, &wait_target) > 0) {
            if (wait_bed) {
                streamer->status->bed_t_set = wait_target;
                deneb_heater_wait_start_bed(streamer->heater_wait, wait_target,
                                            1.0f);
            } else if (wait_nozzle) {
                streamer->status->head_t_set = wait_target;
                deneb_heater_wait_start_head(streamer->heater_wait, wait_target,
                                             1.0f);
            }
            deneb_heater_wait_apply_status(streamer->heater_wait,
                                           streamer->status);
        }
    }
    apply_gcode_timing_markers(streamer);
    update_job_timing(streamer);
    return 1;
}
