/* SPDX-License-Identifier: MPL-2.0 */
#include "status_state.h"

#include <stdio.h>
#include <string.h>

static void copy_text(char *dst, size_t dst_sz, const char *src)
{
    if (!dst || dst_sz == 0)
        return;

    snprintf(dst, dst_sz, "%s", src ? src : "");
}

void deneb_status_state_init(deneb_backend_status_state_t *state)
{
    if (state) {
        memset(state, 0, sizeof(*state));
        state->frame_light_pct = -1;
    }
}

/* A manual action moves the printer or is being stopped, or the print service
 * has just started and still ends the moves of the last one. */
static int manual_action_runs(const deneb_backend_status_state_t *state)
{
    return state->manual_state == DENEB_MANUAL_RUNNING ||
           state->manual_state == DENEB_MANUAL_CANCELLING ||
           deneb_print_req_is_manual_stopping(state->current_req) ||
           deneb_print_req_is_starting(state->current_req);
}

int deneb_status_state_manual_busy(const deneb_backend_status_state_t *state)
{
    return !state || manual_action_runs(state) ||
           deneb_print_req_is_manual_heating(state->current_req);
}

/* Unlike motion, a new target may follow another one: heating by hand
 * keeps the printer busy until its targets are changed back to 0. */
int deneb_status_state_heater_allowed(const deneb_backend_status_state_t *state)
{
    return state && !manual_action_runs(state) &&
           deneb_print_manual_action_allowed(state->connected, state->has_error,
                                             state->is_paused, state->is_printing);
}

const char *deneb_status_state_stop_reason(const deneb_backend_status_state_t *state)
{
    static const char *const reasons[] = {
        DENEB_PRINT_BED_TIMEOUT, DENEB_PRINT_NOZZLE_TIMEOUT, DENEB_PRINT_JOB_UNREADABLE
    };
    if (!state || !state->has_error)
        return NULL;
    for (size_t i = 0; i < sizeof(reasons) / sizeof(reasons[0]); ++i)
        if (!strcmp(state->error_key, reasons[i]))
            return reasons[i];
    return NULL;
}

int deneb_status_state_print_start_allowed(const deneb_backend_status_state_t *state)
{
    if (!state || state->plate_id || deneb_status_state_manual_busy(state))
        return 0;

    /* Keep the diagnostic visible. Only a preflight refusal, by the policy or
     * for storage, or a job that the service stopped permits another start,
     * never a manual action or an active job. */
    bool preflight = (!strcmp(state->error_key, "command_fault") &&
                      !strcmp(state->error_category, "command")) ||
                     (!strcmp(state->error_key, "storage_fault") &&
                      !strcmp(state->error_category, "storage"));
    bool retry = ((state->policy_refused && preflight) || deneb_status_state_stop_reason(state)) &&
                 state->has_native_active && !state->native_active &&
                 state->has_native_stop_allowed && !state->native_stop_allowed &&
                 state->manual_state != DENEB_MANUAL_ERROR &&
                 !state->bed_temp_set && !state->nozzle_temp_set;
    return deneb_print_start_allowed(state->connected, state->has_error && !retry,
                                     state->is_paused, state->is_printing);
}

void deneb_status_transition_init(deneb_status_transition_t *transition)
{
    if (!transition)
        return;

    memset(transition, 0, sizeof(*transition));
    transition->completion_label = "";
}

deneb_status_filename_context_t deneb_status_state_filename_context(
    const deneb_backend_status_state_t *state)
{
    deneb_status_filename_context_t ctx = deneb_status_filename_context_from_fields(
        state ? state->current_req : NULL,
        state ? state->filename : NULL,
        state ? state->uuid : NULL,
        state ? state->time_total : 0,
        state ? state->time_left : 0,
        state ? state->bed_temp_set : 0.0f,
        state ? state->nozzle_temp_set : 0.0f,
        state ? state->is_printing : 0,
        state ? state->is_paused : 0);
    ctx.native_active = state && state->has_native_active && state->native_active;
    return ctx;
}

