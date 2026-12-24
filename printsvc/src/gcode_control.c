/* SPDX-License-Identifier: MPL-2.0 */
#include "gcode_control.h"
#include "gcode_command.h"
#include "material_workflow.h"
#include "manual_request.h"
#include "service_context.h"

#include "command_reply.h"
#include "gcode_rewrite.h"
#include "motion_send_error.h"
#include "motion_sender.h"
#include "print_profile.h"
#include "print_state_rules.h"
#include "job_lifecycle.h"
#include <inttypes.h>
#include <time.h>

#include <ctype.h>
#include <stdio.h>
#include <string.h>

int deneb_gcode_control_manual_expired(const deneb_print_service_t *svc)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 1;
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000 >=
           svc->manual_deadline_ms;
}

static int parse_heater_target(const char *line, int *is_bed, float *target)
{
    char letter;
    int code;
    const char *s;

    if (!line || !is_bed || !target)
        return 0;

    if (sscanf(line, " %c%d", &letter, &code) != 2 ||
        toupper((unsigned char)letter) != 'M')
        return 0;

    if (code == 104)
        *is_bed = 0;
    else if (code == 140)
        *is_bed = 1;
    else
        return 0;

    s = strchr(line, 'S');
    if (!s)
        s = strchr(line, 's');
    if (!s || sscanf(s + 1, "%f", target) != 1)
        return 0;

    if (*target < 0.0f)
        *target = 0.0f;
    return 1;
}

static void apply_heater_target(deneb_status_t *status, const char *line)
{
    int is_bed = 0;
    float target = 0.0f;

    if (!status || !parse_heater_target(line, &is_bed, &target))
        return;

    if (is_bed)
        status->bed_t_set = target;
    else {
        status->material_sample_ms = 0;
        status->material_probe_ms = 0;
        status->head_t_set = target;
    }
}

void deneb_gcode_note_sent(deneb_status_t *status, const char *line)
{
    if (!status || !line)
        return;
    apply_heater_target(status, line);
    /* Panel, REST and streamed jobs share this controller. A different
     * lighting command invalidates a previously reported white level. */
    while (isspace((unsigned char)*line)) ++line;
    if ((*line != 'M' && *line != 'm') || strncmp(line + 1, "142", 3) ||
        isdigit((unsigned char)line[4]))
        return;
    status->frame_light_pct = -1;
    line += 4;
    while (isspace((unsigned char)*line)) ++line;
    if ((*line != 'w' && *line != 'W') || !isdigit((unsigned char)line[1]))
        return;
    int pwm = 0;
    for (++line; isdigit((unsigned char)*line); ++line) {
        pwm = pwm * 10 + (*line - '0');
        if (pwm > DENEB_GCODE_FRAME_LIGHT_MAX_PWM)
            return;
    }
    while (isspace((unsigned char)*line)) ++line;
    if (!*line || *line == ';')
        status->frame_light_pct = (pwm * 100 + DENEB_GCODE_FRAME_LIGHT_MAX_PWM / 2) /
                                  DENEB_GCODE_FRAME_LIGHT_MAX_PWM;
}

/* A heat wait keeps testing its own target, so a live change to that
 * heater would leave the wait unsatisfiable. */
static int heater_held_by_wait(const deneb_print_service_t *svc, int is_bed)
{
    const deneb_heater_wait_t *wait = &svc->heater_wait;
    return wait->active && (is_bed ? wait->wait_bed : wait->wait_head);
}

static int service_has_lifecycle_work(const deneb_print_service_t *svc)
{
    return svc && (svc->job_active || svc->abort_cleanup_pending ||
                   svc->finish_cleanup_pending);
}

int deneb_gcode_control_heater_targets_active(const deneb_print_service_t *svc)
{
    return svc && (svc->status.bed_t_set > 0.0f ||
                   svc->status.head_t_set > 0.0f);
}

