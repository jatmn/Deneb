/* SPDX-License-Identifier: MPL-2.0 */
#include "job_control.h"

#include "command_reply.h"
#include "error_map.h"
#include "gcode_control.h"
#include "job_lifecycle.h"
#include "motion_policy.h"
#include "motion_send_error.h"
#include "motion_sender.h"
#include "print_job_file.h"
#include "print_job_review.h"
#include "print_state_rules.h"
#include "service_context.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int job_control_abortable(const deneb_print_service_t *svc)
{
    if (!svc)
        return 0;
    return svc->job_active ||
           svc->gcode_queue_active ||
           deneb_gcode_control_heater_targets_active(svc) ||
           svc->status.state == DENEB_PRINT_STATE_PREPARING ||
           svc->status.state == DENEB_PRINT_STATE_PRINTING ||
           svc->status.state == DENEB_PRINT_STATE_PAUSED ||
           svc->status.state == DENEB_PRINT_STATE_ABORTING;
}

static deneb_error_t check_error(const deneb_gcode_stream_t *stream, int rc)
{
    if (rc == -1)
        return deneb_error_make(DENEB_ERROR_STORAGE, "print job changed or unreadable");
    char detail[96];
    snprintf(detail, sizeof(detail), "unsupported or malformed G-code on line %lu",
             stream->check.number);
    return deneb_error_make(DENEB_ERROR_COMMAND, detail);
}

/* No job commands have been sent. Preserve independently observed targets. */
static void cancel_check(deneb_print_service_t *svc)
{
    float bed = svc->status.bed_t_set, head = svc->status.head_t_set;
    deneb_gcode_stream_close(&svc->job_stream);
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_release(&svc->storage);
#endif
    svc->job_active = svc->job_prepare_stage = svc->abort_requested = 0;
    deneb_heater_wait_init(&svc->heater_wait);
    deneb_job_lifecycle_abort(&svc->status);
    svc->status.bed_t_set = bed;
    svc->status.head_t_set = head;
    deneb_gcode_control_refresh_manual_status(svc);
}

int deneb_job_control_poll_check(deneb_print_service_t *svc)
{
    if (!svc || !svc->job_active || !svc->job_stream.check.pending)
        return -1;
    int rc = deneb_gcode_stream_check(&svc->job_stream);
    if (rc > 0)
        return 0;
    if (rc < 0 || deneb_gcode_control_heater_targets_active(svc)) {
        deneb_error_t error = rc < 0 ? check_error(&svc->job_stream, rc) :
            deneb_error_make(DENEB_ERROR_COMMAND, "heating during print file check");
        cancel_check(svc);
        svc->status.error = error;
        return -1;
    }
    svc->status.bed_t_set = svc->heater_wait.bed_target;
    svc->status.head_t_set = svc->heater_wait.head_target;
    svc->heater_wait.active = svc->heater_wait.wait_bed || svc->heater_wait.wait_head;
    return 0;
}

