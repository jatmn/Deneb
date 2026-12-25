/* SPDX-License-Identifier: MPL-2.0 */
#include "pause_resume_control.h"

#include "command_reply.h"
#include "error_map.h"
#include "gcode_command.h"
#include "job_lifecycle.h"
#include "motion_send_error.h"
#include "motion_sender.h"
#include "pause_resume.h"
#include "print_control.h"
#include "print_state_rules.h"
#include "service_context.h"
#include "settings_store.h"
#include "status_state.h"

#include <math.h>
#include <stdio.h>

#define DENEB_PAUSE_MOVE_TIMEOUT_MS 60000
/* The controller reports two decimals. */
#define DENEB_PAUSE_POSITION_TOLERANCE_MM 0.02f
/* The controller drops the E part of a move below 170 C, but still counts it.
 * Move filament only with a margin, or the way back would not add up. */
#define DENEB_PAUSE_MIN_EXTRUDE_C (DENEB_PRINT_MATERIAL_MIN_MOVE_TEMP_C + 5.0f)

static long long deadline_after_ms(long long interval_ms)
{
    long long now = deneb_service_context_monotonic_ms();
    return now < 0 ? 0 : now + interval_ms;
}

static int deadline_expired(long long deadline_ms)
{
    long long now = deneb_service_context_monotonic_ms();
    return now < 0 || now >= deadline_ms;
}

static void set_phase(deneb_status_t *status, deneb_print_phase_t phase)
{
    status->state = deneb_print_control_state_for_phase(phase);
    snprintf(status->req, sizeof(status->req), "%s",
             deneb_print_control_req_for_phase(phase));
}

static int position_is_valid(const deneb_status_t *status)
{
    return status && status->position_report_count > 0 &&
           isfinite(status->x) && isfinite(status->y) && isfinite(status->z) &&
           isfinite(status->e);
}

static bool position_matches(const deneb_status_t *status,
                             const deneb_position_tracker_t *expected)
{
    const float reported[DENEB_AXES] = {status->x, status->y, status->z, status->e};
    for (int axis = 0; axis < DENEB_AXES; axis++) {
        if (!(fabsf(reported[axis] - expected->position[axis]) <=
              DENEB_PAUSE_POSITION_TOLERANCE_MM))
            return false;
    }
    return true;
}

static int check_held_position(deneb_print_service_t *svc)
{
    if (!svc->paused_position_valid)
        return 0;
    /* Only the filament moves during a material change. */
    if (position_is_valid(&svc->status) &&
        svc->paused_x == svc->status.x && svc->paused_y == svc->status.y &&
        svc->paused_z == svc->status.z &&
        (svc->paused_e == svc->status.e || svc->park.stage == DENEB_PARK_CHANGING))
        return 0;

    svc->paused_position_valid = 0;
    deneb_job_lifecycle_error(&svc->status,
        deneb_error_make(DENEB_ERROR_SERIAL, "position changed while paused"));
    return -1;
}

/* Send pause_policy one drained command at a time, then ask for a position.
 * Each stage has the full time, however long the one before it took. */
static void start_moves(deneb_print_service_t *svc, deneb_park_stage_t stage)
{
    svc->park.stage = stage;
    svc->pause_policy_index = 0;
    svc->pause_position_probe_pending = 1;
    svc->pause_position_probe_sent = 0;
    svc->pause_probe_deadline_ms = deadline_after_ms(DENEB_PAUSE_MOVE_TIMEOUT_MS);
}

static int fail_moves(deneb_print_service_t *svc, deneb_error_code_t code, const char *detail)
{
    svc->pause_position_probe_pending = 0;
    svc->pause_position_probe_sent = 0;
    svc->resume_policy_pending = 0;
    svc->heater_wait.active = 0;
    deneb_job_lifecycle_error(&svc->status, deneb_error_make(code, detail));
    return -1;
}

/* Whether the controller would move filament now */
static bool nozzle_melts(const deneb_print_service_t *svc)
{
    return svc->status.head_t_cur >= DENEB_PAUSE_MIN_EXTRUDE_C &&
           deneb_service_context_monotonic_ms() - svc->status.head_report_ms <
               DENEB_STATUS_STALE_MS;
}

static bool can_park(const deneb_print_service_t *svc)
{
    return svc->serial_ready && !svc->job_prepare_stage && !svc->heater_wait.active &&
           deneb_position_tracker_trusted(&svc->flow.position) &&
           deneb_motion_policy_can_clear(&svc->flow.position);
}