void deneb_gcode_control_refresh_manual_status(deneb_print_service_t *svc)
{
    if (!svc || service_has_lifecycle_work(svc) ||
        svc->gcode_queue_active ||
        svc->heater_wait.active ||
        svc->status.state == DENEB_PRINT_STATE_ERROR || svc->status.fault)
        return;

    /* A lost wizard may never send Next or Cancel. Retire only a drained
     * point at a proven deadline. A failed clock read returns -1. */
    if (svc->next_level_step && svc->status.manual_state == DENEB_MANUAL_COMPLETE &&
        svc->manual_deadline_ms > 0 &&
        deneb_service_context_monotonic_ms() >= svc->manual_deadline_ms) {
        svc->next_level_step = 0;
        svc->status.manual_state = DENEB_MANUAL_CANCELLED;
    }

    if (deneb_gcode_control_heater_targets_active(svc)) {
        svc->status.time_total = 0;
        svc->status.time_left = 0;
        svc->status.state = DENEB_PRINT_STATE_MANUAL_HEATING;
        snprintf(svc->status.req, sizeof(svc->status.req), "%s",
                 DENEB_PRINT_REQ_MANUAL_HEATING);
        return;
    }

    if (svc->status.state == DENEB_PRINT_STATE_COMPLETE)
        return;
    svc->status.state = DENEB_PRINT_STATE_IDLE;
    snprintf(svc->status.req, sizeof(svc->status.req), "%s",
             DENEB_PRINT_REQ_IDLE);
}

static void apply_queued_heater_targets(deneb_print_service_t *svc)
{
    if (!svc)
        return;

    for (size_t i = 0; i < svc->gcode_queue_count; i++)
        apply_heater_target(&svc->status, svc->gcode_queue[i]);
    deneb_gcode_control_refresh_manual_status(svc);
}

static void clear_queue(deneb_print_service_t *svc)
{
    if (!svc)
        return;
    svc->gcode_queue_count = 0;
    svc->material_move_target = 0;
    svc->material_drain_ms = 0;
    svc->gcode_queue_index = 0;
    svc->gcode_queue_active = 0;
}

static int enqueue_rewrite(deneb_print_service_t *svc,
                           const deneb_gcode_rewrite_t *rewrite)
{
    if (!svc || !rewrite)
        return -1;

    for (size_t i = 0; i < rewrite->count; i++) {
        size_t slot = svc->gcode_queue_count;
        if (slot >= DENEB_PRINTSVC_GCODE_QUEUE_COMMANDS)
            return -1;
        snprintf(svc->gcode_queue[slot], sizeof(svc->gcode_queue[slot]), "%s",
                 rewrite->commands[i]);
        svc->gcode_queue_wait_bed[slot] = (i == 0) && rewrite->wait_for_bed;
        svc->gcode_queue_wait_nozzle[slot] =
            (i == 0) && rewrite->wait_for_nozzle;
        svc->gcode_queue_wait_target[slot] = rewrite->wait_target;
        svc->gcode_queue_count++;
    }
    return 0;
}

static int material_ready(const deneb_print_service_t *svc, int target)
{
    const deneb_status_t *s = &svc->status;
    return svc->serial_ready && !s->fault && !service_has_lifecycle_work(svc) &&
           s->head_t_set == target && !s->bed_t_set && deneb_status_material_sample_ready(s);
}