int deneb_job_control_accept(deneb_print_service_t *svc,
                             const deneb_command_t *cmd,
                             char *reply, size_t reply_sz)
{
    deneb_print_job_file_metadata_t meta;

    if (!svc || !cmd || !reply || reply_sz == 0)
        return -1;

    if (svc->status.fault || svc->status.state == DENEB_PRINT_STATE_ERROR) {
        deneb_command_reply_error(reply, reply_sz, "controller recovery required");
        return -1;
    }

    if (!cmd->file[0]) {
        deneb_command_reply_error(reply, reply_sz, "missing job file");
        return -1;
    }

    if (svc->job_active || svc->finish_cleanup_pending ||
        svc->abort_cleanup_pending || svc->gcode_queue_active ||
        svc->pause_position_probe_pending ||
        svc->resume_policy_pending) {
        deneb_command_reply_error(reply, reply_sz, "job already active");
        return -1;
    }

    if (svc->status.state == DENEB_PRINT_STATE_MANUAL_HEATING ||
        deneb_gcode_control_heater_targets_active(svc)) {
        deneb_command_reply_error(reply, reply_sz, "stop manual heating before starting a job");
        return -1;
    }

#ifdef DENEB_IMAGE_STORAGE
    if (svc->storage.lock >= 0 || deneb_sd_acquire(&svc->storage) < 0) {
        deneb_command_reply_error(reply, reply_sz, "storage unavailable or maintenance active");
        return -1;
    }
#endif
    if (deneb_gcode_stream_open(&svc->job_stream, cmd->file) != 0) {
#ifdef DENEB_IMAGE_STORAGE
        deneb_sd_release(&svc->storage);
#endif
        svc->status.error = deneb_error_make(DENEB_ERROR_STORAGE,
                                             "failed to open job file");
        deneb_command_reply_error(reply, reply_sz, "failed to open job file");
        return -1;
    }

    deneb_print_job_file_metadata_init(&meta);
    int metadata_result;
    if (cmd->review[0]) {
        char actual[65];
        metadata_result = deneb_print_job_review(svc->job_stream.fd, &meta, actual);
        if (metadata_result < 0 || strcmp(cmd->review, actual) ||
            !deneb_print_job_file_has_extension(cmd->file, ".gcode")) {
            deneb_gcode_stream_close(&svc->job_stream);
#ifdef DENEB_IMAGE_STORAGE
            deneb_sd_release(&svc->storage);
#endif
            deneb_command_reply_error(reply, reply_sz, "reviewed print file changed");
            return -1;
        }
    } else {
        metadata_result = deneb_print_job_file_metadata_load(cmd->file, &meta);
    }
    char bv_error[256] = "";
    if (metadata_result < 0 ||
        deneb_print_job_file_check_build_volume(&meta, bv_error, sizeof(bv_error)) < 0) {
        deneb_gcode_stream_close(&svc->job_stream);
#ifdef DENEB_IMAGE_STORAGE
        deneb_sd_release(&svc->storage);
#endif
        const char *reason = metadata_result < 0 ? "failed to read print job file" : bv_error;
        if (metadata_result < 0)
            svc->status.error = deneb_error_make(DENEB_ERROR_STORAGE, reason);
        deneb_command_reply_error(reply, reply_sz, reason);
        return -1;
    }

    int check = deneb_gcode_stream_check(&svc->job_stream);
    if (check < 0) {
        svc->status.error = check_error(&svc->job_stream, check);
        deneb_gcode_stream_close(&svc->job_stream);
#ifdef DENEB_IMAGE_STORAGE
        deneb_sd_release(&svc->storage);
#endif
        deneb_command_reply_error(reply, reply_sz, svc->status.error.detail);
        return -1;
    }

    svc->abort_requested = 0;
    svc->abort_cleanup_pending = 0;
    svc->pause_policy_index = 0;
    svc->pause_position_probe_pending = 0;
    svc->pause_position_probe_sent = 0;
    svc->pause_position_report_start = 0;
    svc->resume_policy_pending = 0;
    svc->resume_policy_index = 0;
    svc->paused_position_valid = 0;
    svc->paused_nozzle_setpoint = 0.0f;
    svc->finish_cleanup_pending = 0;
    svc->finish_cleanup_index = 0;
    svc->finish_drain_ticks = 0;
    svc->finish_position_report_count = 0;
    svc->finish_stable_reports = 0;
    svc->job_prepare_stage = 1;
    svc->job_prepare_index = 0;
    svc->job_startup_index = 0;
    svc->job_active = 1;
    svc->next_level_step = 0;
    svc->job_started_at = 0;
    svc->job_elapsed_seconds = 0;
    svc->job_progress_started = 0;
    svc->job_original_time_total = 0;
    deneb_print_job_file_clear_active_thumbnail();
    deneb_job_lifecycle_start(&svc->status, cmd->file, cmd->source,
                              cmd->uuid, cmd->cloud_job_id,
                              cmd->bed_target, cmd->head_target);
    if (deneb_print_job_file_has_extension(cmd->file, ".ufp"))
        deneb_print_job_file_extract_ufp_thumbnail(cmd->file,
                                                   DENEB_ACTIVE_THUMB_PATH);
    if (metadata_result == 0 && meta.print_time_seconds > 0) {
        svc->status.time_total = meta.print_time_seconds;
        svc->status.time_left = meta.print_time_seconds;
        svc->job_original_time_total = meta.print_time_seconds;
    }

    deneb_heater_wait_start(&svc->heater_wait, svc->status.bed_t_set,
                            svc->status.head_t_set, 1.0f);
    if (check) {
        /* Large files reserve the job while the service checks the tail.
         * Do not report or act on the requested targets until it passes. */
        svc->heater_wait.active = 0;
        svc->status.bed_t_set = svc->status.head_t_set = 0;
    }

    deneb_command_reply_ok(reply, reply_sz, check ? "checking job file" : "job accepted");
    return 0;
}

