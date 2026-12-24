/* SPDX-License-Identifier: MPL-2.0 */
#include "motion_policy.h"
#include "gcode_command.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static void policy_clear(deneb_motion_policy_t *policy)
{
    memset(policy, 0, sizeof(*policy));
}

static void policy_add(deneb_motion_policy_t *policy, const char *command)
{
    if (policy->count >= DENEB_PRINTSVC_MAX_COMMANDS)
        return;
    strncpy(policy->commands[policy->count], command,
            sizeof(policy->commands[policy->count]) - 1);
    policy->count++;
}

void deneb_motion_policy_abort(deneb_motion_policy_t *policy, bool finishing)
{
    policy_clear(policy);
    /* Stop may interrupt preparation or any XYZ or extrusion mode. */
    policy_add(policy, "M401");
    policy_add(policy, "M104 S0");
    policy_add(policy, "M140 S0");
    policy_add(policy, DENEB_GCODE_FAN_OFF);
    policy_add(policy, DENEB_GCODE_WAIT_FOR_MOVES);
    policy_add(policy, DENEB_GCODE_ABSOLUTE_MODE);
    policy_add(policy, "M82");
    /* M401 takes the real position over from the motors, so this feeds what
     * the finish has pulled back and not yet returned. */
    if (finishing)
        policy_add(policy, "G1 E0 F900");
    policy_add(policy, DENEB_GCODE_DISABLE_ALL_STEPPERS);
}

/* The controller feeds no filament below 170 C and checks when it reads the
 * move, so the nozzle must still be above that when the head is home. From the
 * reading on, that takes 5 s at most: 0.2 s to retract, 0.4 s for the plate,
 * and 3.8 s to home from the far corner, 313 mm at 100 mm/s, then 7 mm back at
 * the same speed and 7 mm at 33 mm/s per axis. Allow a loss of 4 C/s, twice
 * the rate that Cura assumes for a nozzle. */
#define FINISH_RETRACT_MIN_C (170 + 5 * 4)

void deneb_motion_policy_finish(deneb_motion_policy_t *policy)
{
    policy_clear(policy);
    /* The controller can hold seconds of queued moves. M104 does not wait for
     * them, so end the print first and keep the nozzle hot until then. */
    policy_add(policy, DENEB_GCODE_WAIT_FOR_MOVES);
    policy_add(policy, "M104 S0");
    policy_add(policy, "M140 S0");
    policy_add(policy, "M105");
    policy_add(policy, "M114");
}

void deneb_motion_policy_finish_moves(deneb_motion_policy_t *policy, float nozzle,
                                      bool position_known, float x, float y)
{
    char retract[DENEB_MOTION_POLICY_CMD_MAX] = "G1 E-6.5 F2700";
    bool hot = nozzle >= FINISH_RETRACT_MIN_C;

    policy_clear(policy);
    /* Toward the middle, so the head stays inside the volume and away from
     * the plate clips. The controller limits the feeder to its own speed. */
    if (position_known)
        snprintf(retract, sizeof(retract), "G1 X%d Y%d E-6.5 F9000",
                 x < DENEB_GCODE_MAX_POSITION_X_MM / 2 ? 10 : -10,
                 y < DENEB_GCODE_MAX_POSITION_Y_MM / 2 ? 10 : -10);
    /* For a Stop during these moves. With another flow, the motor would not
     * feed what the controller counts. */
    policy_add(policy, "G92 E0");
    policy_add(policy, DENEB_GCODE_DEFAULT_FLOW);
    /* Relative mode covers E too, whatever mode the job left behind. */
    policy_add(policy, DENEB_GCODE_RELATIVE_MODE);
    if (hot)
        policy_add(policy, retract);
    /* The controller's own limit for Z. Every move here names its speed, or
     * it would run at the last one of the job. */
    policy_add(policy, "G1 Z3 F2400");
    policy_add(policy, "G28 X Y");
    /* Clear of the part, give the filament back while the nozzle is still
     * hot. A job without its own prime starts from the tip, and a G280 prime
     * is too short to make up for this retract as well. */
    if (hot)
        policy_add(policy, "G1 E6.5 F900");
    policy_add(policy, DENEB_GCODE_ABSOLUTE_MODE);
    policy_add(policy, DENEB_GCODE_HOME_Z);
    policy_add(policy, DENEB_GCODE_FAN_OFF);
    policy_add(policy, DENEB_GCODE_WAIT_FOR_MOVES);
    policy_add(policy, DENEB_GCODE_DISABLE_ALL_STEPPERS);
}

void deneb_motion_policy_pause(deneb_motion_policy_t *policy)
{
    /* The controller does not report homing, feed rate, or XYZ and E modes.
     * Drain in place and turn the nozzle off before awaiting position data. */
    policy_clear(policy);
    policy_add(policy, DENEB_GCODE_WAIT_FOR_MOVES);
    policy_add(policy, "M104 S0");
}

bool deneb_motion_policy_resume_target_valid(float nozzle_setpoint)
{
    return isfinite(nozzle_setpoint) && nozzle_setpoint >= 1.0f &&
           nozzle_setpoint <= DENEB_GCODE_MAX_NOZZLE_TEMP_C;
}

int deneb_motion_policy_resume(deneb_motion_policy_t *policy, float nozzle_setpoint)
{
    policy_clear(policy);
    if (!deneb_motion_policy_resume_target_valid(nozzle_setpoint))
        return -1;

    char command[32];
    snprintf(command, sizeof(command), "M104 S%.3f", nozzle_setpoint);
    size_t n = strlen(command);
    while (command[n - 1] == '0')
        command[--n] = '\0';
    if (command[n - 1] == '.')
        command[n - 1] = '\0';
    policy_add(policy, command);
    policy_add(policy, "M105");
    return 0;
}

int deneb_motion_policy_contains_xy_home(const deneb_motion_policy_t *policy)
{
    if (!policy)
        return 0;
    for (size_t i = 0; i < policy->count; i++) {
        const char *cmd = policy->commands[i];
        if (strncmp(cmd, "G28", 3) == 0 &&
            (strchr(cmd, 'X') || strchr(cmd, 'Y') || strlen(cmd) == 3))
            return 1;
    }
    return 0;
}
