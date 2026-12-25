/* SPDX-License-Identifier: MPL-2.0 */
#include "command_format.h"
#include "job_check.h"
#include "service_command.h"
#include "service_context.h"
#include "service.h"
#include "gcode_control.h"
#include "job_control.h"
#include "job_lifecycle.h"
#include "motion_sender.h"
#include "pause_resume_control.h"
#include "plate.h"
#include "print_state_rules.h"
#include "printer_status_response.h"
#include "status_state.h"

#include <stdio.h>
#include <time.h>

/* Match the nominal cadence of four IPC waits at 250 ms idle or 10 ms active. */
#define DENEB_PRINTSVC_IDLE_STATUS_PROBE_MS 1000
#define DENEB_PRINTSVC_ACTIVE_STATUS_PROBE_MS 40
#define DENEB_PRINTSVC_FIRMWARE_PROBE_INTERVAL_TICKS 20
#define DENEB_PRINTSVC_FIRMWARE_PROBE_MAX_ATTEMPTS 6

/* By then the last answer to an older command has come. The link needs a few
 * milliseconds. */
#define FAULT_SHUTDOWN_QUIET_MS 500

/* As long as it is not known which number the controller expects, only M401 goes
 * out. Another command could have the right number by chance, and M401 would be
 * skipped. */
static void send_fault_shutdown(deneb_print_service_t *svc)
{
    static const char *const shutdown[] = {"M401", "M104 S0", "M140 S0"};

    svc->fault_request_sent = 0;
    svc->fault_shutdown_whole = !svc->flow.unsynced;
    svc->flow.unsynced = 0;
    for (size_t i = 0; i < (svc->fault_shutdown_whole ? 3 : 1); ++i) {
        if (deneb_motion_sender_send_gcode(&svc->flow, &svc->serial, svc->serial_ready,
                                           shutdown[i]) != 0)
            break;
    }
}

int deneb_print_service_stop_faulted_work(deneb_print_service_t *svc)
{
    if (!svc)
        return 0;
    if (!svc->status.fault && svc->status.state != DENEB_PRINT_STATE_ERROR) {
        /* Suppress repeats only while the same fault is latched. */
        svc->fault_shutdown_started = 0;
        return 0;
    }
    if (!svc->fault_shutdown_started) {
        svc->fault_shutdown_started = 1;
        /* Retire pre-fault movement so it cannot be retransmitted. The shutdown
         * takes the number of a refused packet, or the next one. It is best
         * effort, not proof of cooling. */
        if (svc->flow.handling_resend)
            deneb_flow_resync_to_expected(&svc->flow);
        else
            deneb_flow_clear_inflight(&svc->flow);
        svc->fault_shutdown_confirmed = svc->fault_shutdown_whole = 0;
        svc->fault_shutdown_again = svc->fault_shutdown_silent = 0;
        svc->flow.quiet_since_ms = deneb_service_context_monotonic_ms();
        if (svc->serial_ready)
            send_fault_shutdown(svc);
    }
    deneb_job_check_cancel(svc);
    if (svc->job_stream.fd >= 0)
        deneb_gcode_stream_close(&svc->job_stream);
    svc->startup_status_probe_pending = 0;
    svc->job_active = 0;
    svc->job_prepare_stage = 0;
    svc->gcode_queue_active = 0;
    deneb_gcode_control_position_lost(svc);
    svc->gcode_queue_count = 0;
    svc->gcode_queue_index = 0;
    svc->pause_position_probe_pending = 0;
    svc->resume_policy_pending = 0;
    svc->abort_cleanup_pending = 0;
    svc->abort_cleanup_deadline_ms = 0;
    svc->finish_cleanup_pending = 0;
    svc->heater_wait.active = 0;
    svc->paused_position_valid = 0;
    svc->park = (deneb_pause_park_t){0};
    svc->abort_requested = 0;
    if (svc->status.manual_state == DENEB_MANUAL_RUNNING ||
        svc->status.manual_state == DENEB_MANUAL_CANCELLING)
        svc->status.manual_state = DENEB_MANUAL_ERROR;
    /* Preserve the controller fault and observed targets. Never park/home or
     * claim cooling/recovery merely because host submission has stopped. */
    svc->status.state = DENEB_PRINT_STATE_ERROR;
    return 1;
}

static int status_has_identity(const deneb_print_service_t *svc)
{
    return deneb_printer_status_response_identity_complete(
        svc->status.firmware, svc->status.machine_type, svc->status.pcb_id_valid);
}

