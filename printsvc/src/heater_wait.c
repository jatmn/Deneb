/* SPDX-License-Identifier: MPL-2.0 */
#include "heater_wait.h"
#include "print_control.h"
#include "print_state_rules.h"

#include <stdio.h>
#include <string.h>

void deneb_heater_wait_init(deneb_heater_wait_t *wait)
{
    memset(wait, 0, sizeof(*wait));
    wait->tolerance = 1.0f;
}

void deneb_heater_wait_start(deneb_heater_wait_t *wait, float bed_target,
                             float head_target, float tolerance)
{
    if (!wait)
        return;

    wait->bed_target = bed_target;
    wait->head_target = head_target;
    wait->tolerance = tolerance > 0.0f ? tolerance : 1.0f;
    wait->wait_bed = bed_target > 0.0f;
    wait->wait_head = head_target > 0.0f;
    wait->active = (bed_target > 0.0f || head_target > 0.0f);
    wait->bed_ms = wait->head_ms = wait->counted_at_ms = 0;
}

void deneb_heater_wait_start_bed(deneb_heater_wait_t *wait, float bed_target,
                                 float tolerance)
{
    deneb_heater_wait_start(wait, bed_target, 0.0f, tolerance);
}

void deneb_heater_wait_start_head(deneb_heater_wait_t *wait, float head_target,
                                  float tolerance)
{
    deneb_heater_wait_start(wait, 0.0f, head_target, tolerance);
}

bool deneb_heater_wait_bed_ready(const deneb_heater_wait_t *wait,
                                 const deneb_status_t *status)
{
    return !wait->active || !wait->wait_bed ||
           deneb_print_temp_target_ready(status->bed_t_cur, wait->bed_target,
                                         wait->tolerance);
}

int deneb_heater_wait_ready(const deneb_heater_wait_t *wait,
                            const deneb_status_t *status)
{
    if (!wait || !status || !wait->active)
        return 1;

    return deneb_heater_wait_bed_ready(wait, status) &&
           (!wait->wait_head ||
            deneb_print_temp_target_ready(status->head_t_cur, wait->head_target,
                                          wait->tolerance));
}

deneb_error_t deneb_heater_late_error(bool bed, float target, int minutes)
{
    char detail[96];
    snprintf(detail, sizeof(detail), "%s did not reach %.0f C within %d minutes",
             bed ? "build plate" : "nozzle", (double)target, minutes);
    return deneb_error_make(bed ? DENEB_ERROR_BED_TIMEOUT : DENEB_ERROR_NOZZLE_TIMEOUT, detail);
}

deneb_error_t deneb_heater_wait_count(deneb_heater_wait_t *wait,
                                      const deneb_status_t *status,
                                      long long now_ms)
{
    if (deneb_heater_wait_ready(wait, status))
        return deneb_error_make(DENEB_ERROR_NONE, "");

    bool bed = !deneb_heater_wait_bed_ready(wait, status);
    long long *spent = bed ? &wait->bed_ms : &wait->head_ms;
    int limit = bed ? DENEB_HEAT_LIMIT_BED_MINUTES : DENEB_HEAT_LIMIT_NOZZLE_MINUTES;
    if (wait->counted_at_ms > 0 && now_ms > wait->counted_at_ms)
        *spent += now_ms - wait->counted_at_ms;
    wait->counted_at_ms = now_ms;
    if (*spent < limit * 60000LL)
        return deneb_error_make(DENEB_ERROR_NONE, "");
    return deneb_heater_late_error(bed, bed ? wait->bed_target : wait->head_target, limit);
}

void deneb_heater_wait_apply_status(const deneb_heater_wait_t *wait,
                                    deneb_status_t *status)
{
    if (!wait || !status || !wait->active || status->fault ||
        status->state == DENEB_PRINT_STATE_ERROR)
        return;

    if (status->manual_state == DENEB_MANUAL_RUNNING) {
        status->state = DENEB_PRINT_STATE_MANUAL_HEATING;
        snprintf(status->req, sizeof(status->req), "%s", DENEB_PRINT_REQ_MANUAL_HEATING);
    } else {
        status->state = DENEB_PRINT_STATE_PREPARING;
    }
    if (wait->wait_bed)
        status->bed_t_set = wait->bed_target;
    if (wait->wait_head)
        status->head_t_set = wait->head_target;
    if (!status->req[0])
        snprintf(status->req, sizeof(status->req), "%s",
                 deneb_print_control_req_for_phase(DENEB_PRINT_PHASE_PREPARING));
}
