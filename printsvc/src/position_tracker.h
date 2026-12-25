/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_POSITION_TRACKER_H
#define DENEB_PRINTSVC_POSITION_TRACKER_H

#include <stdbool.h>

enum {
    DENEB_AXIS_X,
    DENEB_AXIS_Y,
    DENEB_AXIS_Z,
    DENEB_AXIS_E,
    DENEB_AXES
};

typedef enum {
    DENEB_POSITIONING_UNKNOWN,
    DENEB_POSITIONING_ABSOLUTE,
    DENEB_POSITIONING_RELATIVE
} deneb_positioning_t;

/* The controller reports its position, but not whether it is homed or which
 * modes and feed rate are active. This follows the commands sent to it in the
 * current job. Pause moves the head only while all of it is known. */
typedef struct {
    float position[DENEB_AXES];     /* millimetres, as in the job file */
    bool known[DENEB_AXES];
    /* Where the next move starts. An arc that the controller skips changes
     * the position it reports, but not this. */
    float start[DENEB_AXES];
    bool start_known[DENEB_AXES];
    bool doubt[DENEB_AXES];         /* or it starts at the position */
    bool homed[DENEB_AXIS_E];
    deneb_positioning_t axes;       /* G90/G91. G91 includes the extruder. */
    deneb_positioning_t extruder;   /* M82/M83 */
    float feedrate;                 /* mm/min, zero when unknown */
    float highest;                  /* highest Z at which this job fed filament */
    float pulled_back;              /* filament retracted and not yet returned */
    bool unclear;                   /* an unreviewed or dropped command */
    /* These two stay in the controller when the job ends. */
    bool home_offset[DENEB_AXIS_E]; /* M206: G28 homes to another coordinate */
    bool origin_changed;            /* M12000 and similar */
} deneb_position_tracker_t;

void deneb_position_tracker_start_job(deneb_position_tracker_t *t);
/* Call once for each command written to the controller, not for a resend. */
void deneb_position_tracker_sent(deneb_position_tracker_t *t, const char *line);
/* Call for each command that the controller may never have received. */
void deneb_position_tracker_dropped(deneb_position_tracker_t *t, const char *line);
bool deneb_position_tracker_trusted(const deneb_position_tracker_t *t);

#endif
