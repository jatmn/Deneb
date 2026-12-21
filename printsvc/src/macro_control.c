/* SPDX-License-Identifier: MPL-2.0 */
#include "macro_control.h"
#include "command_reply.h"
#include "gcode_control.h"
#include "macro_registry.h"
#include "manual_request.h"
#include "material_workflow.h"
#include "buildplate_level.h"

#include <string.h>

/* Single dispatch loop. Retire the token before checking the rest of the
 * request so a retry cannot become admissible when the machine changes. */
static uint64_t consume_request(deneb_print_service_t *svc, const deneb_command_t *cmd)
{
    char token[24];
    if (deneb_command_extract_json_string(cmd->payload, "request", token, sizeof(token)))
        return 0;
    uint64_t request = deneb_manual_id_parse(token);
    uint64_t now = deneb_manual_request_now();
    if (!svc->last_ui_request || request <= svc->last_ui_request ||
        request > now || now - request >= UINT64_C(5000000000))
        return 0;
    svc->last_ui_request = request;
    return request;
}

/* Resolve the sequence at admission, even if the touchscreen still has a
 * cached publication from before a job, another manual move or a restart. */
static int level_admission(deneb_print_service_t *svc,
                           const deneb_command_t *cmd, unsigned *next, uint64_t *request)
{
    *next = 0;
    for (unsigned i = 0; i <= DENEB_BUILDPLATE_LEVEL_STEP_FINISH; ++i) {
        deneb_buildplate_level_plan_t plan;
        if (deneb_buildplate_level_plan_step(i, &plan))
            return -1;
        if (strcmp(cmd->macro, plan.macro))
            continue;
        char expected[128];
        *request = consume_request(svc, cmd);
        /* Recheck every point after consuming the request. The panel's last
         * status may predate a print or a restored occupancy marker. */
        if (!*request || svc->status.plate_id || svc->plate_restore_failed ||
            deneb_gcode_control_heater_targets_active(svc) ||
            (i && (svc->next_level_step != i ||
                   svc->status.manual_state != DENEB_MANUAL_COMPLETE ||
                   deneb_gcode_control_manual_expired(svc))) ||
            deneb_buildplate_level_payload(i, i ? svc->status.manual_id : 0,
                                            *request, expected, sizeof(expected)) ||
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
    uint64_t request = 0;
    if (!strcmp(cmd->macro, DENEB_MATERIAL_MACRO)) {
        request = consume_request(svc, cmd);
        if (!request) {
            deneb_command_reply_error(reply, reply_sz, "invalid material request");
            return -1;
        }
        return deneb_gcode_control_material(svc, cmd, request, reply, reply_sz);
    }
    unsigned next;
    if (level_admission(svc, cmd, &next, &request) != 0) {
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
    int rc = deneb_gcode_control_run_file_scoped(svc, path, request, reply, reply_sz);
    if (rc == 0)
        svc->next_level_step = next;
    return rc;
}
