/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_STATUS_H
#define DENEB_PRINTSVC_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include "manual_operation.h"

#include "error_map.h"

typedef enum {
    DENEB_PRINT_STATE_IDLE = 0,
    DENEB_PRINT_STATE_PREPARING,
    DENEB_PRINT_STATE_PRINTING,
    DENEB_PRINT_STATE_PAUSING,
    DENEB_PRINT_STATE_PAUSED,
    DENEB_PRINT_STATE_ABORTING,
    DENEB_PRINT_STATE_COMPLETE,
    DENEB_PRINT_STATE_ERROR,
    DENEB_PRINT_STATE_MANUAL_HEATING
} deneb_print_state_t;

typedef struct {
    deneb_print_state_t state;
    char file[128];
    char source[32];
    char uuid[64];
    uint64_t job_run; /* nonzero names one print run, even for a reprint */
    char cloud_job_id[96];
    char req[32];
    char firmware[64];
    char machine_type[16];
    int pcb_id;
    bool pcb_id_valid;
    float head_t_set;
    float head_t_cur;
    float head_report_target;
    unsigned int head_report_count;
    long long head_report_ms; /* when the last report arrived */
    long long material_sample_ms; /* complete T0 sample on this link */
    long long material_probe_ms;
    uint8_t material_probe_sequence;
    bool material_probe_seen;
    bool cold_report; /* Both heaters off in this numbered temperature sample. */
    bool heat_off_report; /* Both targets are 0 in it, but the heaters may still be hot. */
    float bed_t_set;
    float bed_t_cur;
    float topcap_t_cur;
    bool topcap_present;
    int frame_light_pct; /* Last white target sent on this link, -1 if unknown. */
    float x;
    float y;
    float z;
    float e;
    float r0;
    bool origin_shifted[2]; /* X and Y by the running job, so x and y mislead */
    float home_x;
    float home_y;
    float home_z;
    bool home_distance_valid;
    /* Valid only during a settled Pause. */
    bool resume_needs_stop;
    int change_target; /* least nozzle target for a material change, 0 if none is possible */
    bool needs_load; /* a change has moved the filament, but not loaded any: no Resume */
    bool pause_unavailable; /* As of the last published frame. */
    unsigned int flow_inflight;
    unsigned int flow_sent;
    unsigned int flow_ack;
    unsigned int flow_resend;
    unsigned int flow_reject;
    char flow_last_response[96];
    unsigned int job_queue_depth;
    unsigned int job_line_number;
    char job_material[40]; /* Requested by the active file, empty if unknown. */
    char job_warning[128]; /* First advisory from admission, never a controller fault. */
    unsigned int command_latency_ms;
    unsigned int planner_starvation_count;
    unsigned int bed_report_count;
    long long bed_report_ms;
    unsigned int position_report_count;
    unsigned int finish_drain_ticks;
    unsigned int finish_stable_reports;
    uint64_t heat_off_id; /* nonzero names the last time idle heaters were turned off */
    uint64_t manual_id;
    uint64_t plate_id; /* nonzero identifies the removal confirmation */
    char plate_job_uuid[37]; /* volatile, never an active command target */
    deneb_manual_state_t manual_state;
    deneb_material_phase_t material_phase; /* valid while it is running */
    int time_total;
    int time_left;
    bool fault;
    deneb_error_t error;
    bool print_interrupted;
    bool print_interrupted_known;
    long long notice_sample_ms; /* record poll on CLOCK_MONOTONIC */
} deneb_status_t;

/* Neither the cached reading nor a late reply to an outstanding M105
 * can establish cold idle across a link error. */
static inline void deneb_status_invalidate_probe(deneb_status_t *s)
{
    s->cold_report = s->heat_off_report = false;
    s->material_sample_ms = 0;
    s->material_probe_ms = 0;
}

void deneb_status_init(deneb_status_t *status);
uint64_t deneb_status_file_refusal_id(const deneb_status_t *status);
const char *deneb_status_state_name(deneb_print_state_t state);
int deneb_status_has_active_print(const deneb_status_t *status);
bool deneb_status_material_sample_ready(const deneb_status_t *status);
int deneb_status_serialize_payload(const deneb_status_t *status, char *out, size_t out_sz);
int deneb_status_serialize_frame(const deneb_status_t *status, char *out, size_t out_sz);

#endif