int deneb_job_control_abort(deneb_print_service_t *svc,
                            char *reply, size_t reply_sz)
{
    deneb_motion_policy_t abort_policy;

    if (!svc || !reply || reply_sz == 0)
        return -1;

    if (svc->status.fault || svc->status.state == DENEB_PRINT_STATE_ERROR) {
        deneb_print_service_stop_faulted_work(svc);
        deneb_command_reply_ok(reply, reply_sz, "host work stopped; controller recovery required");
        return 0;
    }
    if (svc->abort_cleanup_pending) {
        deneb_command_reply_ok(reply, reply_sz, "abort already accepted");
        return 0;
    }
    if (!job_control_abortable(svc)) {
        svc->abort_requested = 0;
        deneb_command_reply_error(reply, reply_sz, "no active print to abort");
        return -1;
    }
    if (svc->job_stream.check.pending && !deneb_gcode_control_heater_targets_active(svc)) {
        cancel_check(svc);
        deneb_command_reply_ok(reply, reply_sz, "abort accepted");
        return 0;
    }

    if (!svc->job_active && !svc->serial_ready) {
        deneb_job_lifecycle_error(&svc->status, deneb_error_make(
            DENEB_ERROR_SERIAL, "manual abort cleanup unavailable"));
        deneb_print_service_stop_faulted_work(svc);
        deneb_command_reply_error(reply, reply_sz, "manual abort cleanup unavailable");
        return -1;
    }

    if (svc->job_active) {
        deneb_motion_policy_abort(&abort_policy);
    } else {
        /* Manual cancellation restores modes without releasing the steppers. */
        static const char *commands[] = {
            "M401", "G90", "M82", "G92 E0", "M104 S0", "M140 S0", "M400"
        };
        memset(&abort_policy, 0, sizeof(abort_policy));
        for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i)
            snprintf(abort_policy.commands[abort_policy.count++],
                     DENEB_PRINTSVC_MAX_GCODE_LINE, "%s", commands[i]);
    }
    if (svc->gcode_queue_active && svc->status.manual_state == DENEB_MANUAL_RUNNING)
        svc->status.manual_state = DENEB_MANUAL_CANCELLING;
    /* Retain outstanding sequence numbers until ACK, but never replay a
     * move or a heater request after Stop has taken ownership. */
    deneb_flow_cancel_inflight(&svc->flow);
    long long now = deneb_service_context_monotonic_ms();
    svc->abort_cleanup_deadline_ms = now < 0 ? 0 : now + 60000;
    if (svc->pause_position_probe_pending &&
        svc->pause_probe_deadline_ms < svc->abort_cleanup_deadline_ms)
        svc->abort_cleanup_deadline_ms = svc->pause_probe_deadline_ms;
    if (svc->job_active) {
        deneb_gcode_stream_close(&svc->job_stream);
        svc->job_active = 0;
    }
    svc->job_started_at = 0;
    svc->job_elapsed_seconds = 0;
    svc->job_progress_started = 0;
    svc->job_original_time_total = 0;
    svc->job_prepare_stage = 0;
    svc->job_prepare_index = 0;
    svc->job_startup_index = 0;
    svc->abort_requested = 0;
    svc->finish_cleanup_pending = 0;
    svc->finish_cleanup_index = 0;
    svc->pause_policy_index = 0;
    svc->pause_position_probe_pending = 0;
    svc->pause_position_probe_sent = 0;
    svc->pause_position_report_start = 0;
    svc->resume_policy_pending = 0;
    svc->resume_policy_index = 0;
    svc->paused_position_valid = 0;
    svc->paused_nozzle_setpoint = 0.0f;
    svc->gcode_queue_count = 0;
    svc->gcode_queue_index = 0;
    svc->gcode_queue_active = 0;
    svc->finish_drain_ticks = 0;
    svc->finish_position_report_count = 0;
    svc->finish_stable_reports = 0;
    svc->abort_cleanup_policy = abort_policy;
    svc->abort_cleanup_index = 0;
    svc->abort_cleanup_pending = 1;
    svc->heater_wait.active = 0;
    /* Preserve observed heater targets until cleanup has drained. */
    int stopping_heat = svc->status.state == DENEB_PRINT_STATE_MANUAL_HEATING;
    deneb_job_lifecycle_aborting(&svc->status);
    if (stopping_heat)
        snprintf(svc->status.req, sizeof(svc->status.req), "%s",
                 DENEB_PRINT_REQ_MANUAL_STOPPING);
    if (!svc->serial_ready) {
        deneb_flow_clear_inflight(&svc->flow);
        svc->abort_cleanup_pending = 0;
        svc->abort_cleanup_index = 0;
        svc->job_stream.line_number = 0;
        deneb_job_lifecycle_abort(&svc->status);
        svc->job_started_at = 0;
        svc->job_elapsed_seconds = 0;
        svc->job_progress_started = 0;
        svc->job_original_time_total = 0;
    }
    deneb_command_reply_ok(reply, reply_sz, "abort accepted");
    return 0;
}

