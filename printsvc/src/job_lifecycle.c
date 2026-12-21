/* SPDX-License-Identifier: MPL-2.0 */
#include "job_lifecycle.h"
#include "error_map.h"
#include "print_control.h"
#include "print_job_file.h"
#include "print_state_rules.h"
#include "manual_request.h"

#include <stdio.h>

static void set_phase(deneb_status_t *status, deneb_print_phase_t phase)
{
    status->state = deneb_print_control_state_for_phase(phase);
    snprintf(status->req, sizeof(status->req), "%s",
             deneb_print_control_req_for_phase(phase));
}

void deneb_job_lifecycle_start(deneb_status_t *status,
                               const char *file,
                               const char *source,
                               const char *uuid,
                               const char *cloud_job_id,
                               float bed_target,
                               float head_target)
{
    if (!status)
        return;

    set_phase(status, DENEB_PRINT_PHASE_PREPARING);
    /* A large job can publish several frames before its check completes. */
    status->job_warning[0] = '\0';
    status->job_material[0] = '\0';
    status->fault = false;
    deneb_error_clear(&status->error);
    snprintf(status->file, sizeof(status->file), "%s",
             file && file[0] ? file : DENEB_PRINT_NONE_VALUE);
    snprintf(status->source, sizeof(status->source), "%s",
             source && source[0] ? source : DENEB_PRINT_USB_JOB_SOURCE);
    snprintf(status->uuid, sizeof(status->uuid), "%s", uuid ? uuid : "");
    status->job_run = deneb_manual_request_now();
    snprintf(status->cloud_job_id, sizeof(status->cloud_job_id), "%s",
             cloud_job_id ? cloud_job_id : "");
    if (bed_target > 0.0f)
        status->bed_t_set = bed_target;
    if (head_target > 0.0f)
        status->head_t_set = head_target;
    status->time_total = 0;
    status->time_left = 0;
}

void deneb_job_lifecycle_streaming(deneb_status_t *status)
{
    if (!status)
        return;
    set_phase(status, DENEB_PRINT_PHASE_PRINTING);
}

static void release_job(deneb_status_t *status)
{
    if (status->plate_id && deneb_print_is_job_uuid(status->uuid))
        snprintf(status->plate_job_uuid, sizeof(status->plate_job_uuid),
                 "%.36s", status->uuid);
    deneb_print_job_file_clear_active_thumbnail();
    snprintf(status->file, sizeof(status->file), "%s", DENEB_PRINT_NONE_VALUE);
    status->source[0] = '\0';
    status->uuid[0] = '\0';
    status->job_run = 0;
    status->cloud_job_id[0] = '\0';
    status->bed_t_set = 0.0f;
    status->head_t_set = 0.0f;
}

void deneb_job_lifecycle_complete(deneb_status_t *status)
{
    if (!status)
        return;
    set_phase(status, DENEB_PRINT_PHASE_COMPLETE);
    release_job(status);
}

void deneb_job_lifecycle_aborting(deneb_status_t *status)
{
    if (!status)
        return;
    set_phase(status, DENEB_PRINT_PHASE_ABORTING);
}

void deneb_job_lifecycle_abort(deneb_status_t *status)
{
    if (!status)
        return;

    set_phase(status, DENEB_PRINT_PHASE_IDLE);
    release_job(status);
    status->fault = false;
    deneb_error_clear(&status->error);
    status->time_total = 0;
    status->time_left = 0;
}

void deneb_job_lifecycle_error(deneb_status_t *status, deneb_error_t error)
{
    if (!status)
        return;

    set_phase(status, DENEB_PRINT_PHASE_ERROR);
    status->fault = true;
    status->error = error;
}