int deneb_status_state_has_print_name(
    const deneb_backend_status_state_t *state,
    const char *display_name)
{
    deneb_status_filename_context_t ctx = deneb_status_state_filename_context(state);
    return deneb_status_filename_is_print(&ctx, display_name) ||
           deneb_status_filename_is_print(&ctx, ctx.filename);
}

int deneb_status_state_has_print_context(
    const deneb_backend_status_state_t *state)
{
    if (!state)
        return 0;

    return deneb_print_fields_have_active_context(
        state->current_req, state->filename, state->time_total,
        state->time_left, state->bed_temp_set, state->nozzle_temp_set,
        state->is_printing, state->is_paused,
        deneb_status_state_has_print_name(state, NULL));
}

int deneb_status_state_has_abort_context(
    const deneb_backend_status_state_t *state,
    int stop_inflight)
{
    return (state && deneb_print_req_is_abort(state->current_req)) ||
           stop_inflight;
}

deneb_print_context_flags_t deneb_status_state_context_flags(
    const deneb_backend_status_state_t *state,
    int has_print_name)
{
    deneb_print_context_flags_t flags;

    deneb_print_context_flags_from_fields(
        &flags, state ? state->current_req : NULL,
        state && has_print_name ? state->filename : NULL,
        state ? state->time_total : 0,
        state ? state->time_left : 0,
        state ? state->bed_temp_set : 0.0f,
        state ? state->nozzle_temp_set : 0.0f,
        state ? state->is_printing : 0,
        state ? state->is_paused : 0,
        has_print_name);
    return flags;
}

int deneb_status_state_transition_from_pair(
    deneb_status_transition_t *transition,
    const deneb_backend_status_state_t *prev,
    const deneb_backend_status_state_t *curr)
{
    if (!transition || !prev || !curr)
        return -1;

    deneb_status_transition_init(transition);
    transition->req_changed =
        strcmp(prev->current_req, curr->current_req) != 0;
    transition->print_resumed = prev->is_paused && !curr->is_paused &&
                                (deneb_print_req_is_print(curr->current_req) ||
                                 deneb_print_req_is_lifecycle(curr->current_req));
    transition->print_paused = !prev->is_paused && curr->is_paused;
    transition->print_ended = prev->is_printing && !curr->is_printing;
    transition->print_started = !prev->is_printing && curr->is_printing;
    if (transition->print_ended) {
        /* The service releases a stopped job to Idle and a finished one
         * to Complete. Trust Idle over an expired estimate only when the
         * removal record identifies this print. */
        if (!curr->has_error && curr->plate_id && deneb_print_is_job_uuid(prev->uuid) &&
            !strcmp(curr->plate_job_uuid, prev->uuid) &&
            !strcmp(curr->current_req, DENEB_PRINT_REQ_IDLE))
            transition->completion_label = "stopped";
        else if (deneb_status_state_stop_reason(curr))
            transition->completion_label = deneb_status_state_stop_reason(curr);
        else
            transition->completion_label =
                deneb_print_completion_state_label_with_req(
                    curr->has_error, prev->time_total, prev->time_left,
                    curr->current_req);
    }

    return 0;
}

int deneb_status_state_preheat_events(
    const deneb_backend_status_state_t *state,
    deneb_print_preheat_tracker_t *tracker)
{
    if (!state || !tracker)
        return 0;

    return deneb_print_preheat_tracker_update(
        tracker, state->bed_temp_cur, state->bed_temp_set,
        state->nozzle_temp_cur, state->nozzle_temp_set);
}

