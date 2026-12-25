/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_MOTION_POLICY_H
#define DENEB_PRINTSVC_MOTION_POLICY_H

#include "config.h"
#include "position_tracker.h"

#include <stdbool.h>
#include <stddef.h>

#define DENEB_MOTION_POLICY_CMD_MAX 64

typedef struct {
    char commands[DENEB_PRINTSVC_MAX_COMMANDS][DENEB_MOTION_POLICY_CMD_MAX];
    size_t count;
} deneb_motion_policy_t;

/* From the first finish move on, E counts from where the job left the
 * filament, and Stop puts it back there. */
void deneb_motion_policy_abort(deneb_motion_policy_t *policy, bool finishing);
/* The end of a job: once its last move has ended, heaters off, then a fresh
 * nozzle reading and position. They decide the moves that follow. */
void deneb_motion_policy_finish(deneb_motion_policy_t *policy);
void deneb_motion_policy_finish_moves(deneb_motion_policy_t *policy, float nozzle,
                                      bool position_known, float x, float y);
void deneb_motion_policy_pause(deneb_motion_policy_t *policy);
bool deneb_motion_policy_resume_target_valid(float nozzle_setpoint);
int deneb_motion_policy_resume(deneb_motion_policy_t *policy, float nozzle_setpoint);
/* deneb_motion_policy_pause holds in place. These move away from a known
 * position and come back to it. */
void deneb_motion_policy_check(deneb_motion_policy_t *policy);
/* Whether the volume leaves room to lift clear of everything printed. */
bool deneb_motion_policy_can_clear(const deneb_position_tracker_t *from);
void deneb_motion_policy_park(deneb_motion_policy_t *policy,
                              const deneb_position_tracker_t *from, bool retract);
void deneb_motion_policy_return(deneb_motion_policy_t *policy,
                                const deneb_position_tracker_t *to, bool retracted);
/* A material change starts at the park position. In front of the lowered plate
 * nothing falls on the part, and a person can reach the nozzle. */
void deneb_motion_policy_change(deneb_motion_policy_t *policy);
/* Its end, from wherever it stopped, with the nozzle off. Flow, feeder limit
 * and extruder position are then the ones at the start. A load has filled the
 * nozzle, so it also pulls back what the start had pulled back. */
void deneb_motion_policy_change_end(deneb_motion_policy_t *policy,
                                    const deneb_position_tracker_t *start, bool moving, bool loaded);
int deneb_motion_policy_contains_xy_home(const deneb_motion_policy_t *policy);

#endif
