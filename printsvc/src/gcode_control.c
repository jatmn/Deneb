/* SPDX-License-Identifier: MPL-2.0 */
#include "gcode_control.h"
#include "gcode_command.h"
#include "material_workflow.h"
#include "manual_request.h"
#include "service_context.h"

#include "command_format.h"
#include "command_reply.h"
#include "gcode_rewrite.h"
#include "motion_send_error.h"
#include "motion_sender.h"
#include "pause_resume_control.h"
#include "print_profile.h"
#include "settings_store.h"
#include "print_state_rules.h"
#include "status_state.h"
#include "job_lifecycle.h"
#include <inttypes.h>
#include <time.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Overridden only to try the limit out. */
#ifndef DENEB_MANUAL_HEAT_MINUTES
#define DENEB_MANUAL_HEAT_MINUTES 30
#endif
#define HEAT_OFF_RETRY_MS 3000
/* So often the position is asked for after the moves, because a report can get lost. */
#define MOVE_CHECK_LIMIT 8

int deneb_gcode_control_manual_expired(const deneb_print_service_t *svc)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 1;
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000 >=
           svc->manual_deadline_ms;
}

/* Whether Connect sets a heater for this command. It refuses a nozzle that is
 * not there. */
static int parse_heater_target(const char *line, int *is_bed, float *target)
{
    deneb_gcode_opcode_t op = deneb_gcode_opcode(line);
    const char *tool = strchr(line, 'T');
    float value;

    if (op.letter != 'M' || (op.code != 104 && op.code != 140) ||
        !deneb_gcode_word(line, 'S', &value))
        return 0;
    if (op.code == 104 && tool && (deneb_gcode_integer(tool + 1) & 255))
        return 0;

    *is_bed = op.code == 140;
    *target = value > 0 ? value : 0;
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

/* During a pause: the head is in front, the nozzle can be hot. */
static bool changing_material(const deneb_print_service_t *svc)
{
    return svc->park.stage == DENEB_PARK_CHANGING;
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
                 svc->startup_heat_off ? DENEB_PRINT_REQ_STARTING : DENEB_PRINT_REQ_MANUAL_HEATING);
        return;
    }

    if (svc->status.state == DENEB_PRINT_STATE_COMPLETE)
        return;
    svc->status.state = DENEB_PRINT_STATE_IDLE;
    snprintf(svc->status.req, sizeof(svc->status.req), "%s",
             svc->startup_heat_off ? DENEB_PRINT_REQ_STARTING : DENEB_PRINT_REQ_IDLE);
}

int deneb_gcode_control_heat_off(deneb_print_service_t *svc)
{
    /* A load can go on for minutes after the service that sent it is gone.
     * With the heaters off it would push filament into a cold nozzle. No report
     * shows that M401 arrived, so it goes last. */
    static const char *const commands[] = {"M104 S0", "M140 S0", "M401"};
    const size_t count = svc->startup_heat_off ? 3 : 2;
    deneb_heat_off_t *off = &svc->heat_off;
    const deneb_status_t *s = &svc->status;
    long long now = deneb_service_context_monotonic_ms();
    /* This also counts packets that a new packet number dropped. */
    unsigned open = svc->flow.sent_count - svc->flow.ack_count;

    if (off->sent == count && open == off->open && s->head_report_count != off->heads &&
        s->bed_report_count != off->beds && !deneb_gcode_control_heater_targets_active(svc)) {
        *off = (deneb_heat_off_t){0};
        return 1;
    }
    if (!off->tries || now - off->tried_ms >= HEAT_OFF_RETRY_MS) {
        if (off->tries >= DENEB_FLOW_RESEND_ATTEMPT_LIMIT) {
            off->tries = 0; /* a start goes on from here */
            return -1;
        }
        off->tries++;
        off->tried_ms = now;
        /* Lost packets go out again without this. Start over if none is open
         * and a heater is still on, or if a controller restart dropped some. */
        if (!deneb_flow_inflight(&svc->flow) && (off->sent == count || open != off->open))
            off->sent = 0;
    }
    if (!off->sent) {
        if (deneb_flow_inflight(&svc->flow) || !deneb_flow_can_send(&svc->flow))
            return 0;
        off->open = open;
        off->heads = s->head_report_count;
        off->beds = s->bed_report_count;
        svc->status.material_sample_ms = svc->status.material_probe_ms = 0;
    }
    /* The targets in the status stay as they are until the next report. */
    while (off->sent < count &&
           !deneb_motion_sender_send_gcode(&svc->flow, &svc->serial, svc->serial_ready,
                                           commands[off->sent]))
        off->sent++;
    return 0;
}