int deneb_gcode_control_poll(deneb_print_service_t *svc)
{
    if (!svc || !svc->gcode_queue_active)
        return 0;

    if (svc->status.fault || svc->status.state == DENEB_PRINT_STATE_ERROR ||
        deneb_gcode_control_manual_expired(svc)) {
        clear_queue(svc);
        svc->heater_wait.active = 0;
        svc->status.manual_state = DENEB_MANUAL_ERROR;
        if (!svc->status.fault)
            deneb_job_lifecycle_error(&svc->status,
                deneb_error_make(DENEB_ERROR_SERIAL, "manual operation timed out"));
        return -1;
    }

    if (svc->heater_wait.active) {
        if (!deneb_heater_wait_ready(&svc->heater_wait, &svc->status)) {
            deneb_heater_wait_apply_status(&svc->heater_wait, &svc->status);
            return 0;
        }
        svc->heater_wait.active = 0;
    }

    while (svc->gcode_queue_index < svc->gcode_queue_count) {
        size_t index = svc->gcode_queue_index;
        int rc;

        if (deneb_flow_has_pending_barrier(&svc->flow) ||
            !deneb_flow_can_send(&svc->flow) ||
            deneb_flow_inflight(&svc->flow) >= DENEB_PRINTSVC_STREAM_WINDOW)
            return 0;

        /* A full send window can delay the move and what goes before it.
         * Keep the final drain barrier even if telemetry later ages out. */
        if (svc->material_move_target && index + 1 < svc->gcode_queue_count &&
            !material_ready(svc, svc->material_move_target)) {
            clear_queue(svc);
            svc->status.manual_state = DENEB_MANUAL_ERROR;
            return -1;
        }
        /* The controller takes no command during M400. A load can last
         * minutes, so send M400 only at its end or Stop has to wait too. */
        if (index + 1 == svc->gcode_queue_count &&
            deneb_service_context_monotonic_ms() < svc->material_drain_ms)
            return 0;
        rc = deneb_motion_sender_send_gcode(&svc->flow, &svc->serial,
                                            svc->serial_ready,
                                            svc->gcode_queue[index]);
        if (rc != 0) {
            if (rc == DENEB_MOTION_SEND_FLOW_FULL)
                return 0;
            clear_queue(svc);
            svc->status.manual_state = DENEB_MANUAL_ERROR;
            svc->heater_wait.active = 0;
            deneb_job_lifecycle_error(&svc->status,
                deneb_error_make(deneb_motion_send_error_code(rc), "gcode failed"));
            return -1;
        }
        deneb_gcode_note_sent(&svc->status, svc->gcode_queue[index]);
        svc->gcode_queue_index++;

        if (svc->gcode_queue_wait_bed[index]) {
            deneb_heater_wait_start_bed(&svc->heater_wait,
                                        svc->gcode_queue_wait_target[index],
                                        1.0f);
            deneb_heater_wait_apply_status(&svc->heater_wait, &svc->status);
            return 0;
        }
        if (svc->gcode_queue_wait_nozzle[index]) {
            deneb_heater_wait_start_head(&svc->heater_wait,
                                         svc->gcode_queue_wait_target[index],
                                         1.0f);
            deneb_heater_wait_apply_status(&svc->heater_wait, &svc->status);
            return 0;
        }
    }

    if (deneb_flow_inflight(&svc->flow) != 0)
        return 0;
    clear_queue(svc);
    svc->status.manual_state = DENEB_MANUAL_COMPLETE;
    deneb_gcode_control_refresh_manual_status(svc);
    return 1;
}

static int manual_admit(deneb_print_service_t *svc, char *reply, size_t reply_sz)
{
    if (svc->status.fault || svc->status.state == DENEB_PRINT_STATE_ERROR ||
        service_has_lifecycle_work(svc) || svc->gcode_queue_active ||
        svc->pause_position_probe_pending ||
        svc->resume_policy_pending) {
        deneb_command_reply_error(reply, reply_sz, "printer busy or faulted");
        return -1;
    }
    clear_queue(svc);
    return 0;
}

/* Connect's travel commands are G words. Inspect the whole outgoing packet,
 * including compact or numbered commands. Permit only the stationary G words
 * used by the installed macros and the guarded filament workflow. */