/* The job has drained and the controller reported where it stands. */
static void leave_part(deneb_print_service_t *svc)
{
    const deneb_status_t *s = &svc->status;

    if (!position_matches(s, &svc->flow.position)) {
        deneb_motion_policy_pause(&svc->pause_policy);
        start_moves(svc, DENEB_PARK_NONE);
        return;
    }
    svc->park.saved = svc->flow.position;
    svc->park.retracted = svc->paused_nozzle_setpoint >= DENEB_PAUSE_MIN_EXTRUDE_C &&
        nozzle_melts(svc);
    deneb_motion_policy_park(&svc->pause_policy, &svc->park.saved, svc->park.retracted);
    start_moves(svc, DENEB_PARK_LEAVING);
}

const char *deneb_pause_change_refusal(const deneb_print_service_t *svc, int target)
{
    deneb_park_stage_t stage = svc->park.stage;

    if ((stage != DENEB_PARK_PARKED && stage != DENEB_PARK_CHANGING) ||
        !svc->paused_position_valid ||
        (stage == DENEB_PARK_PARKED && !deneb_position_tracker_trusted(&svc->flow.position)))
        return "print head is not parked";
    if (!deneb_motion_policy_resume_target_valid(svc->paused_nozzle_setpoint))
        return "no valid saved nozzle target. Use Stop.";
    /* The nozzle still holds what the job melted at its own target. */
    if (target && target < svc->paused_nozzle_setpoint)
        return "target below the one of the print";
    return NULL;
}

void deneb_pause_change_start(deneb_print_service_t *svc)
{
    if (svc->park.stage != DENEB_PARK_PARKED)
        return;
    svc->park.changed = true;
    svc->park.change = svc->flow.position;
    svc->park.change_result = DENEB_MANUAL_NONE;
    svc->park.change_heat_off_id = 0;
    svc->paused_position_valid = 0;
    deneb_motion_policy_change(&svc->pause_policy);
    start_moves(svc, DENEB_PARK_OPENING);
}

void deneb_pause_change_end(deneb_print_service_t *svc, deneb_manual_state_t result, bool loaded)
{
    deneb_position_tracker_t *at = &svc->park.change, *now = &svc->flow.position;
    bool moving = svc->material_move_target && !loaded;

    /* The change moved the head only as far as these commands went out. The
     * filament does not count for the print, nor does the height it was fed at. */
    for (int axis = 0; axis < DENEB_AXIS_E; axis++)
        at->position[axis] = at->start[axis] = now->position[axis];
    at->feedrate = now->feedrate;
    if (loaded && (now->unclear || !nozzle_melts(svc))) {
        loaded = false;
        result = DENEB_MANUAL_ERROR;
    }
    if (loaded)
        svc->status.needs_load = false;
    deneb_motion_policy_change_end(&svc->pause_policy, at, moving, loaded);
    /* From here on, only a lost command of the end itself counts. */
    *now = *at;
    svc->park.change_result = result;
    svc->paused_position_valid = 0;
    start_moves(svc, DENEB_PARK_CLOSING);
}

static int finish_resume(deneb_print_service_t *svc)
{
    svc->resume_policy_pending = 0;
    svc->resume_policy_index = 0;
    svc->paused_position_valid = 0;
    svc->park = (deneb_pause_park_t){0};
    svc->heater_wait.active = 0;
    if (!svc->job_prepare_stage)
        deneb_job_lifecycle_streaming(&svc->status);
    return 1;
}