int deneb_job_control_cancel_manual(deneb_print_service_t *svc, uint64_t operation,
                                    char *reply, size_t reply_sz)
{
    /* A leveling stop can race its final drain or arrive while the user
     * adjusts the plate. Invalidate only that continuation. Never issue
     * motion or stop unrelated work after the move has completed. */
    if (operation && operation == svc->status.manual_id && svc->next_level_step &&
        svc->status.manual_state == DENEB_MANUAL_COMPLETE) {
        svc->next_level_step = 0;
        svc->status.manual_state = DENEB_MANUAL_CANCELLED;
        return deneb_command_reply_ok(reply, reply_sz, "leveling cancelled");
    }
    if (!operation || operation != svc->status.manual_id || svc->job_active ||
        !((svc->gcode_queue_active && svc->status.manual_state == DENEB_MANUAL_RUNNING) ||
          (svc->abort_cleanup_pending && svc->status.manual_state == DENEB_MANUAL_CANCELLING))) {
        deneb_command_reply_error(reply, reply_sz, "manual operation is not active");
        return -1;
    }
    return deneb_job_control_abort(svc, reply, reply_sz);
}

static int fail_abort_cleanup(deneb_print_service_t *svc, deneb_error_code_t code,
                               const char *message)
{
    svc->abort_cleanup_index = 0;
    deneb_job_lifecycle_error(&svc->status,
                              deneb_error_make(code, message));
    deneb_print_service_stop_faulted_work(svc);
    return -1;
}

