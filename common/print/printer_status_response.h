/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTER_STATUS_RESPONSE_H
#define DENEB_PRINTER_STATUS_RESPONSE_H

#include <stddef.h>
#include <stdint.h>

/* Allow for JSON escaping in the filename, firmware and fault diagnostics. */
enum { DENEB_PRINTER_ROOT_CAP = 3072, DENEB_PRINTER_MATERIAL_CAP = 128 };

/* Configured values, independent of controller telemetry and job history. */
typedef struct {
    const char *nozzle_id;
    const char *material_guid;
} deneb_printer_profile_t;

typedef struct {
    float nozzle_temp_cur;
    float nozzle_temp_set;
    float bed_temp_cur;
    float bed_temp_set;
    int nozzle_temp_missing;
    int bed_temp_missing;
    int frame_light_pct;
    float pos_x;
    float pos_y;
    float pos_z;
    int connected;
    int is_printing;
    int is_paused;
    int resume_needs_stop;
    int pause_unavailable;
    int has_error;
    int native_active;
    int native_stop_allowed;
    int has_native_active;
    int has_native_stop_allowed;
    int manual_action_allowed;
    int print_start_allowed;
    int plate_waiting;
    int topcap_present;
    float topcap_temp_cur;
    deneb_printer_profile_t profile;
    const char *firmware;
    const char *machine_type;
    int pcb_id;
    int pcb_id_valid;
    float progress;
    int time_total;
    int time_left;
    const char *filename;
    const char *status_label;
    uint64_t file_refusal_id;
    uint64_t job_run; /* nonzero names one print run */
    const char *error_key;
    const char *error_category;
    const char *error_detail;
    const char *job_warning;
    const char *flow_last_response;
    unsigned history_revision;
    int flow_inflight;
    int flow_sent;
    int flow_ack;
    int flow_resend;
    int flow_reject;
    int job_line_number;
} deneb_printer_status_response_t;

/* The touchscreen's support code, if the fault has one, and its advice, as
 * members to append to a JSON object that is not empty. */
enum { DENEB_FAULT_HELP_CAP = 64 };
void deneb_printer_status_response_fault_help(const char *key, const char *category,
                                              const char *detail, char *out, size_t cap);

/* Add the optional advisory to a complete JSON object only if it fits.
 * Return the length without the terminator, as for the original object. */
size_t deneb_printer_status_response_add_warning(char *out, size_t cap, size_t len,
                                                const char *warning);

/* The controller's M115 reply is the only source of its firmware build,
 * machine type and board ID. Empty fields mean "not reported"; never
 * substitute a placeholder. Partial means some, but not all three, were
 * reported (for example a firmware banner without the Connect line). */
#define DENEB_CONTROLLER_IDENTITY_UNKNOWN "unknown"
#define DENEB_CONTROLLER_IDENTITY_PARTIAL "partial"
#define DENEB_CONTROLLER_IDENTITY_COMPLETE "complete"

const char *deneb_printer_status_response_identity_state(
    const char *firmware, const char *machine_type, int pcb_id_valid);
int deneb_printer_status_response_identity_complete(
    const char *firmware, const char *machine_type, int pcb_id_valid);

void deneb_printer_status_response_init(
    deneb_printer_status_response_t *status);
int deneb_printer_status_response_format_status(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz);
int deneb_printer_status_response_format_um_root(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz);
int deneb_printer_status_response_format_um_bed(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz);
int deneb_printer_status_response_format_um_bed_preheat(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz);
/* A reading that is not available carries nozzle_temp_missing or
 * bed_temp_missing, like the whole printer's status. */
int deneb_printer_status_response_format_um_temperature(
    const deneb_printer_status_response_t *status,
    int bed,
    char *out,
    size_t out_sz);
int deneb_printer_status_response_format_um_heads(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz);
int deneb_printer_status_response_format_um_head(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz);
int deneb_printer_status_response_format_um_position(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz);
int deneb_printer_status_response_format_um_extruders(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz);
int deneb_printer_status_response_format_um_extruder(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz);
int deneb_printer_status_response_format_um_hotend(
    const deneb_printer_status_response_t *status,
    int include_offset,
    char *out,
    size_t out_sz);
int deneb_printer_status_response_format_um_feeder(char *out, size_t out_sz);
int deneb_printer_status_response_format_um_material(const char *guid,
                                                     char *out,
                                                     size_t out_sz);
int deneb_printer_status_response_format_um_led(int level, char *out, size_t out_sz);
int deneb_printer_status_response_format_um_led_brightness(int level, char *out,
                                                          size_t out_sz);
int deneb_printer_status_response_format_um_led_hue(char *out,
                                                    size_t out_sz);
int deneb_printer_status_response_format_um_led_saturation(char *out,
                                                           size_t out_sz);
int deneb_printer_status_response_format_um_ambient(char *out, size_t out_sz);
int deneb_printer_status_response_format_um_airmanager(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz);

#endif