/* The time limit of manual heaters starts again. */
static void heat_used(deneb_print_service_t *svc)
{
    svc->heat_used_ms = 0;
    svc->heat_off = (deneb_heat_off_t){0};
}

/* Whether the controller sets a heater for this command. Only a material action
 * moves filament, and that counts as use as long as it runs. */
static bool needs_heat(const char *command)
{
    int is_bed;
    float target;
    return parse_heater_target(command, &is_bed, &target);
}

void deneb_gcode_control_poll_idle_heat(deneb_print_service_t *svc)
{
    long long now = deneb_service_context_monotonic_ms();
    /* The plate keeps the part warm during a pause. */
    bool heating = svc->job_active ? svc->status.head_t_set > 0 :
                                     deneb_gcode_control_heater_targets_active(svc);
    /* A job, a pause or a material move needs the heat. Other manual commands
     * do not, but the heaters wait until those have ended. A material change
     * during a pause waits for a person. */
    bool used = svc->gcode_queue_active ? svc->material_move_target != 0 :
                !changing_material(svc) && deneb_print_service_has_active_work(svc);

    if (heating)
        svc->status.heat_off_id = 0;
    if ((!heating && !svc->heat_off.tries) || used || !svc->serial_ready || now <= 0 ||
        svc->status.fault || svc->status.state == DENEB_PRINT_STATE_ERROR) {
        heat_used(svc);
        return;
    }
    if (!svc->heat_used_ms)
        svc->heat_used_ms = now;
    if (now - svc->heat_used_ms < DENEB_MANUAL_HEAT_MINUTES * 60000LL || svc->gcode_queue_active)
        return;
    if (changing_material(svc)) {
        deneb_pause_change_end(svc, DENEB_MANUAL_NONE, false);
        svc->park.change_heat_off_id = (uint64_t)now;
        return;
    }
    int rc = deneb_gcode_control_heat_off(svc);
    if (rc > 0)
        svc->status.heat_off_id = (uint64_t)now;
    else if (rc < 0)
        deneb_job_lifecycle_error(&svc->status,
            deneb_error_make(DENEB_ERROR_SERIAL, "heaters not confirmed off"));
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
    svc->material_park_count = 0;
    svc->material_parked_ms = 0;
    svc->material_move_target = 0;
    svc->material_move_index = 0;
    svc->material_move_ms = 0;
    svc->material_drain_ms = 0;
    svc->material_loading = false;
    svc->gcode_queue_index = 0;
    svc->gcode_queue_active = 0;
    svc->move_check = (deneb_move_check_t){0};
}

void deneb_gcode_control_end_change(deneb_print_service_t *svc, deneb_manual_state_t result,
                                    bool loaded)
{
    deneb_pause_change_end(svc, result, loaded);
    clear_queue(svc);
}

void deneb_gcode_control_position_lost(deneb_print_service_t *svc)
{
    svc->manual_position = (deneb_manual_position_t){0};
    svc->move_check = (deneb_move_check_t){0};
    svc->next_level_step = 0;
}

