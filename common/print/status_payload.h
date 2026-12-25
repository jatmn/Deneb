/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_STATUS_PAYLOAD_H
#define DENEB_STATUS_PAYLOAD_H

#include "print_state_rules.h"

#include <stddef.h>
#include "manual_operation.h"

typedef struct {
    float nozzle_temp_cur;
    float nozzle_temp_set;
    float bed_temp_cur;
    float bed_temp_set;
    int nozzle_temp_missing;
    int bed_temp_missing;
    uint64_t material_sample_ms;
    float topcap_temp_cur;
    int topcap_present;
    int frame_light_pct;
    float pos_x;
    float pos_y;
    float pos_z;
    float pos_e;
    uint64_t heat_off_id; /* nonzero names the last time idle heaters were turned off */
    uint64_t manual_id;
    uint64_t plate_id; /* nonzero identifies the removal confirmation */
    deneb_manual_state_t manual_state;
    int time_total;
    int time_left;
    float progress;
    char file[256];
    char source[32];
    char uuid[64];
    uint64_t job_run; /* Zero when the frame names no print run. */
    char plate_job_uuid[64];
    char cloud_job_id[96];
    char req[32];
    char firmware[64];
    char machine_type[16];
    char error_key[32];
    char error_category[32];
    char error_detail[128];
    uint64_t file_refusal_id; /* Zero unless this frame offers acknowledgement. */
    char job_warning[128];
    char job_material[40];
    char flow_last_response[128];
    int pcb_id;
    int pcb_id_valid;
    int flow_inflight;
    int flow_sent;
    int flow_ack;
    int flow_resend;
    int flow_reject;
    int job_line_number;
    int has_file;
    int is_printing;
    int is_paused;
    int resume_needs_stop;
    int change_target;
    int needs_load;
    int pause_unavailable;
    int material_phase;
    int has_error;
    int policy_refused;
    int native_active;
    int native_stop_allowed;
    int has_native_active;
    int has_native_stop_allowed;
    int print_interrupted;
    int print_interrupted_known;
    uint64_t notice_sample_ms;
    deneb_print_observation_t observation;
} deneb_status_payload_t;

typedef struct {
    const char *req;
    const char *filename;
    const char *uuid;
    int time_total;
    int time_left;
    float bed_target;
    float nozzle_target;
    int is_printing;
    int is_paused;
    int native_active;
} deneb_status_filename_context_t;

void deneb_status_payload_init(deneb_status_payload_t *payload);
int deneb_status_payload_parse(const char *json,
                               deneb_status_payload_t *payload);
int deneb_status_payload_parse_span(const char *json, size_t size,
                                    deneb_status_payload_t *payload);
void deneb_status_filename_context_init(
    deneb_status_filename_context_t *ctx,
    const char *req,
    const char *filename,
    const char *uuid,
    int time_total,
    int time_left,
    float bed_target,
    float nozzle_target,
    int is_printing,
    int is_paused);
deneb_status_filename_context_t deneb_status_filename_context_from_fields(
    const char *req,
    const char *filename,
    const char *uuid,
    int time_total,
    int time_left,
    float bed_target,
    float nozzle_target,
    int is_printing,
    int is_paused);
int deneb_status_filename_is_print(const deneb_status_filename_context_t *ctx,
                                   const char *file);
int deneb_status_payload_should_hold_filename(
    const deneb_status_filename_context_t *curr,
    const deneb_status_filename_context_t *prev);
void deneb_status_payload_resolve_filename(
    const deneb_status_payload_t *payload,
    const deneb_status_filename_context_t *curr,
    const deneb_status_filename_context_t *prev,
    char *retained,
    size_t retained_sz,
    char *out,
    size_t out_sz);
void deneb_status_payload_resolve_filename_value(
    const char *file,
    int has_file,
    const deneb_status_filename_context_t *curr,
    const deneb_status_filename_context_t *prev,
    char *retained,
    size_t retained_sz,
    char *out,
    size_t out_sz);

#endif