int deneb_print_service_has_active_work(const deneb_print_service_t *svc)
{
    return svc &&
           (svc->job_active || svc->gcode_queue_active ||
            svc->abort_cleanup_pending || svc->finish_cleanup_pending ||
            svc->pause_position_probe_pending ||
            svc->resume_policy_pending || svc->heater_wait.active);
}

int deneb_print_service_idle_probe_wait_ms(const deneb_print_service_t *svc,
                                           long long now_ms)
{
    long long elapsed;

    if (!svc || !svc->serial_ready || now_ms < 0)
        return -1;
    if (svc->startup_status_probe_pending || svc->last_status_probe_ms < 0)
        return 0;

    elapsed = now_ms - svc->last_status_probe_ms;
    if (elapsed >= DENEB_PRINTSVC_IDLE_STATUS_PROBE_MS)
        return 0;
    if (elapsed < 0)
        return DENEB_PRINTSVC_IDLE_STATUS_PROBE_MS;
    return (int)(DENEB_PRINTSVC_IDLE_STATUS_PROBE_MS - elapsed);
}

static int status_probe_due(deneb_print_service_t *svc)
{
    long long now = deneb_service_context_monotonic_ms();
    if (now < 0)
        return 0;
    if (svc->last_status_probe_ms < 0)
        svc->last_status_probe_ms = now;

    int interval = deneb_print_service_has_active_work(svc) ?
        DENEB_PRINTSVC_ACTIVE_STATUS_PROBE_MS : DENEB_PRINTSVC_IDLE_STATUS_PROBE_MS;
    if (now - svc->last_status_probe_ms < interval)
        return 0;

    /* Start the next interval here, even if flow delayed this probe. */
    svc->last_status_probe_ms = now;
    return 1;
}

static int send_status_probe(deneb_print_service_t *svc, int include_version)
{
    int rc;

    if (include_version) {
        if (!deneb_flow_can_send(&svc->flow))
            return 0;
        rc = deneb_motion_sender_send_gcode(&svc->flow, &svc->serial,
                                            svc->serial_ready, "M115");
        if (rc == DENEB_MOTION_SEND_FLOW_FULL)
            return 0;
        if (rc != 0)
            return rc;
    }

    if (!deneb_flow_can_send(&svc->flow))
        return 0;
    uint8_t sequence = svc->flow.next_sequence;
    rc = deneb_motion_sender_send_gcode(&svc->flow, &svc->serial,
                                        svc->serial_ready, "M105");
    if (rc == DENEB_MOTION_SEND_FLOW_FULL)
        return 0;
    if (rc != 0)
        return rc;

    if (svc->status.state == DENEB_PRINT_STATE_MANUAL_HEATING ||
        svc->status.state == DENEB_PRINT_STATE_PAUSED || /* a material change */
        svc->status.state == DENEB_PRINT_STATE_IDLE ||
        svc->status.state == DENEB_PRINT_STATE_COMPLETE) {
        svc->status.material_probe_ms = deneb_service_context_monotonic_ms();
        svc->status.material_probe_sequence = sequence;
        svc->status.material_probe_seen = false;
    }
    if (svc->resume_policy_pending && !svc->pause_position_probe_pending &&
        svc->resume_policy_index == svc->resume_policy.count)
        deneb_pause_resume_arm_probe(svc, sequence);

    /* Pause and the way back exclusively own the position report until
     * their probe completes. */
    if (svc->pause_position_probe_pending || !deneb_flow_can_send(&svc->flow))
        return 0;
    uint8_t position = svc->flow.next_sequence;
    rc = deneb_motion_sender_send_gcode(&svc->flow, &svc->serial,
                                        svc->serial_ready, "M114");
    if (rc == 0 && svc->resume_policy_pending && svc->resume_probe.pending) {
        svc->resume_probe.position_sequence = position;
        svc->resume_probe.position_expected = true;
    }
    return rc == DENEB_MOTION_SEND_FLOW_FULL ? 0 : rc;
}

/* During a fault, a reading that the controller has not repeated for five
 * seconds is missing, as if the sensor had never reported. Without a fault,
 * silence can just mean that the controller is busy with a long command. */
static void expire_faulted_readings(deneb_status_t *s)
{
    long long now = deneb_service_context_monotonic_ms();

    if (!s->fault && s->state != DENEB_PRINT_STATE_ERROR)
        return;
    if (now - s->head_report_ms >= DENEB_STATUS_STALE_MS) {
        s->head_report_count = 0;
        s->head_t_cur = s->head_t_set = 0;
    }
    if (now - s->bed_report_ms >= DENEB_STATUS_STALE_MS) {
        s->bed_report_count = 0;
        s->bed_t_cur = s->bed_t_set = 0;
        s->topcap_present = false; /* Connect reports both in one line. */
        s->topcap_t_cur = 0;
    }
}