int deneb_gcode_control_check_moves(deneb_print_service_t *svc)
{
    deneb_move_check_t *check = &svc->move_check;

    if (!svc->serial_ready)
        return 1;
    if (!check->waiting) {
        *check = (deneb_move_check_t){.waiting = true};
        svc->flow.moves_made = false;
    }
    if (svc->flow.moves_made) {
        *check = (deneb_move_check_t){0};
        return 1;
    }
    if (!deneb_flow_can_send(&svc->flow))
        return 0;
    int rc = check->asked < MOVE_CHECK_LIMIT ?
        deneb_motion_sender_send_gcode(&svc->flow, &svc->serial, svc->serial_ready, "M114") :
        DENEB_MOTION_SEND_SERIAL;
    if (rc) {
        deneb_job_lifecycle_error(&svc->status,
            deneb_error_make(deneb_motion_send_error_code(rc), "position after the moves not reported"));
        return -1;
    }
    check->asked++;
    return 0;
}

static bool queue_moves_axes(const deneb_print_service_t *svc)
{
    for (size_t i = 0; i < svc->gcode_queue_count; i++)
        if (deneb_manual_position_needed(svc->gcode_queue[i]))
            return true;
    return false;
}

/* The panel offers to end a load only while finish_load() can take it. */
static void update_material_phase(deneb_print_service_t *svc)
{
    svc->status.material_phase =
        !svc->gcode_queue_active ? DENEB_MATERIAL_PHASE_NONE :
        svc->park.stage == DENEB_PARK_OPENING ||
        svc->material_park_count && !svc->material_parked_ms ? DENEB_MATERIAL_PHASE_PARK :
        svc->material_drain_ms && svc->gcode_queue_index == svc->material_move_index + 1 ?
            DENEB_MATERIAL_PHASE_FEED : DENEB_MATERIAL_PHASE_NONE;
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
    return svc->serial_ready && !s->fault &&
           (changing_material(svc) || (!service_has_lifecycle_work(svc) && !s->bed_t_set)) &&
           s->head_t_set == target && deneb_status_material_sample_ready(s);
}

/* The controller reports no temperature while it homes. Give it the time for
 * one report before the filament moves. None gets through while the link is
 * down either. If the last one is old, wait for the answer to the request. */
static bool material_sample_due(const deneb_print_service_t *svc)
{
    const deneb_status_t *s = &svc->status;
    long long now = deneb_service_context_monotonic_ms();

    if (s->material_probe_ms > 0 && now - s->material_sample_ms >= DENEB_STATUS_STALE_MS)
        return true;
    return svc->material_park_count && s->material_sample_ms < svc->material_parked_ms &&
           now - svc->material_parked_ms < DENEB_STATUS_STALE_MS;
}