static int poll_pause_position_probe(deneb_print_service_t *svc)
{
    int send_rc;
    bool returning = svc && svc->park.stage == DENEB_PARK_RETURNING;

    if (!svc || !svc->pause_position_probe_pending)
        return 0;

    if (deadline_expired(svc->pause_probe_deadline_ms)) {
        return fail_moves(svc, DENEB_ERROR_SERIAL, returning ?
            "return from pause timed out" : "pause position probe timed out");
    }

    /* Wait for earlier replies, then wait for the controller to finish its
     * planner moves. A transport ACK for a move alone is not a drain. */
    if (deneb_flow_inflight(&svc->flow) != 0)
        return 0;
    if (!svc->pause_position_probe_sent) {
        if (!deneb_flow_can_send(&svc->flow))
            return 0;
        int probe = svc->pause_policy_index == svc->pause_policy.count;
        const char *command = probe ? "M114" :
            svc->pause_policy.commands[svc->pause_policy_index];
        send_rc = deneb_motion_sender_send_gcode(&svc->flow, &svc->serial,
                                                  svc->serial_ready, command);
        if (send_rc != 0) {
            if (send_rc == DENEB_MOTION_SEND_FLOW_FULL)
                return 0;
            return fail_moves(svc, deneb_motion_send_error_code(send_rc), returning ?
                "return from pause failed" : "pause position probe failed");
        }
        if (probe) {
            /* The list before this probe has turned the nozzle off. */
            if (svc->park.stage == DENEB_PARK_NONE || svc->park.stage == DENEB_PARK_LEAVING ||
                svc->park.stage == DENEB_PARK_CLOSING)
                svc->status.head_t_set = 0.0f;
            /* The prior position reply precedes its ACK. Snapshot the report
             * count now that only the Pause probe can supply a position. */
            svc->pause_position_report_start = svc->status.position_report_count;
            svc->pause_position_probe_sent = 1;
        } else {
            svc->pause_policy_index++;
        }
        return 0;
    }

    if (svc->status.position_report_count == svc->pause_position_report_start)
        return 0;
    if (!svc->flow.moves_made) {
        svc->pause_position_probe_sent = 0; /* ask again until the time is up */
        return 0;
    }

    svc->pause_position_probe_pending = 0;
    svc->pause_position_probe_sent = 0;
    svc->pause_position_report_start = 0;
    if (!position_is_valid(&svc->status))
        return fail_moves(svc, DENEB_ERROR_SERIAL, "invalid pause position");
    if (svc->park.stage == DENEB_PARK_CHECKING) {
        leave_part(svc);
        return 0;
    }
    if (returning) {
        if (!position_matches(&svc->status, &svc->park.saved))
            return fail_moves(svc, DENEB_ERROR_SERIAL, "print position not restored");
        return finish_resume(svc);
    }
    if (svc->park.stage == DENEB_PARK_CLOSING) {
        if (svc->flow.position.unclear)
            return fail_moves(svc, DENEB_ERROR_SERIAL, "material change not ended");
        /* Checked right below. M401 had hidden from us that no axis moved. */
        svc->flow.position = svc->park.change;
    }
    if (svc->park.stage != DENEB_PARK_NONE) {
        if (!position_matches(&svc->status, &svc->flow.position))
            return fail_moves(svc, DENEB_ERROR_SERIAL, "park position not reached");
        svc->park.stage = svc->park.stage == DENEB_PARK_OPENING ? DENEB_PARK_CHANGING :
                                                                  DENEB_PARK_PARKED;
    }
    svc->paused_x = svc->status.x;
    svc->paused_y = svc->status.y;
    svc->paused_z = svc->status.z;
    svc->paused_e = svc->status.e;
    svc->paused_r0 = svc->status.r0;
    svc->paused_position_valid = 1;
    /* Pause itself has already turned the nozzle off. Only the saved
     * target can tell the operator that Resume would be refused. */
    svc->status.resume_needs_stop =
        !deneb_motion_policy_resume_target_valid(svc->paused_nozzle_setpoint);
    svc->status.change_target = deneb_pause_change_refusal(svc, 0) ? 0 :
        (int)ceilf(svc->paused_nozzle_setpoint);
    if (svc->park.change_result != DENEB_MANUAL_NONE)
        svc->status.manual_state = svc->park.change_result;
    if (svc->park.change_heat_off_id)
        svc->status.heat_off_id = svc->park.change_heat_off_id;
    svc->park.change_result = DENEB_MANUAL_NONE;
    svc->park.change_heat_off_id = 0;
    return deneb_pause_resume_pause(&svc->status);
}

void deneb_pause_resume_arm_probe(deneb_print_service_t *svc, uint8_t sequence)
{
    svc->resume_probe = (deneb_resume_probe_t){
        .sequence = sequence,
        .pending = true,
        .previous_hot = svc->resume_probe.previous_hot,
        .cold = svc->resume_probe.cold,
    };
}

/* At the last confirmed reading, also if poll_resume has yet to take it. */
static bool resume_nozzle_cold(const deneb_print_service_t *svc)
{
    return svc->resume_probe.confirmed ?
        svc->status.head_t_cur < svc->paused_nozzle_setpoint - 1.0f : svc->resume_probe.cold;
}

