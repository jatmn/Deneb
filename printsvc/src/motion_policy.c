/* SPDX-License-Identifier: MPL-2.0 */
#include "motion_policy.h"
#include "gcode_command.h"

#include <math.h>
#include <stdarg.h>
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

__attribute__((format(printf, 2, 3)))
static void policy_addf(deneb_motion_policy_t *policy, const char *format, ...)
{
    char command[DENEB_MOTION_POLICY_CMD_MAX];
    va_list args;
    va_start(args, format);
    vsnprintf(command, sizeof(command), format, args);
    va_end(args);
    policy_add(policy, command);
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
    /* It only counts as finished when the controller has made these moves. */
    policy_add(policy, "M114");
}

void deneb_motion_policy_pause(deneb_motion_policy_t *policy)
{
    /* Without a known position and known modes no move is safe. Drain in
     * place and turn the nozzle off before awaiting position data. */
    policy_clear(policy);
    policy_add(policy, DENEB_GCODE_WAIT_FOR_MOVES);
    policy_add(policy, "M104 S0");
}

void deneb_motion_policy_check(deneb_motion_policy_t *policy)
{
    policy_clear(policy);
    policy_add(policy, DENEB_GCODE_WAIT_FOR_MOVES);
    policy_add(policy, "M105");
}

/* The moves put back exactly what they pull back: the short retract keeps
 * the nozzle from leaking on the way, the longer one keeps softened filament
 * from cooling in the hot zone. Neither changes the length on the part. */
#define PARK_RETRACT_MM 6.5f
#define PARK_COLD_RETRACT_MM 10.0f
#define PARK_E_FEEDRATE 1500
#define PARK_Z_FEEDRATE 1200
#define PARK_XY_FEEDRATE 9000
#define PARK_LIFT_MM 10.0f
/* A finished print crosses the part with this clearance. */
#define PARK_MIN_LIFT_MM 3.0f
/* Where UltiMaker's firmware parks too. It is inside the printable area, so a
 * part or its brim can lie below, and the lift clears it. The corner outside
 * that area holds a plate clip, and nothing shows that the nozzle clears it. */
#define PARK_X_MM 5
#define PARK_Y_MM 10

static float top_of_print(const deneb_position_tracker_t *from)
{
    return fmaxf(from->highest, from->position[DENEB_AXIS_Z]);
}

bool deneb_motion_policy_can_clear(const deneb_position_tracker_t *from)
{
    return DENEB_GCODE_MAX_POSITION_Z_MM - top_of_print(from) >= PARK_MIN_LIFT_MM;
}

void deneb_motion_policy_park(deneb_motion_policy_t *policy,
                              const deneb_position_tracker_t *from, bool retract)
{
    float z = fminf(top_of_print(from) + PARK_LIFT_MM, DENEB_GCODE_MAX_POSITION_Z_MM);

    policy_clear(policy);
    policy_add(policy, DENEB_GCODE_ABSOLUTE_MODE);
    policy_add(policy, "M83");
    if (retract)
        policy_addf(policy, "G1 E%.1f F%d", -PARK_RETRACT_MM, PARK_E_FEEDRATE);
    /* Straight up first. The part may lie between here and the corner, or
     * under the corner itself. */
    policy_addf(policy, "G0 Z%.4f F%d", z, PARK_Z_FEEDRATE);
    policy_addf(policy, "G0 X%d Y%d F%d", PARK_X_MM, PARK_Y_MM, PARK_XY_FEEDRATE);
    if (retract)
        policy_addf(policy, "G1 E%.1f F%d", -PARK_COLD_RETRACT_MM, PARK_E_FEEDRATE);
    policy_add(policy, "M104 S0");
    policy_add(policy, DENEB_GCODE_WAIT_FOR_MOVES);
}

void deneb_motion_policy_return(deneb_motion_policy_t *policy,
                                const deneb_position_tracker_t *to, bool retracted)
{
    const float *at = to->position;

    policy_clear(policy);
    if (retracted)
        policy_addf(policy, "G1 E%.1f F%d", PARK_COLD_RETRACT_MM, PARK_E_FEEDRATE);
    policy_add(policy, "M82");
    if (retracted)
        policy_addf(policy, "G92 E%.5f", at[DENEB_AXIS_E] - PARK_RETRACT_MM);
    policy_addf(policy, "G0 X%.4f Y%.4f F%d", at[DENEB_AXIS_X], at[DENEB_AXIS_Y],
                PARK_XY_FEEDRATE);
    policy_addf(policy, "G0 Z%.4f F%d", at[DENEB_AXIS_Z], PARK_Z_FEEDRATE);
    if (retracted)
        policy_addf(policy, "G1 E%.5f F%d", at[DENEB_AXIS_E], PARK_E_FEEDRATE);
    policy_add(policy, DENEB_GCODE_WAIT_FOR_MOVES);
    if (to->extruder == DENEB_POSITIONING_RELATIVE)
        policy_add(policy, "M83");
    if (to->axes == DENEB_POSITIONING_RELATIVE)
        policy_add(policy, DENEB_GCODE_RELATIVE_MODE);
    policy_addf(policy, "G0 F%.3f", to->feedrate);
}

void deneb_motion_policy_change(deneb_motion_policy_t *policy)
{
    policy_clear(policy);
    policy_addf(policy, "G0 Z%.0f F%d", DENEB_GCODE_MAX_POSITION_Z_MM, PARK_Z_FEEDRATE);
    policy_add(policy, DENEB_GCODE_FRONT_CENTER);
    policy_add(policy, DENEB_GCODE_WAIT_FOR_MOVES);
}

void deneb_motion_policy_change_end(deneb_motion_policy_t *policy,
                                    const deneb_position_tracker_t *start, bool moving, bool loaded)
{
    policy_clear(policy);
    if (moving)
        policy_add(policy, DENEB_GCODE_STOP_MATERIAL);
    /* The way back feeds with the flow of the job, so this has to as well. */
    policy_addf(policy, "M221 S%.3f", start->flow);
    if (loaded && start->pulled_back > 0)
        policy_addf(policy, "G1 E%.5f F%d", -start->pulled_back, PARK_E_FEEDRATE);
    policy_add(policy, "M104 S0");
    policy_addf(policy, "M203 E%.3f", start->feeder_limit);
    policy_addf(policy, "G92 E%.5f", start->position[DENEB_AXIS_E]);
    policy_add(policy, DENEB_GCODE_WAIT_FOR_MOVES);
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