int deneb_status_state_apply_json_span(deneb_backend_status_state_t *state,
                                       const deneb_backend_status_state_t *prev,
                                       const char *json, size_t json_len,
                                       char *retained_filename,
                                       size_t retained_filename_sz,
                                       deneb_print_stop_guard_t *stop_guard,
                                       uint32_t now_ms)
{
    deneb_status_payload_t payload;
    deneb_backend_status_state_t empty_prev;
    deneb_status_filename_context_t curr_ctx;
    deneb_status_filename_context_t prev_ctx;

    if (!state || !json)
        return -1;

    if (deneb_status_payload_parse_span(json, json_len, &payload) != 0)
        return -1;

    if (!prev) {
        deneb_status_state_init(&empty_prev);
        prev = &empty_prev;
    }

    state->nozzle_temp_cur = payload.nozzle_temp_cur;
    state->nozzle_temp_set = payload.nozzle_temp_set;
    state->bed_temp_cur = payload.bed_temp_cur;
    state->bed_temp_set = payload.bed_temp_set;
    /* The monitor keeps publishing while it reconnects. Neither sensor
     * is available until it clears the controller link error. */
    bool unavailable = !strcmp(payload.error_key, "controller_unavailable");
    state->nozzle_temp_missing = unavailable || payload.nozzle_temp_missing;
    state->bed_temp_missing = unavailable || payload.bed_temp_missing;
    state->material_sample_ms = payload.material_sample_ms;
    state->topcap_temp_cur = payload.topcap_temp_cur;
    state->topcap_present = payload.topcap_present != 0;
    state->frame_light_pct = payload.frame_light_pct;
    state->pos_x = payload.pos_x;
    state->pos_y = payload.pos_y;
    state->pos_z = payload.pos_z;
    state->pos_e = payload.pos_e;
    state->time_total = payload.time_total;
    state->time_left = payload.time_left;
    state->progress = payload.progress;
    copy_text(state->source, sizeof(state->source), payload.source);
    copy_text(state->uuid, sizeof(state->uuid), payload.uuid);
    state->job_run = payload.job_run;
    copy_text(state->plate_job_uuid, sizeof(state->plate_job_uuid),
              payload.plate_job_uuid);
    copy_text(state->cloud_job_id, sizeof(state->cloud_job_id),
              payload.cloud_job_id);
    copy_text(state->current_req, sizeof(state->current_req), payload.req);
    copy_text(state->firmware, sizeof(state->firmware), payload.firmware);
    copy_text(state->machine_type, sizeof(state->machine_type),
              payload.machine_type);
    copy_text(state->error_key, sizeof(state->error_key), payload.error_key);
    copy_text(state->error_category, sizeof(state->error_category),
              payload.error_category);
    copy_text(state->error_detail, sizeof(state->error_detail),
              payload.error_detail);
    state->file_refusal_id = payload.file_refusal_id;
    copy_text(state->job_warning, sizeof(state->job_warning), payload.job_warning);
    copy_text(state->job_material, sizeof(state->job_material), payload.job_material);
    copy_text(state->flow_last_response, sizeof(state->flow_last_response),
              payload.flow_last_response);
    state->pcb_id = payload.pcb_id;
    state->pcb_id_valid = payload.pcb_id_valid != 0;
    state->plate_id = payload.plate_id;
    state->heat_off_id = payload.heat_off_id;
    state->manual_id = payload.manual_id;
    state->manual_state = payload.manual_state;
    state->material_phase = payload.manual_state == DENEB_MANUAL_RUNNING ?
                            payload.material_phase : DENEB_MATERIAL_PHASE_NONE;
    state->flow_inflight = payload.flow_inflight;
    state->flow_sent = payload.flow_sent;
    state->flow_ack = payload.flow_ack;
    state->flow_resend = payload.flow_resend;
    state->flow_reject = payload.flow_reject;
    state->job_line_number = payload.job_line_number;
    state->is_printing = payload.is_printing != 0;
    state->is_paused = payload.is_paused != 0;
    state->resume_needs_stop = state->is_paused && payload.resume_needs_stop;
    state->change_target = state->is_paused ? payload.change_target : 0;
    state->needs_load = state->is_paused && payload.needs_load;
    state->pause_unavailable = state->is_printing && payload.pause_unavailable;
    state->native_active = payload.native_active != 0;
    state->native_stop_allowed = payload.native_stop_allowed != 0;
    state->has_native_active = payload.has_native_active != 0;
    state->has_native_stop_allowed = payload.has_native_stop_allowed != 0;
    state->print_interrupted = payload.print_interrupted != 0;
    state->print_interrupted_known = payload.print_interrupted_known != 0;
    state->notice_sample_ms = payload.notice_sample_ms;

    curr_ctx = deneb_status_state_filename_context(state);
    prev_ctx = deneb_status_state_filename_context(prev);
    deneb_status_payload_resolve_filename(&payload, &curr_ctx, &prev_ctx,
                                          retained_filename,
                                          retained_filename_sz,
                                          state->filename,
                                          sizeof(state->filename));

    deneb_print_normalize_timing(state->is_printing, state->is_paused,
                                 &state->time_total, &state->time_left,
                                 &state->progress);
    state->has_error = payload.has_error != 0;
    state->policy_refused = payload.policy_refused != 0;

    curr_ctx = deneb_status_state_filename_context(state);
    if (stop_guard &&
        state->time_total <= 0 &&
        state->time_left <= 0 &&
        state->bed_temp_set <= 0.0f &&
        state->nozzle_temp_set <= 0.0f &&
        state->current_req[0] == '\0' &&
        !state->is_printing &&
        !state->is_paused) {
        deneb_print_stop_guard_clear(stop_guard);
    }

    state->connected = true;
    state->last_update_ms = now_ms;

    return 0;
}

