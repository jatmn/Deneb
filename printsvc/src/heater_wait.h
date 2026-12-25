/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_HEATER_WAIT_H
#define DENEB_PRINTSVC_HEATER_WAIT_H

#include "error_map.h"
#include "status.h"

/* How long a job waits for one heater. */
#ifndef DENEB_HEAT_LIMIT_BED_MINUTES
#define DENEB_HEAT_LIMIT_BED_MINUTES 30
#endif
#ifndef DENEB_HEAT_LIMIT_NOZZLE_MINUTES
#define DENEB_HEAT_LIMIT_NOZZLE_MINUTES 3
#endif

typedef struct {
    float bed_target;
    float head_target;
    float tolerance;
    int wait_bed;
    int wait_head;
    int active;
    /* Time spent below each target, and when it was last counted. */
    long long bed_ms;
    long long head_ms;
    long long counted_at_ms;
} deneb_heater_wait_t;

/* Both heaters are being turned off by deneb_gcode_control_heat_off. */
typedef struct {
    unsigned tries;
    long long tried_ms;
    size_t sent;          /* so many of the commands went out, */
    unsigned heads, beds; /* the last after this many reports, */
    unsigned open;        /* and so many earlier packets never got an answer */
} deneb_heat_off_t;

void deneb_heater_wait_init(deneb_heater_wait_t *wait);
void deneb_heater_wait_start(deneb_heater_wait_t *wait, float bed_target,
                             float head_target, float tolerance);
void deneb_heater_wait_start_bed(deneb_heater_wait_t *wait, float bed_target,
                                 float tolerance);
void deneb_heater_wait_start_head(deneb_heater_wait_t *wait, float head_target,
                                  float tolerance);
int deneb_heater_wait_ready(const deneb_heater_wait_t *wait,
                            const deneb_status_t *status);
bool deneb_heater_wait_bed_ready(const deneb_heater_wait_t *wait,
                                 const deneb_status_t *status);
/* The error that names the heater that took too long. */
deneb_error_t deneb_heater_late_error(bool bed, float target, int minutes);
/* Count the time since the last call and return the error to stop the job
 * with once a heater has used up its limit. The nozzle's time starts when
 * the plate is ready. Resume clears counted_at_ms to skip the time in Pause. */
deneb_error_t deneb_heater_wait_count(deneb_heater_wait_t *wait,
                                      const deneb_status_t *status,
                                      long long now_ms);
void deneb_heater_wait_apply_status(const deneb_heater_wait_t *wait,
                                    deneb_status_t *status);

#endif