static bool plate_allows_manual_line(const deneb_print_service_t *svc, const char *line)
{
    if ((!svc->status.plate_id && !svc->plate_restore_failed) || !strpbrk(line, "Gg"))
        return true;
    if (!strcmp(line, DENEB_GCODE_ABSOLUTE_MODE) ||
        !strcmp(line, DENEB_GCODE_RELATIVE_MODE) ||
        !strcmp(line, DENEB_GCODE_RESET_EXTRUDER))
        return true;
    return !strncmp(line, "G1 E", 4) && !strpbrk(line + 4, "GgXxYyZz");
}

static int manual_accept(deneb_print_service_t *svc, uint64_t request,
                         char *reply, size_t reply_sz)
{
    /* Check the entire expanded batch before publishing an operation or
     * applying any heater targets. Job cleanup uses its own motion policy. */
    for (size_t i = 0; i < svc->gcode_queue_count; ++i) {
        if (!plate_allows_manual_line(svc, svc->gcode_queue[i])) {
            clear_queue(svc);
            deneb_command_reply_error(reply, reply_sz, "build plate not confirmed clear");
            return -1;
        }
    }
    if (svc->gcode_queue_count >= DENEB_PRINTSVC_GCODE_QUEUE_COMMANDS) {
        clear_queue(svc);
        deneb_command_reply_error(reply, reply_sz, "gcode queue full");
        return -1;
    }
    size_t slot = svc->gcode_queue_count++;
    memcpy(svc->gcode_queue[slot], "M400", sizeof("M400"));
    svc->gcode_queue_wait_bed[slot] = 0;
    svc->gcode_queue_wait_nozzle[slot] = 0;
    svc->gcode_queue_wait_target[slot] = 0.0f;
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        clear_queue(svc);
        deneb_command_reply_error(reply, reply_sz, "operation clock unavailable");
        return -1;
    }
    /* Kernel monotonic time survives service restarts; a process-local
     * counter could match a different operation still awaited by the UI. */
    uint64_t id = (uint64_t)now.tv_sec * UINT64_C(1000000000) + now.tv_nsec;
    uint64_t previous = svc->status.manual_id;
    uint64_t generic = !(previous & DENEB_MANUAL_REQUEST_BIT) && previous >= id ?
                           previous + 1 : id;
    if (!request && (generic & DENEB_MANUAL_REQUEST_BIT)) {
        clear_queue(svc);
        deneb_command_reply_error(reply, reply_sz, "operation ID unavailable");
        return -1;
    }
    svc->status.manual_id = request ? request : generic;
    svc->status.manual_state = DENEB_MANUAL_RUNNING;
    svc->next_level_step = 0;
    svc->manual_deadline_ms = (long long)(id / UINT64_C(1000000)) +
                              DENEB_MANUAL_TIMEOUT_MS;
    apply_queued_heater_targets(svc);
    svc->gcode_queue_active = 1;
    /* Reply is acceptance, never completion. Publish terminal state only after
     * poll has drained the barrier. No commands execute inside dispatch. */
    int n = snprintf(reply, reply_sz,
                     "{\"status\":\"ok\",\"message\":\"gcode accepted\",\"operation\":\"%" PRIu64 "\"}",
                     svc->status.manual_id);
    return n >= 0 && (size_t)n < reply_sz ? 0 : -1;
}