/* Whether the reading can be true, and is one for the target of Resume. */
static bool resume_reading_valid(const deneb_print_service_t *svc)
{
    const deneb_status_t *s = &svc->status;
    const deneb_heater_wait_t *saved = &svc->paused_heater_wait;
    if (saved->active && saved->wait_bed && svc->resume_probe.has_bed &&
        (!isfinite(s->bed_t_cur) ||
         s->bed_t_cur > DENEB_GCODE_MAX_BED_TEMP_C + DENEB_GCODE_HEATER_OVERSHOOT_C))
        return false;
    return isfinite(s->head_t_cur) &&
           s->head_t_cur <= DENEB_GCODE_MAX_NOZZLE_TEMP_C + DENEB_GCODE_HEATER_OVERSHOOT_C &&
           isfinite(s->head_report_target) &&
           fabsf(s->head_report_target - svc->paused_nozzle_setpoint) <= 0.5f;
}

static int fail_resume_reading(deneb_print_service_t *svc)
{
    deneb_job_lifecycle_error(&svc->status,
        deneb_error_make(DENEB_ERROR_SERIAL, "resume heat not confirmed"));
    return -1;
}

static int poll_resume(deneb_print_service_t *svc)
{
    if (!svc->resume_policy_pending || deneb_flow_inflight(&svc->flow) != 0)
        return 0;

    if (svc->resume_policy_index < svc->resume_policy.count) {
        if (!deneb_flow_can_send(&svc->flow))
            return 0;
        const char *command = svc->resume_policy.commands[svc->resume_policy_index];
        uint8_t sequence = svc->flow.next_sequence;
        int rc = deneb_motion_sender_send_gcode(&svc->flow, &svc->serial,
                                                svc->serial_ready, command);
        if (rc == DENEB_MOTION_SEND_FLOW_FULL)
            return 0;
        if (rc != 0) {
            svc->resume_policy_pending = 0;
            deneb_job_lifecycle_error(
                &svc->status,
                deneb_error_make(deneb_motion_send_error_code(rc), "resume failed"));
            return -1;
        }
        svc->resume_policy_index++;
        if (svc->resume_policy_index < svc->resume_policy.count) {
            const deneb_heater_wait_t *saved = &svc->paused_heater_wait;
            deneb_heater_wait_start(&svc->heater_wait,
                                    saved->active && saved->wait_bed ? saved->bed_target : 0,
                                    svc->paused_nozzle_setpoint, 1.0f);
            deneb_heater_wait_apply_status(&svc->heater_wait, &svc->status);
        } else {
            deneb_pause_resume_arm_probe(svc, sequence);
        }
        return 0;
    }

    /* Connect has no M109. Consume each matched M105 once, only after
     * all replies drain. The regular status poll supplies later probes. */
    deneb_resume_probe_t *probe = &svc->resume_probe;
    if (!probe->confirmed)
        return 0;
    probe->cold = resume_nozzle_cold(svc);
    probe->confirmed = false;
    const deneb_heater_wait_t *saved = &svc->paused_heater_wait;
    bool need_bed = saved->active && saved->wait_bed;
    if (!resume_reading_valid(svc))
        return fail_resume_reading(svc);
    if (probe->cold || (need_bed && !probe->has_bed) ||
        !deneb_heater_wait_ready(saved, &svc->status)) {
        probe->previous_hot = false;
        return 0;
    }
    /* A single delayed, untagged report just before an ACK cannot prove
     * readiness. Require the next independently numbered poll to agree. */
    /* The initial M105 has no position request. The final periodic poll
     * must confirm both its temperature and its own M114 before streaming. */
    if (!probe->previous_hot || !probe->position_confirmed) {
        probe->previous_hot = true;
        return 0;
    }

    if (svc->park.stage != DENEB_PARK_PARKED)
        return finish_resume(svc);

    /* Hot, and still where Pause left it. Resume stays pending until the
     * head is back, so no job line and no resync can come in between. */
    svc->paused_position_valid = 0;
    svc->heater_wait.active = 0;
    deneb_motion_policy_return(&svc->pause_policy, &svc->park.saved, svc->park.retracted);
    start_moves(svc, DENEB_PARK_RETURNING);
    svc->resume_deadline_ms = svc->pause_probe_deadline_ms;
    return 0;
}

static float active_nozzle_target(const deneb_print_service_t *svc)
{
    return svc->heater_wait.active && svc->heater_wait.wait_head ?
        svc->heater_wait.head_target : svc->status.head_t_set;
}