static int poll_queue(deneb_print_service_t *svc)
{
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

        /* The barrier behind the homing and the way to the front has drained. */
        if (svc->material_park_count && index == svc->material_park_count &&
            !svc->material_parked_ms)
            svc->material_parked_ms = deneb_service_context_monotonic_ms();
        /* A full send window can delay the move and what goes before it.
         * Keep the lines after it even if telemetry later ages out. */
        if (svc->material_move_target && index >= svc->material_park_count &&
            index <= svc->material_move_index &&
            !material_ready(svc, svc->material_move_target)) {
            if (material_sample_due(svc))
                return 0;
            if (changing_material(svc)) {
                deneb_gcode_control_end_change(svc, DENEB_MANUAL_ERROR, false);
                return -1;
            }
            clear_queue(svc);
            svc->status.manual_state = DENEB_MANUAL_ERROR;
            return -1;
        }
        /* The controller takes no command during M400. A load can last
         * minutes, so send M400 only at its end or Stop has to wait too. */
        if (svc->material_drain_ms && index == svc->material_move_index + 1 &&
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
        deneb_manual_position_sent(&svc->manual_position, svc->gcode_queue[index]);
        deneb_gcode_note_sent(&svc->status, svc->gcode_queue[index]);
        if (needs_heat(svc->gcode_queue[index]))
            heat_used(svc);
        if (svc->material_move_ms && index == svc->material_move_index) {
            svc->material_drain_ms = deneb_service_context_monotonic_ms() + svc->material_move_ms;
            svc->status.needs_load = changing_material(svc);
        }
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
    if (queue_moves_axes(svc)) {
        int made = deneb_gcode_control_check_moves(svc);
        if (made <= 0)
            return made;
    }
    /* A temperature report from before the last heater command can have put
     * the old target back. The controller has taken every command by now. */
    apply_queued_heater_targets(svc);
    if (svc->material_loading && changing_material(svc)) {
        deneb_gcode_control_end_change(svc, DENEB_MANUAL_COMPLETE, true);
        return 0;
    }
    clear_queue(svc);
    svc->status.manual_state = DENEB_MANUAL_COMPLETE;
    deneb_gcode_control_refresh_manual_status(svc);
    return 1;
}

int deneb_gcode_control_poll(deneb_print_service_t *svc)
{
    if (!svc || !svc->gcode_queue_active)
        return 0;
    int rc = poll_queue(svc);
    update_material_phase(svc);
    return rc;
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

/* A paused job takes nothing but a material change. */
static int change_admit(deneb_print_service_t *svc, const char *action, int target,
                        char *reply, size_t reply_sz)
{
    const char *refusal = "printer busy or faulted";
    if (!svc->status.fault && !svc->gcode_queue_active && !deneb_pause_resume_control_busy(svc))
        refusal = strcmp(action, "feed") && strcmp(action, "retract") ?
            deneb_pause_change_refusal(svc, target) : "material action unavailable";
    if (refusal) {
        deneb_command_reply_error(reply, reply_sz, refusal);
        return -1;
    }
    clear_queue(svc);
    return 0;
}

static bool plate_occupied(const deneb_print_service_t *svc)
{
    return svc->status.plate_id || svc->plate_restore_failed;
}

/* Connect's travel commands are G words. Inspect the whole outgoing packet,
 * including compact or numbered commands. Permit only the stationary G words
 * used by the installed macros. Filament needs a clear plate as well: it
 * would land on the part. */
static bool plate_allows_manual_line(const deneb_print_service_t *svc, const char *line)
{
    return !plate_occupied(svc) || !strpbrk(line, "Gg") ||
           !strcmp(line, DENEB_GCODE_ABSOLUTE_MODE) ||
           !strcmp(line, DENEB_GCODE_RELATIVE_MODE) ||
           !strcmp(line, DENEB_GCODE_RESET_EXTRUDER);
}

static int queue_insert(deneb_print_service_t *svc, size_t slot, const char *line)
{
    size_t tail = svc->gcode_queue_count - slot;
    if (svc->gcode_queue_count >= DENEB_PRINTSVC_GCODE_QUEUE_COMMANDS)
        return -1;
    memmove(svc->gcode_queue[slot + 1], svc->gcode_queue[slot], tail * sizeof(svc->gcode_queue[0]));
    memmove(&svc->gcode_queue_wait_bed[slot + 1], &svc->gcode_queue_wait_bed[slot],
            tail * sizeof(svc->gcode_queue_wait_bed[0]));
    memmove(&svc->gcode_queue_wait_nozzle[slot + 1], &svc->gcode_queue_wait_nozzle[slot],
            tail * sizeof(svc->gcode_queue_wait_nozzle[0]));
    memmove(&svc->gcode_queue_wait_target[slot + 1], &svc->gcode_queue_wait_target[slot],
            tail * sizeof(svc->gcode_queue_wait_target[0]));
    snprintf(svc->gcode_queue[slot], sizeof(svc->gcode_queue[slot]), "%s", line);
    svc->gcode_queue_wait_bed[slot] = svc->gcode_queue_wait_nozzle[slot] = 0;
    svc->gcode_queue_wait_target[slot] = 0.0f;
    svc->gcode_queue_count++;
    /* The plan of a material action counts its lines. */
    svc->material_park_count += svc->material_park_count > slot;
    svc->material_move_index += svc->material_move_target && svc->material_move_index >= slot;
    return 0;
}

/* Puts a command of the service's own into the queue. It counts in the plan
 * like any other, so that the plan and the controller cannot drift apart. */
static int plan_insert(deneb_print_service_t *svc, deneb_manual_position_t *p, size_t *slot,
                       const char *line)
{
    if (queue_insert(svc, *slot, line))
        return -1;
    deneb_manual_position_sent(p, line);
    ++*slot;
    return 0;
}

/* Let every queued move start from a homed axis and end inside the machine.
 * Returns what changed as DENEB_COMMAND_* notes, or -1. */
static int queue_check_moves(deneb_print_service_t *svc)
{
    deneb_manual_position_t p = svc->manual_position;
    bool relative = p.relative;
    int notes = 0;
    size_t i = 0;

    /* These go in front of the whole batch. A mode that the batch or an
     * earlier request sets itself stays in force. */
    for (size_t line = 0; !p.ready && line < svc->gcode_queue_count; ++line)
        if (deneb_manual_position_needed(svc->gcode_queue[line]) &&
            (plan_insert(svc, &p, &i, DENEB_GCODE_ABSOLUTE_MODE) ||
             plan_insert(svc, &p, &i, DENEB_GCODE_NO_HOME_OFFSET) ||
             (relative && plan_insert(svc, &p, &i, DENEB_GCODE_RELATIVE_MODE))))
            return -1;

    for (; i < svc->gcode_queue_count; ++i) {
        const char *home[DENEB_MANUAL_HOME_COMMANDS];
        size_t count = deneb_manual_position_home_first(&p, svc->gcode_queue[i], home);
        for (size_t j = 0; j < count; ++j) {
            if (plan_insert(svc, &p, &i, home[j]))
                return -1;
            notes |= DENEB_COMMAND_HOMES_FIRST;
        }
        int limited = deneb_manual_position_limit(&p, svc->gcode_queue[i],
                                                  sizeof(svc->gcode_queue[i]));
        if (limited < 0)
            return -1;
        if (limited)
            notes |= DENEB_COMMAND_SHORTENED;
        deneb_manual_position_sent(&p, svc->gcode_queue[i]);
    }
    return notes;
}

static int manual_accept(deneb_print_service_t *svc, uint64_t request, bool material,
                         char *reply, size_t reply_sz)
{
    /* Check the entire expanded batch before publishing an operation or
     * applying any heater targets. Job cleanup uses its own motion policy.
     * A material action has made sure where the head is. */
    for (size_t i = 0; i < svc->gcode_queue_count; ++i) {
        if (!material && !plate_allows_manual_line(svc, svc->gcode_queue[i])) {
            clear_queue(svc);
            deneb_command_reply_error(reply, reply_sz, "build plate not confirmed clear");
            return -1;
        }
    }
    int notes = queue_check_moves(svc);
    if (notes < 0) {
        clear_queue(svc);
        deneb_command_reply_error(reply, reply_sz, "unsupported manual move");
        return -1;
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
    /* A material action heats only after its homing, and its last line can
     * switch off again. */
    if (!material)
        apply_queued_heater_targets(svc);
    svc->gcode_queue_active = 1;
    update_material_phase(svc);
    /* Reply is acceptance, never completion. Publish terminal state only after
     * poll has drained the barrier. No commands execute inside dispatch. */
    int n = snprintf(reply, reply_sz,
                     "{\"status\":\"ok\",\"message\":\"gcode accepted\",\"operation\":\"%" PRIu64 "\"%s%s}",
                     svc->status.manual_id,
                     notes & DENEB_COMMAND_HOMES_FIRST ? ",\"homesFirst\":\"yes\"" : "",
                     notes & DENEB_COMMAND_SHORTENED ? ",\"shortened\":\"yes\"" : "");
    return n >= 0 && (size_t)n < reply_sz ? 0 : -1;
}

static void queue_line(deneb_print_service_t *svc, const char *line)
{
    size_t slot = svc->gcode_queue_count++;
    snprintf(svc->gcode_queue[slot], sizeof(svc->gcode_queue[slot]), "%s", line);
    svc->gcode_queue_wait_bed[slot] = svc->gcode_queue_wait_nozzle[slot] = 0;
}

/* Melted filament must not land on a part or on the plate, so a material
 * action starts in front of it. A plain G28 moves all axes at once. Lower the
 * plate first, so that the head never crosses it close by, as after a leveling
 * step. A person can have worked at a cold nozzle, so heating it starts with
 * the homing again. The caller has checked that the plate is clear. In a pause
 * it is not, and the change has already moved the head without homing. */
static void queue_park(deneb_print_service_t *svc)
{
    if (svc->job_active ||
        (svc->status.head_t_set > 0 && deneb_manual_position_in_front(&svc->manual_position)))
        return;
    queue_line(svc, DENEB_GCODE_ABSOLUTE_MODE);
    queue_line(svc, DENEB_GCODE_HOME_Z);
    queue_line(svc, DENEB_GCODE_HOME_XY);
    queue_line(svc, DENEB_GCODE_FRONT_CENTER);
    queue_line(svc, DENEB_GCODE_WAIT_FOR_MOVES);
    svc->material_park_count = svc->gcode_queue_count;
}

/* The person sees clean filament before the planned end. Drop the rest of the
 * move. What follows a full load then follows here too. */
static int finish_load(deneb_print_service_t *svc)
{
    size_t next = svc->material_move_index + 1;
    if (!svc->gcode_queue_active || !svc->material_loading || svc->gcode_queue_index != next ||
        !svc->material_drain_ms || svc->status.fault)
        return -1;
    snprintf(svc->gcode_queue[next], sizeof(svc->gcode_queue[next]), "%s",
             DENEB_GCODE_STOP_MATERIAL);
    svc->material_drain_ms = 0;
    update_material_phase(svc);
    return 0;
}

int deneb_gcode_control_material(deneb_print_service_t *svc, const deneb_command_t *cmd,
                                 uint64_t request, char *reply, size_t reply_sz)
{
    char action[8], expected[128];
    int target, previous;
    if (sscanf(cmd->payload, "{\"macro\":\"" DENEB_MATERIAL_MACRO "\","
               "\"action\":\"%7[a-z]\",\"target\":%3d,\"previous\":%3d}",
               action, &target, &previous) != 3 ||
        deneb_material_payload(expected, sizeof(expected), action, target, previous, request) ||
        strcmp(expected, cmd->payload) || !svc->serial_ready ||
        svc->status.head_t_set != previous || svc->heater_wait.active)
        goto refused;
    if (!strcmp(action, "finish")) {
        if (finish_load(svc))
            goto refused;
        return deneb_command_reply_ok(reply, reply_sz, "material load ending");
    }
    bool paused = svc->status.state == DENEB_PRINT_STATE_PAUSED;
    if (paused ? change_admit(svc, action, target, reply, reply_sz) :
                 manual_admit(svc, reply, reply_sz))
        return -1;
    if (target && !paused && plate_occupied(svc)) {
        deneb_command_reply_error(reply, reply_sz, "build plate not confirmed clear");
        return -1;
    }
    if (!strcmp(action, "set")) {
        char line[32];
        if ((!paused && svc->status.state != DENEB_PRINT_STATE_MANUAL_HEATING &&
             svc->status.state != DENEB_PRINT_STATE_IDLE &&
             svc->status.state != DENEB_PRINT_STATE_COMPLETE) ||
            (target && !paused && svc->status.bed_t_set != 0) ||
            deneb_gcode_format_nozzle_target(target, line, sizeof(line)))
            goto refused;
        if (target) {
            queue_park(svc);
            queue_line(svc, line);
            if (manual_accept(svc, request, true, reply, reply_sz))
                return -1;
            if (paused) {
                deneb_pause_change_start(svc);
                update_material_phase(svc);
            }
            return 0;
        }
        if (paused) {
            if (changing_material(svc))
                deneb_gcode_control_end_change(svc, DENEB_MANUAL_NONE, false);
            return deneb_command_reply_ok(reply, reply_sz, "material target accepted");
        }
        /* Nothing to wait for: switch off at once, wherever the head is. */
        if (deneb_motion_sender_send_gcode(&svc->flow, &svc->serial, svc->serial_ready, line))
            goto refused;
        deneb_gcode_note_sent(&svc->status, line);
        heat_used(svc);
        deneb_gcode_control_refresh_manual_status(svc);
        return deneb_command_reply_ok(reply, reply_sz, "material target accepted");
    }
    deneb_gcode_material_move_sequence_t seq = {0};
    if (target != previous || !material_ready(svc, target))
        goto refused;
    /* Settings that hang must not hold up the status and the heater checks. */
    deneb_print_profile_materials_t settings;
    int unread = deneb_settings_read_materials(&settings);
    float nozzle = deneb_print_profile_nozzle_size_ratio(settings.nozzle);
    bool step = !strcmp(action, "feed") || !strcmp(action, "retract");
    /* A print starts without a question if its material counts as loaded. End
     * that before the filament changes, whoever asks for it. */
    if (!step && (unread || settings.confirmed[0])) {
        deneb_command_reply_error(reply, reply_sz, "material change not recorded in the settings");
        return -1;
    }
    if (step) {
        if (deneb_gcode_format_extrude(!strcmp(action, "feed") ? 1 : -1,
                                       DENEB_GCODE_MATERIAL_LOAD_FEEDRATE_MM_MIN * nozzle,
                                       seq.move, sizeof(seq.move)))
            goto refused;
        seq.lines[0] = DENEB_GCODE_RESET_EXTRUDER;
        seq.lines[1] = seq.move;
    } else if (deneb_gcode_build_material_move_sequence(!strcmp(action, "unload"), nozzle, &seq)) {
        goto refused;
    }
    /* After Web heating or a print the head can stand anywhere. */
    queue_park(svc);
    svc->material_move_target = target;
    svc->material_move_ms = seq.duration_ms;
    svc->material_loading = !strcmp(action, "load");
    /* A print can leave a lower feeder limit or another flow percentage in the
     * controller. Either changes how far and how long these moves run. */
    queue_line(svc, DENEB_GCODE_DEFAULT_EXTRUDER_LIMIT);
    queue_line(svc, DENEB_GCODE_DEFAULT_FLOW);
    queue_line(svc, seq.lines[0]);
    queue_line(svc, seq.lines[1]);
    svc->material_move_index = svc->gcode_queue_count - 1;
    if (svc->material_loading && paused) {
        queue_line(svc, DENEB_GCODE_WAIT_FOR_MOVES); /* or M401 from finish_load() */
    } else if (svc->material_loading) {
        /* Nothing is left to do hot. Pull the filament out of the melt zone,
         * then cool: M104 does not wait for the moves before it. */
        queue_line(svc, DENEB_GCODE_WAIT_FOR_MOVES);
        queue_line(svc, DENEB_GCODE_RESET_EXTRUDER);
        queue_line(svc, DENEB_GCODE_MATERIAL_LOADED_RETRACT);
        queue_line(svc, DENEB_GCODE_WAIT_FOR_MOVES);
        queue_line(svc, "M104 S0");
    }
    return manual_accept(svc, request, true, reply, reply_sz);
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

/* The controller knows no comments and would act on the letters in them. */
static void copy_command(char out[DENEB_PRINTSVC_MAX_GCODE_LINE], const char *line)
{
    size_t len = strcspn(line, ";");
    while (len && line[len - 1] == ' ')
        --len;
    memcpy(out, line, len);
    out[len] = '\0';
}

int deneb_gcode_control_run(deneb_print_service_t *svc,
                            const deneb_command_t *cmd,
                            char *reply, size_t reply_sz)
{
    char line[DENEB_PRINTSVC_MAX_GCODE_LINE];
    if (!svc || !cmd || !reply || !reply_sz)
        return -1;

    for (size_t i = 0; i < cmd->gcode_count; ++i) {
        if (!manual_line_allowed(cmd->gcode[i])) {
            deneb_command_reply_error(reply, reply_sz, "unsupported manual command");
            return -1;
        }
    }

    /* Allow live print adjustments while keeping the manual queue exclusive. */
    copy_command(line, cmd->gcode_count == 1 ? cmd->gcode[0] : "");
    if (*line && plate_allows_manual_line(svc, line) &&
        !svc->status.fault &&
        svc->status.state != DENEB_PRINT_STATE_ERROR &&
        !svc->gcode_queue_active &&
        !svc->abort_cleanup_pending && !svc->finish_cleanup_pending &&
        !svc->pause_position_probe_pending &&
        !svc->resume_policy_pending) {
        char letter;
        int code;
        if (sscanf(line, " %c%d", &letter, &code) == 2 &&
            toupper((unsigned char)letter) == 'M' &&
            (code == 104 || code == 140 || code == 106 || code == 107 || code == 142)) {
            int is_bed;
            float target;
            if ((code == 104 || code == 140) && svc->status.state == DENEB_PRINT_STATE_PAUSED) {
                deneb_command_reply_error(reply, reply_sz, "heater targets locked during pause");
                return -1;
            }
            if (parse_heater_target(line, &is_bed, &target) &&
                heater_held_by_wait(svc, is_bed)) {
                deneb_command_reply_error(reply, reply_sz, "heater held by print heat wait");
                return -1;
            }
            int rc = deneb_motion_sender_send_gcode(&svc->flow, &svc->serial,
                                                     svc->serial_ready, line);
            if (rc != 0) {
                deneb_command_reply_error(reply, reply_sz, "adjustment not accepted");
                return -1;
            }
            deneb_gcode_note_sent(&svc->status, line);
            if (needs_heat(line))
                heat_used(svc);
            deneb_gcode_control_refresh_manual_status(svc);
            deneb_command_reply_ok(reply, reply_sz, "gcode accepted");
            return 0;
        }
    }

    if (manual_admit(svc, reply, reply_sz) != 0)
        return -1;
    for (size_t i = 0; i < cmd->gcode_count; ++i) {
        deneb_gcode_rewrite_t rewrite;
        copy_command(line, cmd->gcode[i]);
        if (!*line)
            continue;
        if (deneb_gcode_rewrite_line(line, &rewrite) < 0 ||
            enqueue_rewrite(svc, &rewrite) != 0) {
            clear_queue(svc);
            deneb_command_reply_error(reply, reply_sz, "gcode failed");
            return -1;
        }
    }
    return manual_accept(svc, 0, false, reply, reply_sz);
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
        /* As for a single command: only a material action moves filament,
         * because only it checks the temperature and parks the head first.
         * The reset of the coordinate moves nothing. */
        if (index >= DENEB_PRINTSVC_GCODE_QUEUE_COMMANDS - 1 ||
            (deneb_gcode_opcode(line).letter == 'G' && strchr(line, 'E') &&
             strcmp(line, DENEB_GCODE_RESET_EXTRUDER))) {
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
        deneb_command_reply_error(reply, reply_sz, "macro failed, refused or too large");
        return -1;
    }
    return manual_accept(svc, request, false, reply, reply_sz);
}