/* Returns whether a temperature request may go out. Before the controller has
 * switched both heaters off, only a few may: every command it takes restarts its own
 * five-minute silence timeout, the last way to switch off a heater when M104 or M140
 * was lost. It works only while the nozzle or the plate is above 50 degrees.
 *
 * After a lost packet it expects an older number and refuses the shutdown, which then
 * goes out again under that number. An older command can have had it too, and a late
 * answer to that one looks like the answer to the shutdown. So the only proof is a
 * temperature report with both targets at 0, in the answer to a request that went out
 * when no other answer could come any more. */
static int poll_fault_shutdown(deneb_print_service_t *svc)
{
    deneb_flow_control_t *flow = &svc->flow;
    int waiting = deneb_flow_inflight(flow) != 0;
    long long now = deneb_service_context_monotonic_ms();
    long long quiet = now - flow->quiet_since_ms;

    /* Nothing that goes out during a fault needs a place in the planner. */
    flow->controller_free_space_known = 0;
    if (svc->fault_shutdown_confirmed || !svc->serial_ready)
        return svc->fault_shutdown_confirmed;
    if (!waiting && !flow->handling_resend) {
        if (!svc->fault_shutdown_whole) {
            send_fault_shutdown(svc);
            return 0;
        }
        if (!svc->fault_request_sent)
            return quiet >= FAULT_SHUTDOWN_QUIET_MS;
        if (svc->status.material_sample_ms > 0 && svc->status.heat_off_report) {
            svc->fault_shutdown_confirmed = 1;
            return 1;
        }
    }
    if (waiting && !flow->handling_resend) {
        /* Late answers do not make this wait short again. Each copy that is not
         * needed brings one more late refusal. */
        if (quiet < DENEB_FLOW_SILENCE_MS << svc->fault_shutdown_silent ||
            svc->fault_shutdown_silent >= DENEB_FLOW_RESEND_ATTEMPT_LIMIT)
            return 0;
        svc->fault_shutdown_silent++;
        (void)deneb_motion_sender_resend_pending(flow, &svc->serial, svc->serial_ready);
    } else {
        if (quiet < DENEB_FLOW_RESEND_QUIET_MS ||
            svc->fault_shutdown_again >= DENEB_FLOW_RESEND_ATTEMPT_LIMIT)
            return 0;
        svc->fault_shutdown_again++;
        if (flow->handling_resend)
            deneb_flow_resync_to_expected(flow);
        send_fault_shutdown(svc);
    }
    flow->quiet_since_ms = now;
    return 0;
}

/* Keep the readings live while the fault stays latched. One open request at a
 * time also keeps the numbers from wrapping around to the one a lost command
 * left open. */
static void poll_faulted_temperatures(deneb_print_service_t *svc)
{
    int allowed = poll_fault_shutdown(svc);

    if (!svc->serial_ready || !status_probe_due(svc) || !allowed)
        return;
    if (deneb_flow_inflight(&svc->flow) != 0 && !svc->fault_request_sent)
        return;
    if (deneb_flow_inflight(&svc->flow) != 0 || svc->flow.handling_resend) {
        /* Ask again under the same number, or under the one the controller
         * said it expects. Only this request is ever repeated. */
        deneb_flow_resync_to_expected(&svc->flow);
    }
    svc->flow.last_proto_expected_sequence = svc->flow.next_sequence;
    svc->status.material_sample_ms = 0;
    svc->status.material_probe_ms = deneb_service_context_monotonic_ms();
    svc->status.material_probe_sequence = svc->flow.next_sequence;
    svc->status.material_probe_seen = false;
    svc->flow.quiet_since_ms = svc->status.material_probe_ms;
    /* A failed write leaves its packet open and ends the requests. */
    svc->fault_request_sent = deneb_motion_sender_send_gcode(
        &svc->flow, &svc->serial, svc->serial_ready, "M105") == 0;
}

void deneb_print_service_init(deneb_print_service_t *svc)
{
    deneb_service_context_init(svc);
}

