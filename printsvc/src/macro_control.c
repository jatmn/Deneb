/* SPDX-License-Identifier: MPL-2.0 */
#include "macro_control.h"
#include "command_reply.h"
#include "gcode_control.h"
#include "macro_registry.h"
#include "material_workflow.h"
#include "buildplate_level.h"

#include <string.h>

/* Resolve the sequence at admission, even if the touchscreen still has a
 * cached publication from before a job, another manual move or a restart. */
static int level_admission(const deneb_print_service_t *svc,
                           const deneb_command_t *cmd, unsigned *next)
{
    *next = 0;
    for (unsigned i = 0; i <= DENEB_BUILDPLATE_LEVEL_STEP_FINISH; ++i) {
        deneb_buildplate_level_plan_t plan;
        if (deneb_buildplate_level_plan_step(i, &plan))
            return -1;
        if (strcmp(cmd->macro, plan.macro))
            continue;
        char expected[128];
        if (deneb_gcode_control_heater_targets_active(svc) ||
            (i && (svc->next_level_step != i ||
                   svc->status.manual_state != DENEB_MANUAL_COMPLETE ||
                   deneb_gcode_control_manual_expired(svc))) ||
            deneb_buildplate_level_payload(i, i ? svc->status.manual_id : 0,
                                            expected, sizeof(expected)) ||
            strcmp(cmd->payload, expected))
            return -1;
        if (i != DENEB_BUILDPLATE_LEVEL_STEP_FINISH)
            *next = i + 1;
        break;
    }
    return 0;
}

int deneb_macro_control_run(deneb_print_service_t *svc,
                            const deneb_command_t *cmd,
                            char *reply, size_t reply_sz)
{
    char path[256];
    if (!svc || !cmd || !reply || !reply_sz)
        return -1;
    if (!strcmp(cmd->macro, DENEB_MATERIAL_MACRO))
        return deneb_gcode_control_material(svc, cmd, reply, reply_sz);
    unsigned next;
    if (level_admission(svc, cmd, &next) != 0) {
        deneb_command_reply_error(reply, reply_sz, "leveling step unavailable");
        return -1;
    }
    if (deneb_macro_resolve(cmd->macro, path, sizeof(path)) != 0) {
        svc->status.error = deneb_error_make(DENEB_ERROR_COMMAND, "macro failed");
        deneb_command_reply_error(reply, reply_sz, "macro failed");
        return -1;
    }
    /* Admission only. The main poll loop owns execution and remains available
     * to receive ABORT while motion or a heater wait is outstanding. */
    int rc = deneb_gcode_control_run_file(svc, path, reply, reply_sz);
    if (rc == 0)
        svc->next_level_step = next;
    return rc;
}
