/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_STATUS_STATE_H
#define DENEB_STATUS_STATE_H

#include "print_state_rules.h"
#include "status_payload.h"

#include <stdbool.h>
#include <stddef.h>
#include "manual_operation.h"
#include <stdint.h>

typedef struct {
    float nozzle_temp_cur;
    float nozzle_temp_set;
    float bed_temp_cur;
    float bed_temp_set;
    bool nozzle_temp_missing;
    bool bed_temp_missing;
    uint64_t material_sample_ms; /* acknowledged probe, CLOCK_MONOTONIC */
    float topcap_temp_cur;
    bool topcap_present;
    int frame_light_pct;

    float pos_x;
    float pos_y;
    float pos_z;
    float pos_e;

    char filename[128];
    char source[32];
    char uuid[64];
    uint64_t job_run; /* nonzero names one print run */
    char plate_job_uuid[64];
    char cloud_job_id[96];
    char firmware[64];
    char machine_type[16];
    char error_key[32];
    char error_category[32];
    char error_detail[128];
    uint64_t file_refusal_id;
    char job_warning[128];
    char job_material[40];
    char flow_last_response[128];
    int pcb_id;
    bool pcb_id_valid;
    int flow_inflight;
    int flow_sent;
    int flow_ack;
    int flow_resend;
    int flow_reject;
    int job_line_number;
    uint64_t heat_off_id; /* nonzero names the last time idle heaters were turned off */
    uint64_t manual_id;
    uint64_t plate_id; /* nonzero identifies the removal confirmation */
    deneb_manual_state_t manual_state;
    int material_phase; /* deneb_material_phase_t of the running operation */
    int time_total;
    int time_left;
    float progress;

    bool is_printing;
    bool is_paused;
    bool resume_needs_stop;
    int change_target; /* least nozzle target for a material change in this pause, or 0 */
    bool needs_load;   /* Resume waits for a complete load */
    bool pause_unavailable;
    bool has_error;
    bool policy_refused;
    bool native_active;
    bool native_stop_allowed;
    bool has_native_active;
    bool has_native_stop_allowed;
    bool print_interrupted; /* a job record outlived its print service */
    bool print_interrupted_known; /* recovery has checked for a notice */
    uint64_t notice_sample_ms; /* service record poll, CLOCK_MONOTONIC */
    char current_req[32];

    bool connected;
    uint32_t last_update_ms;
} deneb_backend_status_state_t;

typedef struct {
    int req_changed;
    int print_resumed;
    int print_paused;
    int print_ended;
    int print_started;
    const char *completion_label;
} deneb_status_transition_t;

/* Five missed 1-second idle publications make readiness unknown. */
#define DENEB_STATUS_STALE_MS 5000U
int deneb_status_state_expire(deneb_backend_status_state_t *state, uint32_t now_ms);
deneb_manual_state_t deneb_status_state_manual_result(
    const deneb_backend_status_state_t *state, uint64_t operation_id, uint32_t elapsed_ms);
void deneb_status_state_init(deneb_backend_status_state_t *state);
int deneb_status_state_manual_busy(const deneb_backend_status_state_t *state);
int deneb_status_state_heater_allowed(const deneb_backend_status_state_t *state);
int deneb_status_state_print_start_allowed(const deneb_backend_status_state_t *state);
/* The service ended the last job as Stop does, for a reason of its own.
 * Returns the history result, or NULL. */
const char *deneb_status_state_stop_reason(const deneb_backend_status_state_t *state);
void deneb_status_transition_init(deneb_status_transition_t *transition);
deneb_status_filename_context_t deneb_status_state_filename_context(
    const deneb_backend_status_state_t *state);
int deneb_status_state_has_print_name(
    const deneb_backend_status_state_t *state,
    const char *display_name);
int deneb_status_state_has_print_context(
    const deneb_backend_status_state_t *state);
int deneb_status_state_has_abort_context(
    const deneb_backend_status_state_t *state,
    int stop_inflight);
deneb_print_context_flags_t deneb_status_state_context_flags(
    const deneb_backend_status_state_t *state,
    int has_print_name);
int deneb_status_state_transition_from_pair(
    deneb_status_transition_t *transition,
    const deneb_backend_status_state_t *prev,
    const deneb_backend_status_state_t *curr);
int deneb_status_state_preheat_events(
    const deneb_backend_status_state_t *state,
    deneb_print_preheat_tracker_t *tracker);
int deneb_status_state_apply_json(deneb_backend_status_state_t *state,
                                  const deneb_backend_status_state_t *prev,
                                  const char *json,
                                  char *retained_filename,
                                  size_t retained_filename_sz,
                                  deneb_print_stop_guard_t *stop_guard,
                                  uint32_t now_ms);
int deneb_status_state_apply_json_span(deneb_backend_status_state_t *state,
                                       const deneb_backend_status_state_t *prev,
                                       const char *json, size_t json_len,
                                       char *retained_filename,
                                       size_t retained_filename_sz,
                                       deneb_print_stop_guard_t *stop_guard,
                                       uint32_t now_ms);

#endif