int deneb_print_service_open_motion(deneb_print_service_t *svc)
{
    deneb_motion_runtime_t runtime;

    if (deneb_service_context_motion_runtime(svc, &runtime) < 0)
        return -1;

    if (deneb_motion_runtime_open(&runtime) != 0)
        return -1;

    deneb_gcode_control_position_lost(svc);
    svc->flow.unsynced = 1;
    svc->status.firmware[0] = svc->status.machine_type[0] = '\0';
    svc->status.pcb_id = 0;
    svc->status.pcb_id_valid = false;
    svc->startup_status_probe_pending = 1;
    svc->firmware_probe_pending = 1;
    svc->firmware_probe_ticks = 0;
    svc->firmware_probe_attempts = 0;
    svc->last_status_probe_ms = -1;
    svc->periodic_status_probe_inflight = 0;
    return 0;
}

int deneb_print_service_poll_motion(deneb_print_service_t *svc)
{
    deneb_motion_runtime_t runtime;
    int rc;

    if (deneb_service_context_motion_runtime(svc, &runtime) < 0)
        return -1;

    deneb_print_service_stop_faulted_work(svc);
    rc = deneb_motion_runtime_poll(&runtime);
    if (runtime.position_lost) {
        deneb_gcode_control_position_lost(svc);
        /* The rest of the work counts on the old place and on hot heaters. */
        if (deneb_print_service_has_active_work(svc) &&
            svc->status.state != DENEB_PRINT_STATE_ERROR)
            deneb_job_lifecycle_error(&svc->status, deneb_error_make(
                DENEB_ERROR_SERIAL, svc->gcode_queue_active ?
                    "controller restarted during a manual operation" :
                    "controller restarted during a print"));
    }

    if (deneb_print_service_stop_faulted_work(svc)) {
        poll_faulted_temperatures(svc);
        return -1;
    }
    deneb_pause_resume_control_poll(svc);
    deneb_job_control_poll_abort_cleanup(svc);
    if (deneb_print_service_stop_faulted_work(svc))
        return -1;
    deneb_job_control_poll_finish_cleanup(svc);
    if (!svc->startup_heat_off) {
        deneb_gcode_control_poll_idle_heat(svc);
    } else if (svc->serial_ready && deneb_gcode_control_heat_off(svc) > 0) {
        svc->startup_heat_off = false;
        fprintf(stderr, "deneb-printsvc: startup: both heaters are off\n");
    }
    deneb_gcode_control_refresh_manual_status(svc);
    if (status_has_identity(svc))
        svc->firmware_probe_pending = 0;
    if (svc->serial_ready &&
        svc->startup_status_probe_pending &&
        deneb_flow_inflight(&svc->flow) == 0) {
        int probe_rc = send_status_probe(svc, 1);
        if (probe_rc == 0) {
            svc->startup_status_probe_pending = 0;
            svc->last_status_probe_ms = deneb_service_context_monotonic_ms();
            svc->firmware_probe_ticks = 0;
            svc->firmware_probe_attempts++;
        }
        if (probe_rc != 0 && rc == 0)
            rc = probe_rc;
    }
    if (svc->serial_ready &&
        svc->firmware_probe_pending &&
        !svc->startup_status_probe_pending &&
        !deneb_print_service_has_active_work(svc) &&
        deneb_flow_inflight(&svc->flow) == 0) {
        if (svc->firmware_probe_attempts >=
                DENEB_PRINTSVC_FIRMWARE_PROBE_MAX_ATTEMPTS) {
            svc->firmware_probe_pending = 0;
        } else if (++svc->firmware_probe_ticks >=
                   DENEB_PRINTSVC_FIRMWARE_PROBE_INTERVAL_TICKS) {
            int version_rc = deneb_motion_sender_send_gcode(
                &svc->flow, &svc->serial, svc->serial_ready, "M115");
            if (version_rc == 0) {
                svc->firmware_probe_ticks = 0;
                svc->firmware_probe_attempts++;
            }
            if (version_rc != 0 && rc == 0)
                rc = version_rc;
        }
    }
    if (svc->serial_ready &&
        !svc->startup_status_probe_pending &&
        deneb_flow_inflight(&svc->flow) == 0) {
        /* Give the job poll one turn with the newly drained window. If work
         * is waiting for heat, telemetry can resume on the next poll. */
        int yield_to_job = svc->periodic_status_probe_inflight &&
                           (svc->job_active || svc->gcode_queue_active);
        svc->periodic_status_probe_inflight = 0;
        if (!yield_to_job && status_probe_due(svc)) {
            int poll_rc = send_status_probe(svc, 0);
            svc->periodic_status_probe_inflight = deneb_flow_inflight(&svc->flow) != 0;
            if (poll_rc != 0 && rc == 0)
                rc = poll_rc;
        }
    }
    return rc;
}

