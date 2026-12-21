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

void deneb_motion_policy_abort(deneb_motion_policy_t *policy)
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
    policy_add(policy, DENEB_GCODE_DISABLE_ALL_STEPPERS);
}

void deneb_motion_policy_finish(deneb_motion_policy_t *policy)
{
    policy_clear(policy);
    policy_add(policy, DENEB_GCODE_WAIT_FOR_MOVES);
    policy_add(policy, DENEB_GCODE_RELATIVE_MODE);
    policy_add(policy, "G1 Z3");
    policy_add(policy, DENEB_GCODE_ABSOLUTE_MODE);
    policy_add(policy, "G28 X Y");
    policy_add(policy, DENEB_GCODE_HOME_Z);
    policy_add(policy, "M104 S0");
    policy_add(policy, "M140 S0");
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