int deneb_gcode_control_material(deneb_print_service_t *svc, const deneb_command_t *cmd,
                                 uint64_t request, char *reply, size_t reply_sz)
{
    if (manual_admit(svc, reply, reply_sz))
        return -1;
    char action[8], expected[128];
    int target, previous;
    if (sscanf(cmd->payload, "{\"macro\":\"" DENEB_MATERIAL_MACRO "\","
               "\"action\":\"%7[a-z]\",\"target\":%3d,\"previous\":%3d}",
               action, &target, &previous) != 3 ||
        deneb_material_payload(expected, sizeof(expected), action, target, previous, request) ||
        strcmp(expected, cmd->payload) || !svc->serial_ready ||
        svc->status.head_t_set != previous || svc->heater_wait.active)
        goto refused;
    if (!strcmp(action, "set")) {
        char line[32];
        if ((svc->status.state != DENEB_PRINT_STATE_MANUAL_HEATING &&
             svc->status.state != DENEB_PRINT_STATE_IDLE &&
             svc->status.state != DENEB_PRINT_STATE_COMPLETE) ||
            (target && svc->status.bed_t_set != 0) ||
            deneb_gcode_format_nozzle_target(target, line, sizeof(line)) ||
            deneb_motion_sender_send_gcode(&svc->flow, &svc->serial, svc->serial_ready, line))
            goto refused;
        deneb_gcode_note_sent(&svc->status, line);
        deneb_gcode_control_refresh_manual_status(svc);
        return deneb_command_reply_ok(reply, reply_sz, "material target accepted");
    }
    deneb_gcode_material_move_sequence_t seq = {0};
    if (target != previous || !material_ready(svc, target))
        goto refused;
    float nozzle = deneb_print_profile_nozzle_ratio();
    if (!strcmp(action, "feed") || !strcmp(action, "retract")) {
        if (deneb_gcode_format_extrude(!strcmp(action, "feed") ? 1 : -1,
                                       DENEB_GCODE_MATERIAL_LOAD_FEEDRATE_MM_MIN * nozzle,
                                       seq.move, sizeof(seq.move)))
            goto refused;
        seq.lines[0] = DENEB_GCODE_RESET_EXTRUDER;
        seq.lines[1] = seq.move;
    } else if (deneb_gcode_build_material_move_sequence(!strcmp(action, "unload"), nozzle, &seq)) {
        goto refused;
    }
    svc->material_move_target = target;
    if (seq.duration_ms)
        svc->material_drain_ms = deneb_service_context_monotonic_ms() + seq.duration_ms;
    /* A print can leave a lower feeder limit or another flow percentage in the
     * controller. Either changes how far and how long these moves run. */
    const char *const lines[] = {DENEB_GCODE_DEFAULT_EXTRUDER_LIMIT, DENEB_GCODE_DEFAULT_FLOW,
                                 seq.lines[0], seq.lines[1]};
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        snprintf(svc->gcode_queue[i], sizeof(svc->gcode_queue[i]), "%s", lines[i]);
        svc->gcode_queue_wait_bed[i] = svc->gcode_queue_wait_nozzle[i] = 0;
        svc->gcode_queue_count++;
    }
    return manual_accept(svc, request, reply, reply_sz);
refused:
    deneb_command_reply_error(reply, reply_sz, "material action unavailable");
    return -1;
}

/* A manual packet is one printable line. Check the entire packet before
 * interpreting comments, including display text suppressed by the rewriter. */
static int manual_line_allowed(const char *line)
{
    for (const unsigned char *p = (const unsigned char *)line; *p; ++p)
        if (*p < 32 || *p > 126)
            return 0;

    return deneb_gcode_line_allowed(line, DENEB_GCODE_MANUAL);
}

