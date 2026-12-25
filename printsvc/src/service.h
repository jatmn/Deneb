/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_SERVICE_H
#define DENEB_PRINTSVC_SERVICE_H

#include "command.h"
#include "flow_control.h"
#include "gcode_stream.h"
#include "heater_wait.h"
#include "manual_position.h"
#include "motion_policy.h"
#include "motion_runtime.h"
#include "pending_job_file.h"
#include "print_record_tracker.h"
#include "serial_transport.h"
#include "sd_card.h"
#include "status.h"

#include <time.h>

typedef enum {
    DENEB_PARK_NONE,      /* not paused, or held at the point of the pause */
    DENEB_PARK_CHECKING,  /* comparing the controller's position with ours */
    DENEB_PARK_LEAVING,
    DENEB_PARK_PARKED,
    DENEB_PARK_OPENING,   /* parked, but on the way to a material change */
    DENEB_PARK_CHANGING,  /* the nozzle can be hot and the filament can move */
    DENEB_PARK_CLOSING,
    DENEB_PARK_RETURNING
} deneb_park_stage_t;

typedef struct {
    deneb_park_stage_t stage;
    deneb_position_tracker_t saved; /* where and how the job continues */
    bool retracted;
    bool changed; /* a change was opened, so the nozzle can hold anything */
    deneb_position_tracker_t change; /* what its end has to restore */
    deneb_manual_state_t change_result; /* to publish then, or NONE */
    uint64_t change_heat_off_id;     /* also to publish then, or zero */
} deneb_pause_park_t;

/* All commands are done. A position report still has to show that the controller has
 * made the moves. */
typedef struct {
    bool waiting;
    unsigned int asked;
} deneb_move_check_t;

typedef struct {
    deneb_status_t status;
    const char *plate_directory;
    bool plate_restore_failed;
    deneb_serial_transport_t serial;
    deneb_flow_control_t flow;
    deneb_gcode_stream_t job_stream;
    struct deneb_job_check *job_check;
    const char *job_policy_dir; /* Installed settings directory, static lifetime. */
    deneb_pending_job_key_t upload;
    int upload_cleanup_warned;
    deneb_heater_wait_t heater_wait;
    deneb_heater_wait_t paused_heater_wait;
    char gcode_queue[DENEB_PRINTSVC_GCODE_QUEUE_COMMANDS][DENEB_PRINTSVC_MAX_GCODE_LINE];
    int gcode_queue_wait_bed[DENEB_PRINTSVC_GCODE_QUEUE_COMMANDS];
    int gcode_queue_wait_nozzle[DENEB_PRINTSVC_GCODE_QUEUE_COMMANDS];
    float gcode_queue_wait_target[DENEB_PRINTSVC_GCODE_QUEUE_COMMANDS];
    size_t gcode_queue_count;
    size_t gcode_queue_index;
    int gcode_queue_active;
    deneb_manual_position_t manual_position; /* also follows the end of a print */
    deneb_move_check_t move_check;
    long long manual_deadline_ms;
    size_t material_park_count;    /* queued lines that bring the head to the front */
    long long material_parked_ms;
    int material_move_target;
    size_t material_move_index;    /* the queued line that moves the filament */
    uint32_t material_move_ms;     /* its planned time */
    long long material_drain_ms;   /* a load or unload ends at about this time */
    bool material_loading;         /* may end early, when clean filament comes out */
    long long heat_used_ms; /* manual heaters on without use since then, 0 if unknown */
    deneb_heat_off_t heat_off;
    uint64_t last_ui_request;
    uint64_t last_file_refusal_id;
    unsigned next_level_step; /* zero means a fresh homing step is required */
    int serial_ready;
    int fault_shutdown_started;
    int fault_shutdown_whole;  /* all three commands went out, not only the first */
    int fault_shutdown_again;  /* how often it went out again under new numbers */
    int fault_shutdown_silent; /* and how often as the same packets, without an answer */
    int fault_shutdown_confirmed;
    int fault_request_sent; /* The last packet is our own M105, not the shutdown. */
    int job_active;
    time_t job_started_at;
    int job_elapsed_seconds;
    int job_progress_started;
    int job_original_time_total;
    int job_prepare_stage;
    size_t job_prepare_index;
    size_t job_startup_index;
    int abort_requested;
    int abort_cleanup_pending;
    bool abort_keeps_reason; /* the service stopped the job, not the operator */
    deneb_motion_policy_t abort_cleanup_policy;
    size_t abort_cleanup_index;
    long long abort_cleanup_deadline_ms;
    int finish_cleanup_pending;
    deneb_motion_policy_t finish_cleanup_policy;
    size_t finish_cleanup_index;
    unsigned int finish_drain_ticks;
    unsigned int finish_position_report_count;
    unsigned int finish_head_report_count;
    unsigned int finish_stable_reports;
    float finish_last_x;
    float finish_last_y;
    float finish_last_z;
    deneb_motion_policy_t pause_policy;
    size_t pause_policy_index;
    int pause_position_probe_pending;
    int pause_position_probe_sent;
    long long pause_probe_deadline_ms;
    long long resume_deadline_ms;
    deneb_resume_probe_t resume_probe;
    unsigned int pause_position_report_start;
    int resume_policy_pending;
    deneb_motion_policy_t resume_policy;
    size_t resume_policy_index;
    int paused_position_valid;
    float paused_x;
    float paused_y;
    float paused_z;
    float paused_e;
    float paused_r0;
    float paused_nozzle_setpoint;
    bool job_had_nozzle_target; /* at any time since the job started */
    deneb_pause_park_t park;
    unsigned int planner_starvation_count;
    long long last_status_probe_ms;
    int periodic_status_probe_inflight;
    int startup_status_probe_pending;
    /* A new process owns no work, so a heater that is still on and a move that
     * still runs are left over from the one before it. Nothing new starts until
     * both heaters are off, and the printer does not count as idle. */
    bool startup_heat_off;
    bool retire_interrupted; /* the interrupted job may still be in the queue */
    int firmware_probe_pending;
    unsigned int firmware_probe_ticks;
    unsigned int firmware_probe_attempts;
    deneb_sd_lease_t storage;
    deneb_print_record_tracker_t record;
} deneb_print_service_t;

void deneb_print_service_init(deneb_print_service_t *svc);
int deneb_print_service_open_motion(deneb_print_service_t *svc);
int deneb_print_service_handle_command(deneb_print_service_t *svc,
                                       const deneb_command_t *cmd,
                                       char *reply, size_t reply_sz);
int deneb_print_service_stop_faulted_work(deneb_print_service_t *svc);
int deneb_print_service_has_active_work(const deneb_print_service_t *svc);
int deneb_print_service_idle_probe_wait_ms(const deneb_print_service_t *svc,
                                           long long now_ms);
int deneb_print_service_poll_motion(deneb_print_service_t *svc);
int deneb_print_service_poll_job(deneb_print_service_t *svc);
void deneb_print_service_refresh_diagnostics(deneb_print_service_t *svc);
/* Keep the job record and publish an interrupted-print notice. Files only. */
void deneb_print_service_poll_record(deneb_print_service_t *svc, long long now_ms,
                                     long long wall_s);
int deneb_print_service_dismiss_notice(deneb_print_service_t *svc);
void deneb_print_service_close(deneb_print_service_t *svc);

#endif