int deneb_status_state_apply_json(deneb_backend_status_state_t *state,
                                  const deneb_backend_status_state_t *prev,
                                  const char *json,
                                  char *retained_filename,
                                  size_t retained_filename_sz,
                                  deneb_print_stop_guard_t *stop_guard,
                                  uint32_t now_ms)
{
    return json ? deneb_status_state_apply_json_span(
        state, prev, json, strlen(json), retained_filename,
        retained_filename_sz, stop_guard, now_ms) : -1;
}

int deneb_status_state_expire(deneb_backend_status_state_t *state, uint32_t now_ms)
{
    if (state && state->connected &&
        (uint32_t)(now_ms - state->last_update_ms) >= DENEB_STATUS_STALE_MS) {
        state->connected = false;
        state->file_refusal_id = 0;
        return 1;
    }
    return 0;
}

deneb_manual_state_t deneb_status_state_manual_result(
    const deneb_backend_status_state_t *state, uint64_t operation_id, uint32_t elapsed_ms)
{
    if (!state || operation_id == 0)
        return DENEB_MANUAL_ERROR;
    /* Lost status is not evidence that the operation ended. Keep it pending,
     * and cancellable by its token, until the operation's own bound expires;
     * recovery then reports the service's actual result. */
    if (!state->connected)
        return elapsed_ms >= DENEB_MANUAL_TIMEOUT_MS + 10000U ? DENEB_MANUAL_ERROR :
                                                                DENEB_MANUAL_RUNNING;
    if (state->has_error)
        return DENEB_MANUAL_ERROR;
    if (state->manual_id != operation_id) {
        /* Allow publications already in transit when the ACK arrived, then
         * fail closed on restart, supersession or missing operation status. */
        return elapsed_ms >= DENEB_STATUS_STALE_MS ? DENEB_MANUAL_ERROR : DENEB_MANUAL_RUNNING;
    }
    if (state->manual_state == DENEB_MANUAL_NONE ||
        ((state->manual_state == DENEB_MANUAL_RUNNING ||
          state->manual_state == DENEB_MANUAL_CANCELLING) &&
         elapsed_ms >= DENEB_MANUAL_TIMEOUT_MS + 10000U))
        return DENEB_MANUAL_ERROR;
    return state->manual_state;
}
