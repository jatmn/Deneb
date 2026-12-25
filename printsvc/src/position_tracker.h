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
    float flow;                     /* M221, in percent, zero when unknown */
    float highest;                  /* highest Z at which this job fed filament */
    float pulled_back;              /* filament retracted and not yet returned */
    float feeder_limit;             /* M203 E, in mm/s */
    bool unclear;                   /* an unreviewed command */
    /* M206 set an offset, or nothing tells. G28 then homes to a coordinate
     * that is not the place of the axis. */
    bool home_offset[DENEB_AXIS_E];
    bool origin_changed;            /* M12000 and similar, also for later jobs */
} deneb_position_tracker_t;

/* The controller keeps a home offset when a job ends or this service starts
 * again. So none is known before M206 X0 Y0 Z0 of the preparation. */
void deneb_position_tracker_start_job(deneb_position_tracker_t *t);
/* Call once for each command written to the controller, not for a resend. */
void deneb_position_tracker_sent(deneb_position_tracker_t *t, const char *line);
bool deneb_position_tracker_trusted(const deneb_position_tracker_t *t);
/* Whether the head stands where the controller says, once all moves have ended. The
 * controller skips some arcs in X and Y, and a command that is not known here can
 * change anything. */
bool deneb_position_tracker_exact(const deneb_position_tracker_t *t);

#endif