void deneb_print_service_refresh_diagnostics(deneb_print_service_t *svc)
{
    deneb_service_context_refresh_diagnostics(svc);
    if (svc)
        svc->status.pause_unavailable = deneb_pause_resume_control_unavailable(svc);
}

/* The queue record outlives this process, its cleanup key does not. A job
 * that was interrupted is over, so its queue entry is over too. */
static void retire_interrupted_job(deneb_print_service_t *svc, bool recovered)
{
    const char *uuid = svc->record.interrupted.uuid;
    if (recovered)
        svc->retire_interrupted = deneb_print_is_job_uuid(uuid);
    /* A start accepted since then can only be of a newer entry. */
    if (svc->upload.attempt.high)
        svc->retire_interrupted = false;
    if (!svc->retire_interrupted)
        return;
    int rc = deneb_pending_job_file_clear_started(uuid);
    if (rc == 0)
        fprintf(stderr, "deneb-printsvc: released the queued upload of the interrupted print\n");
    if (rc == 0 || rc == DENEB_COMMAND_STALE)
        svc->retire_interrupted = false;
}

void deneb_print_service_poll_record(deneb_print_service_t *svc, long long now_ms,
                                     long long wall_s)
{
    if (!svc)
        return;
    bool moved = svc->record.moved;
    deneb_print_record_tracker_poll(&svc->record, &svc->status, now_ms, wall_s);
    retire_interrupted_job(svc, !moved && svc->record.moved);
    svc->status.print_interrupted = svc->record.notice;
    svc->status.print_interrupted_known = svc->record.moved;
    svc->status.notice_sample_ms = svc->record.notice ? now_ms : 0;
}

int deneb_print_service_dismiss_notice(deneb_print_service_t *svc)
{
    if (!svc || deneb_print_record_tracker_dismiss(&svc->record))
        return -1;
    svc->status.print_interrupted = false;
    svc->status.notice_sample_ms = 0;
    return 0;
}

int deneb_print_service_handle_command(deneb_print_service_t *svc,
                                       const deneb_command_t *cmd,
                                       char *reply, size_t reply_sz)
{
    return deneb_service_command_handle(svc, cmd, reply, reply_sz);
}

static int poll_job(deneb_print_service_t *svc)
{
    deneb_job_streamer_t streamer;
    char abort_reply[128];

    if (deneb_service_context_job_streamer(svc, &streamer) < 0)
        return -1;
    if (deneb_print_service_stop_faulted_work(svc))
        return -1;
    if (svc->abort_requested)
        return deneb_job_control_abort(svc, abort_reply, sizeof(abort_reply));
    if (svc->job_check)
        return deneb_job_control_poll_check(svc);
    if (deneb_pause_resume_control_busy(svc))
        return 0;
    if (svc->gcode_queue_active)
        return deneb_gcode_control_poll(svc);

    int result = deneb_job_streamer_poll(&streamer);
    /* The claim needed a clear plate, and a job refused before its first
     * command left it clear. If this fails, the operator confirms it. */
    if (result < 0 && !svc->job_active && svc->status.error.policy_refused)
        (void)deneb_plate_clear(svc, svc->status.plate_id);
    return result;
}

int deneb_print_service_poll_job(deneb_print_service_t *svc)
{
    int result = poll_job(svc);
    deneb_pause_resume_control_note_target(svc);
    /* The last step before a status report, whichever step found the fault. */
    if (svc)
        expire_faulted_readings(&svc->status);
    /* Retire the queued start on rejection, completion or Stop. The
     * sender may still own the lock, so retry on subsequent idle polls. */
    if (svc && svc->upload.attempt.high && !svc->job_active &&
        !svc->finish_cleanup_pending && !svc->abort_cleanup_pending) {
        int rc = deneb_pending_job_file_clear_key(&svc->upload);
        if (rc == -1 && !svc->upload_cleanup_warned) {
            fprintf(stderr, "deneb-printsvc: could not clear queued upload, retrying\n");
            svc->upload_cleanup_warned = 1;
        }
        if (rc == 0 || rc == DENEB_COMMAND_STALE)
            svc->upload = (deneb_pending_job_key_t){0};
    }
#ifdef DENEB_IMAGE_STORAGE
    if (svc && svc->storage.lock >= 0 && !deneb_print_service_has_active_work(svc))
        deneb_sd_release(&svc->storage);
#endif
    return result;
}

void deneb_print_service_close(deneb_print_service_t *svc)
{
    deneb_service_context_close(svc);
    if (svc)
        deneb_print_record_tracker_close(&svc->record, &svc->status,
                                         deneb_service_context_monotonic_ms(),
                                         (long long)time(NULL));
}