int deneb_job_control_poll_abort_cleanup(deneb_print_service_t *svc)
{
    if (!svc || !svc->abort_cleanup_pending)
        return 0;
    if (!svc->serial_ready)
        return fail_abort_cleanup(svc, DENEB_ERROR_SERIAL, "abort cleanup failed");
    if (svc->status.manual_state == DENEB_MANUAL_CANCELLING &&
        deneb_gcode_control_manual_expired(svc))
        return fail_abort_cleanup(svc, DENEB_ERROR_SERIAL, "manual abort cleanup timed out");

    long long now = deneb_service_context_monotonic_ms();
    if (now < 0 || now >= svc->abort_cleanup_deadline_ms)
        return fail_abort_cleanup(svc, DENEB_ERROR_SERIAL, "abort cleanup timed out");

    while (svc->abort_cleanup_index < svc->abort_cleanup_policy.count) {
        int send_rc;
        /* Drain the previous slot before submitting the next cleanup
         * command. A later ACK must not stand in for the quick-stop. */
        if (deneb_flow_inflight(&svc->flow) != 0 || !deneb_flow_can_send(&svc->flow))
            return 0;
        send_rc = deneb_motion_sender_send_gcode(
            &svc->flow, &svc->serial, svc->serial_ready,
            svc->abort_cleanup_policy.commands[svc->abort_cleanup_index]);
        if (send_rc != 0) {
            if (send_rc == DENEB_MOTION_SEND_FLOW_FULL)
                return 0;
            return fail_abort_cleanup(svc, deneb_motion_send_error_code(send_rc),
                                      "abort cleanup failed");
        }
        svc->abort_cleanup_index++;
    }

    if (deneb_flow_inflight(&svc->flow) != 0)
        return 0;

    svc->abort_cleanup_pending = 0;
    svc->abort_cleanup_deadline_ms = 0;
    svc->abort_cleanup_index = 0;
    svc->abort_requested = 0;
    svc->heater_wait.active = 0;
    deneb_flow_clear_inflight(&svc->flow);
    svc->job_stream.line_number = 0;
    deneb_job_lifecycle_abort(&svc->status);
    if (svc->status.manual_state == DENEB_MANUAL_CANCELLING)
        svc->status.manual_state = DENEB_MANUAL_CANCELLED;
    svc->job_started_at = 0;
    svc->job_elapsed_seconds = 0;
    svc->job_progress_started = 0;
    svc->job_original_time_total = 0;
    return 1;
}

int deneb_job_control_poll_finish_cleanup(deneb_print_service_t *svc)
{
    if (!svc || !svc->finish_cleanup_pending)
        return 0;

    while (svc->finish_cleanup_index < svc->finish_cleanup_policy.count) {
        int send_rc;
        if (deneb_flow_has_pending_barrier(&svc->flow) ||
            !deneb_flow_can_send(&svc->flow) ||
            deneb_flow_inflight(&svc->flow) >= DENEB_PRINTSVC_STREAM_WINDOW)
            return 0;
        send_rc = deneb_motion_sender_send_gcode(
            &svc->flow, &svc->serial, svc->serial_ready,
            svc->finish_cleanup_policy.commands[svc->finish_cleanup_index]);
        if (send_rc != 0) {
            if (send_rc == DENEB_MOTION_SEND_FLOW_FULL)
                return 0;
            svc->finish_cleanup_pending = 0;
            svc->finish_cleanup_index = 0;
            svc->finish_drain_ticks = 0;
            svc->heater_wait.active = 0;
            deneb_job_lifecycle_error(
                &svc->status,
                deneb_error_make(deneb_motion_send_error_code(send_rc),
                                 "finish cleanup failed"));
            return -1;
        }
        svc->finish_cleanup_index++;
    }

    if (deneb_flow_inflight(&svc->flow) != 0)
        return 0;

    if (!svc->serial_ready) {
        svc->finish_cleanup_pending = 0;
        svc->finish_cleanup_index = 0;
        svc->finish_drain_ticks = 0;
        svc->finish_stable_reports = 0;
        svc->status.finish_drain_ticks = 0;
        svc->status.finish_stable_reports = 0;
        svc->abort_requested = 0;
        svc->heater_wait.active = 0;
        deneb_flow_clear_inflight(&svc->flow);
        svc->job_stream.line_number = 0;
        deneb_job_lifecycle_complete(&svc->status);
        svc->status.time_left = 0;
        svc->job_active = 0;
        svc->job_started_at = 0;
        svc->job_elapsed_seconds = 0;
        svc->job_progress_started = 0;
        svc->job_original_time_total = 0;
        return 1;
    }

    svc->finish_cleanup_pending = 0;
    svc->finish_cleanup_index = 0;
    svc->finish_drain_ticks = 0;
    svc->finish_stable_reports = 0;
    svc->status.finish_drain_ticks = 0;
    svc->status.finish_stable_reports = 0;
    svc->abort_requested = 0;
    svc->heater_wait.active = 0;
    deneb_flow_clear_inflight(&svc->flow);
    svc->job_stream.line_number = 0;
    deneb_job_lifecycle_complete(&svc->status);
    svc->status.time_left = 0;
    svc->job_active = 0;
    svc->job_started_at = 0;
    svc->job_elapsed_seconds = 0;
    svc->job_progress_started = 0;
    svc->job_original_time_total = 0;
    return 1;
}