void deneb_pause_resume_control_note_target(deneb_print_service_t *svc)
{
    if (svc && svc->job_active &&
        deneb_motion_policy_resume_target_valid(active_nozzle_target(svc)))
        svc->job_had_nozzle_target = true;
}

/* A Pause before the first nozzle target of the job could not be resumed: a
 * file can home, or wait for the plate, before it names one. Resume itself
 * also counts as preparing until the print goes on. A print that has turned
 * its own nozzle off can pause, also in a later wait for the plate. */
bool deneb_pause_resume_control_unavailable(const deneb_print_service_t *svc)
{
    if (svc->status.state == DENEB_PRINT_STATE_PREPARING &&
        (!svc->job_active || svc->resume_policy_pending))
        return true;
    return svc->job_active && !svc->job_had_nozzle_target &&
        (svc->status.state == DENEB_PRINT_STATE_PREPARING ||
         svc->status.state == DENEB_PRINT_STATE_PRINTING) &&
        !deneb_motion_policy_resume_target_valid(active_nozzle_target(svc));
}

static int refuse_preparing(char *reply, size_t reply_sz)
{
    deneb_command_reply_json(reply, reply_sz, "preparing", "print is still preparing, no pause yet");
    return -1;
}

int deneb_pause_resume_control_pause(deneb_print_service_t *svc,
                                     char *reply, size_t reply_sz)
{
    if (!svc || !reply || reply_sz == 0)
        return -1;
    if (!svc->job_active || svc->gcode_queue_active || svc->abort_cleanup_pending ||
        svc->finish_cleanup_pending || svc->status.fault) {
        deneb_command_reply_error(reply, reply_sz, "no active print to pause");
        return -1;
    }

    if (svc->resume_policy_pending)
        return refuse_preparing(reply, reply_sz);
    if (svc->pause_position_probe_pending) {
        deneb_command_reply_error(reply, reply_sz,
                                  "pause/resume already pending");
        return -1;
    }

    if (svc->status.state == DENEB_PRINT_STATE_PAUSED) {
        deneb_command_reply_ok(reply, reply_sz, "pause accepted");
        return 0;
    }

    if (svc->status.state != DENEB_PRINT_STATE_PREPARING &&
        svc->status.state != DENEB_PRINT_STATE_PRINTING) {
        deneb_command_reply_error(reply, reply_sz, "no active print to pause");
        return -1;
    }
    if (deneb_pause_resume_control_unavailable(svc))
        return refuse_preparing(reply, reply_sz);

    svc->paused_position_valid = 0;
    /* Capture the active target before the drain. A zero target must not
     * resurrect an earlier job temperature on Resume. */
    svc->paused_nozzle_setpoint = active_nozzle_target(svc);
    set_phase(&svc->status, DENEB_PRINT_PHASE_PAUSING);
    svc->park = (deneb_pause_park_t){0};
    svc->status.needs_load = false;
    bool park = can_park(svc);
    if (park)
        deneb_motion_policy_check(&svc->pause_policy);
    else
        deneb_motion_policy_pause(&svc->pause_policy);
    start_moves(svc, park ? DENEB_PARK_CHECKING : DENEB_PARK_NONE);
    svc->paused_heater_wait = svc->heater_wait;
    svc->heater_wait.active = 0;

    deneb_command_reply_ok(reply, reply_sz, "pause accepted");
    return 0;
}

#define RESUME_LIMIT_MINUTES 10
#define RESUME_TIMEOUT_MS (RESUME_LIMIT_MINUTES * 60000LL)

/* End the job as Stop does, and keep the reason. */
static int stop_late(deneb_print_service_t *svc, deneb_error_t late)
{
    svc->status.error = late;
    svc->abort_requested = 1;
    return -1;
}

/* Resume also ends a plate wait that Pause interrupted. The plate keeps the
 * rest of its own time, and Resume's own limit starts when it is ready. */
static int poll_resume_plate(deneb_print_service_t *svc)
{
    if (!svc->resume_policy_pending)
        return 0;
    if (deneb_heater_wait_bed_ready(&svc->paused_heater_wait, &svc->status)) {
        svc->paused_heater_wait.counted_at_ms = 0; /* not the time at its target */
        return 0;
    }
    deneb_error_t late = deneb_heater_wait_count(&svc->paused_heater_wait, &svc->status,
                                                 deneb_service_context_monotonic_ms());
    if (late.code != DENEB_ERROR_NONE)
        return stop_late(svc, late);
    svc->resume_deadline_ms = deadline_after_ms(RESUME_TIMEOUT_MS);
    return 0;
}

