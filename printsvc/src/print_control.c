/* SPDX-License-Identifier: MPL-2.0 */
#include "print_control.h"
#include "command_format.h"
#include "print_state_rules.h"

deneb_print_phase_t deneb_print_control_phase_from_state(deneb_print_state_t state)
{
    switch (state) {
        case DENEB_PRINT_STATE_MANUAL_HEATING:
            return DENEB_PRINT_PHASE_MANUAL_HEATING;
        case DENEB_PRINT_STATE_PREPARING:
            return DENEB_PRINT_PHASE_PREPARING;
        case DENEB_PRINT_STATE_PRINTING:
            return DENEB_PRINT_PHASE_PRINTING;
        case DENEB_PRINT_STATE_PAUSING:
            return DENEB_PRINT_PHASE_PAUSING;
        case DENEB_PRINT_STATE_PAUSED:
            return DENEB_PRINT_PHASE_PAUSED;
        case DENEB_PRINT_STATE_ABORTING:
            return DENEB_PRINT_PHASE_ABORTING;
        case DENEB_PRINT_STATE_COMPLETE:
            return DENEB_PRINT_PHASE_COMPLETE;
        case DENEB_PRINT_STATE_ERROR:
            return DENEB_PRINT_PHASE_ERROR;
        case DENEB_PRINT_STATE_IDLE:
        default:
            return DENEB_PRINT_PHASE_IDLE;
    }
}

deneb_print_state_t deneb_print_control_state_for_phase(deneb_print_phase_t phase)
{
    switch (phase) {
        case DENEB_PRINT_PHASE_MANUAL_HEATING:
            return DENEB_PRINT_STATE_MANUAL_HEATING;
        case DENEB_PRINT_PHASE_PREPARING:
            return DENEB_PRINT_STATE_PREPARING;
        case DENEB_PRINT_PHASE_PRINTING:
            return DENEB_PRINT_STATE_PRINTING;
        case DENEB_PRINT_PHASE_PAUSING:
            return DENEB_PRINT_STATE_PAUSING;
        case DENEB_PRINT_PHASE_PAUSED:
            return DENEB_PRINT_STATE_PAUSED;
        case DENEB_PRINT_PHASE_ABORTING:
            return DENEB_PRINT_STATE_ABORTING;
        case DENEB_PRINT_PHASE_COMPLETE:
            return DENEB_PRINT_STATE_COMPLETE;
        case DENEB_PRINT_PHASE_ERROR:
            return DENEB_PRINT_STATE_ERROR;
        case DENEB_PRINT_PHASE_IDLE:
        default:
            return DENEB_PRINT_STATE_IDLE;
    }
}

const char *deneb_print_control_phase_name(deneb_print_phase_t phase)
{
    switch (phase) {
        case DENEB_PRINT_PHASE_MANUAL_HEATING:
            return DENEB_PRINT_PHASE_NAME_HEATING;
        case DENEB_PRINT_PHASE_PREPARING:
            return DENEB_PRINT_PHASE_NAME_PRE_PRINT;
        case DENEB_PRINT_PHASE_PRINTING:
            return "printing";
        case DENEB_PRINT_PHASE_PAUSING:
            return "pausing";
        case DENEB_PRINT_PHASE_PAUSED:
            return "paused";
        case DENEB_PRINT_PHASE_ABORTING:
            return "aborting";
        case DENEB_PRINT_PHASE_COMPLETE:
            return "finished";
        case DENEB_PRINT_PHASE_ERROR:
            return "error";
        case DENEB_PRINT_PHASE_IDLE:
        default:
            return "idle";
    }
}

const char *deneb_print_control_req_for_phase(deneb_print_phase_t phase)
{
    switch (phase) {
        case DENEB_PRINT_PHASE_MANUAL_HEATING:
            return DENEB_PRINT_REQ_MANUAL_HEATING;
        case DENEB_PRINT_PHASE_PREPARING:
            return DENEB_PRINT_REQ_PREPARE;
        case DENEB_PRINT_PHASE_PRINTING:
            return DENEB_COMMAND_VERB_JOB;
        case DENEB_PRINT_PHASE_PAUSING:
            return DENEB_PRINT_REQ_PAUSING;
        case DENEB_PRINT_PHASE_PAUSED:
            return DENEB_PRINT_REQ_PAUSED;
        case DENEB_PRINT_PHASE_ABORTING:
            return DENEB_COMMAND_VERB_ABORT;
        case DENEB_PRINT_PHASE_COMPLETE:
            return DENEB_PRINT_REQ_COMPLETE;
        case DENEB_PRINT_PHASE_ERROR:
            return DENEB_PRINT_REQ_ERROR;
        case DENEB_PRINT_PHASE_IDLE:
        default:
            return DENEB_PRINT_REQ_IDLE;
    }
}

int deneb_print_control_phase_active(deneb_print_phase_t phase)
{
    return phase == DENEB_PRINT_PHASE_PREPARING ||
           phase == DENEB_PRINT_PHASE_PRINTING ||
           phase == DENEB_PRINT_PHASE_PAUSING ||
           phase == DENEB_PRINT_PHASE_PAUSED ||
           phase == DENEB_PRINT_PHASE_ABORTING;
}

int deneb_print_control_phase_stop_allowed(deneb_print_phase_t phase)
{
    return phase == DENEB_PRINT_PHASE_MANUAL_HEATING ||
           phase == DENEB_PRINT_PHASE_PREPARING ||
           phase == DENEB_PRINT_PHASE_PRINTING ||
           phase == DENEB_PRINT_PHASE_PAUSING ||
           phase == DENEB_PRINT_PHASE_PAUSED;
}

const char *deneb_print_control_action_command(deneb_print_action_t action)
{
    switch (action) {
        case DENEB_PRINT_ACTION_PAUSE:
            return DENEB_COMMAND_VERB_PAUSE;
        case DENEB_PRINT_ACTION_RESUME:
            return DENEB_COMMAND_VERB_RESUME;
        case DENEB_PRINT_ACTION_ABORT:
            return DENEB_COMMAND_VERB_ABORT;
        case DENEB_PRINT_ACTION_START:
            return DENEB_COMMAND_VERB_JOB;
        case DENEB_PRINT_ACTION_NONE:
        default:
            return "";
    }
}