int deneb_gcode_control_run(deneb_print_service_t *svc,
                            const deneb_command_t *cmd,
                            char *reply, size_t reply_sz)
{
    if (!svc || !cmd || !reply || !reply_sz)
        return -1;

    for (size_t i = 0; i < cmd->gcode_count; ++i) {
        if (!manual_line_allowed(cmd->gcode[i])) {
            deneb_command_reply_error(reply, reply_sz, "unsupported manual command");
            return -1;
        }
    }

    /* Allow live print adjustments while keeping the manual queue exclusive. */
    if (cmd->gcode_count == 1 && plate_allows_manual_line(svc, cmd->gcode[0]) &&
        !svc->status.fault &&
        svc->status.state != DENEB_PRINT_STATE_ERROR &&
        !svc->gcode_queue_active &&
        !svc->abort_cleanup_pending && !svc->finish_cleanup_pending &&
        !svc->pause_position_probe_pending &&
        !svc->resume_policy_pending) {
        char letter;
        int code;
        if (sscanf(cmd->gcode[0], " %c%d", &letter, &code) == 2 &&
            toupper((unsigned char)letter) == 'M' &&
            (code == 104 || code == 140 || code == 106 || code == 107 || code == 142)) {
            int is_bed;
            float target;
            if ((code == 104 || code == 140) && svc->status.state == DENEB_PRINT_STATE_PAUSED) {
                deneb_command_reply_error(reply, reply_sz, "heater targets locked during pause");
                return -1;
            }
            if (parse_heater_target(cmd->gcode[0], &is_bed, &target) &&
                heater_held_by_wait(svc, is_bed)) {
                deneb_command_reply_error(reply, reply_sz, "heater held by print heat wait");
                return -1;
            }
            int rc = deneb_motion_sender_send_gcode(&svc->flow, &svc->serial,
                                                     svc->serial_ready, cmd->gcode[0]);
            if (rc != 0) {
                deneb_command_reply_error(reply, reply_sz, "adjustment not accepted");
                return -1;
            }
            deneb_gcode_note_sent(&svc->status, cmd->gcode[0]);
            deneb_gcode_control_refresh_manual_status(svc);
            deneb_command_reply_ok(reply, reply_sz, "gcode accepted");
            return 0;
        }
    }

    if (manual_admit(svc, reply, reply_sz) != 0)
        return -1;
    for (size_t i = 0; i < cmd->gcode_count; ++i) {
        deneb_gcode_rewrite_t rewrite;
        if (deneb_gcode_rewrite_line(cmd->gcode[i], &rewrite) < 0 ||
            enqueue_rewrite(svc, &rewrite) != 0) {
            clear_queue(svc);
            deneb_command_reply_error(reply, reply_sz, "gcode failed");
            return -1;
        }
    }
    return manual_accept(svc, 0, reply, reply_sz);
}

int deneb_gcode_control_run_file(deneb_print_service_t *svc, const char *path,
                                  char *reply, size_t reply_sz)
{
    return deneb_gcode_control_run_file_scoped(svc, path, 0, reply, reply_sz);
}

int deneb_gcode_control_run_file_scoped(deneb_print_service_t *svc, const char *path,
                                         uint64_t request, char *reply, size_t reply_sz)
{
    deneb_gcode_stream_t stream;
    char line[DENEB_PRINTSVC_MAX_GCODE_LINE];
    int rc;
    if (!svc || !path || !reply || !reply_sz)
        return -1;
    if (manual_admit(svc, reply, reply_sz) != 0)
        return -1;
    if (deneb_gcode_stream_open(&stream, path) != 0) {
        deneb_command_reply_error(reply, reply_sz, "macro failed");
        return -1;
    }
    while ((rc = deneb_gcode_stream_next(&stream, line, sizeof(line))) > 0) {
        size_t index = svc->gcode_queue_count;
        if (index >= DENEB_PRINTSVC_GCODE_QUEUE_COMMANDS - 1) {
            rc = -1;
            break;
        }
        snprintf(svc->gcode_queue[index], sizeof(svc->gcode_queue[index]), "%s", line);
        svc->gcode_queue_wait_bed[index] = 0;
        svc->gcode_queue_wait_nozzle[index] = 0;
        deneb_gcode_stream_last_wait(&stream, &svc->gcode_queue_wait_bed[index],
                                      &svc->gcode_queue_wait_nozzle[index],
                                      &svc->gcode_queue_wait_target[index]);
        svc->gcode_queue_count++;
    }
    deneb_gcode_stream_close(&stream);
    if (rc < 0) {
        clear_queue(svc);
        deneb_command_reply_error(reply, reply_sz, "macro failed or too large");
        return -1;
    }
    return manual_accept(svc, request, reply, reply_sz);
}