static int refuse_change(char *reply, size_t reply_sz, const char *status, const char *reason)
{
    deneb_command_reply_json(reply, reply_sz, status, reason);
    return -1;
}

int deneb_pause_resume_control_resume(deneb_print_service_t *svc,
                                      char *reply, size_t reply_sz)
{
    if (!svc || !reply || reply_sz == 0)
        return -1;
    if (!svc->job_active || svc->abort_cleanup_pending ||
        svc->finish_cleanup_pending || svc->status.fault) {
        deneb_command_reply_error(reply, reply_sz, "no active print to resume");
        return -1;
    }
    /* Someone can have a hand at the nozzle. */
    if (svc->gcode_queue_active || svc->park.stage == DENEB_PARK_CHANGING ||
        svc->park.stage == DENEB_PARK_CLOSING)
        return refuse_change(reply, reply_sz, "changing", "material change in progress");

    if (svc->pause_position_probe_pending || svc->resume_policy_pending) {
        deneb_command_reply_error(reply, reply_sz,
                                  "pause/resume already pending");
        return -1;
    }

    if (svc->status.state != DENEB_PRINT_STATE_PAUSED) {
        deneb_command_reply_error(reply, reply_sz, "print is not paused");
        return -1;
    }

    if (!svc->paused_position_valid) {
        deneb_command_reply_error(reply, reply_sz, "invalid pause snapshot");
        return -1;
    }
    if (check_held_position(svc) < 0) {
        deneb_command_reply_error(reply, reply_sz, svc->status.error.detail);
        return -1;
    }
    if (svc->status.needs_load)
        return refuse_change(reply, reply_sz, "changing", "no material loaded");
    /* The print would go on with whatever is in the nozzle now. A person has to
     * have said what that is, also after a change by hand alone. */
    if (svc->park.changed) {
        deneb_print_profile_materials_t settings;
        (void)deneb_settings_read_materials(&settings); /* a failure confirms nothing */
        if (!settings.confirmed[0])
            return refuse_change(reply, reply_sz, "material", "loaded material not confirmed");
    }
    if (deneb_motion_policy_resume(&svc->resume_policy, svc->paused_nozzle_setpoint) < 0) {
        deneb_command_reply_error(reply, reply_sz, "no valid saved nozzle target. Use Stop.");
        return -1;
    }
    svc->resume_policy_index = 0;
    svc->resume_policy_pending = 1;
    svc->resume_probe = (deneb_resume_probe_t){0};
    svc->resume_deadline_ms = deadline_after_ms(RESUME_TIMEOUT_MS);
    svc->paused_heater_wait.counted_at_ms = 0; /* not the time in Pause */
    svc->status.head_t_set = svc->paused_nozzle_setpoint;
    if (deneb_pause_resume_resume(&svc->status) < 0) {
        svc->resume_policy_pending = 0;
        svc->heater_wait.active = 0;
        deneb_command_reply_error(reply, reply_sz, "print is not paused");
        return -1;
    }

    deneb_command_reply_ok(reply, reply_sz, "resume accepted");
    return 0;
}

int deneb_pause_resume_control_poll(deneb_print_service_t *svc)
{
    if (!svc)
        return -1;

    if (check_held_position(svc) < 0 || poll_resume_plate(svc) < 0)
        return -1;
    if (svc->resume_policy_pending && deadline_expired(svc->resume_deadline_ms)) {
        if (svc->resume_probe.confirmed && !resume_reading_valid(svc))
            return fail_resume_reading(svc);
        if (resume_nozzle_cold(svc))
            return stop_late(svc, deneb_heater_late_error(
                false, svc->paused_nozzle_setpoint, RESUME_LIMIT_MINUTES));
        svc->resume_policy_pending = 0;
        svc->heater_wait.active = 0;
        deneb_job_lifecycle_error(&svc->status,
            deneb_error_make(DENEB_ERROR_SERIAL, "pause/resume timed out"));
        return -1;
    }
    if (svc->pause_position_probe_pending)
        return poll_pause_position_probe(svc);

    return poll_resume(svc);
}

int deneb_pause_resume_control_busy(const deneb_print_service_t *svc)
{
    return svc && (svc->pause_position_probe_pending || svc->resume_policy_pending);
}
