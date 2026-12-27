/* SPDX-License-Identifier: MPL-2.0 */
#include "pending_job_registration.h"

#include "print_job_file.h"
#include "print_profile.h"
#include "print_state_rules.h"

#include <stdio.h>
#include <string.h>

void deneb_pending_job_registration_init(
    deneb_pending_job_registration_t *registration)
{
    if (!registration)
        return;
    memset(registration, 0, sizeof(*registration));
}

int deneb_pending_job_registration_prepare(
    const char *path,
    const char *source,
    const char *uuid,
    const char *cloud_job_id,
    long long tracker_seed,
    deneb_pending_job_registration_t *registration)
{
    deneb_print_job_file_metadata_t meta;
    if (!path || !*path || !registration)
        return -1;
    deneb_print_job_file_metadata_init(&meta);
    if (deneb_print_job_file_metadata_load(path, &meta) < 0) {
        deneb_pending_job_registration_init(registration);
        return -1;
    }
    return deneb_pending_job_registration_from_metadata(
        path, &meta, source, uuid, cloud_job_id, tracker_seed, registration);
}

static void registration_nozzle_id(const char *size, char *out, size_t cap)
{
    char normalized[24];
    /* Keep an unsupported diameter for the warning instead of substituting 0.4. */
    if (!deneb_print_profile_normalize_nozzle_size(size, normalized, sizeof(normalized)))
        size = normalized;
    deneb_print_profile_normalize_nozzle_id(size, out, cap);
}

int deneb_pending_job_registration_from_metadata(
    const char *path,
    const deneb_print_job_file_metadata_t *meta,
    const char *source,
    const char *uuid,
    const char *cloud_job_id,
    long long tracker_seed,
    deneb_pending_job_registration_t *registration)
{
    char loaded_guid[64];
    char loaded_nozzle[24];
    char target_guid[64];
    char target_nozzle[24];
    char loaded_name[DENEB_PRINT_PROFILE_FULL_NAME];
    char target_name[DENEB_PRINT_PROFILE_FULL_NAME];
    char target_type[40];
    deneb_material_record_t target;
    char bv_error[256];
    deneb_print_profile_materials_t materials;

    if (!path || !*path || !meta || !registration)
        return -1;

    deneb_pending_job_registration_init(registration);

    deneb_print_profile_read_materials(&materials);
    snprintf(loaded_guid, sizeof(loaded_guid), "%s", materials.confirmed);
    deneb_print_profile_read_loaded_nozzle_size(loaded_nozzle,
                                                sizeof(loaded_nozzle));

    /* A file that names no material prints with the selected one. */
    if (meta->material_guid[0])
        snprintf(target_guid, sizeof(target_guid), "%s", meta->material_guid);
    else
        snprintf(target_guid, sizeof(target_guid), "%s", materials.selected);
    bv_error[0] = '\0';
    if (deneb_print_job_file_check_build_volume(meta, bv_error, sizeof(bv_error)) < 0) {
        fprintf(stderr, "deneb-printsvc: build volume validation failed: %s\n",
                bv_error);
        registration->failure_status_code = 422;
        snprintf(registration->failure_message,
                 sizeof(registration->failure_message), "%s",
                 bv_error[0] ? bv_error : "Invalid print job metadata");
        return -1;
    }

    registration_nozzle_id(meta->nozzle_size[0] ? meta->nozzle_size : loaded_nozzle,
                           target_nozzle, sizeof(target_nozzle));
    registration_nozzle_id(loaded_nozzle, loaded_nozzle, sizeof(loaded_nozzle));
    /* The type alone does not tell a black PLA from a white one. */
    if (deneb_print_profile_material_full_name(loaded_guid, loaded_name, sizeof(loaded_name)))
        snprintf(loaded_name, sizeof(loaded_name), "Unknown");
    deneb_print_profile_material_name_from_guid(target_guid, target_type, sizeof(target_type));
    if (deneb_print_profile_material_full_name(target_guid, target_name, sizeof(target_name)))
        snprintf(target_name, sizeof(target_name), "Unknown");
    deneb_print_profile_material_details(target_guid, &target);

    deneb_pending_job_init(&registration->job, path);
    registration->job.tracker = (int)(tracker_seed & 0x7fffffff);
    snprintf(registration->job.source, sizeof(registration->job.source), "%s",
             deneb_print_job_source_or_default(source));
    snprintf(registration->job.uuid, sizeof(registration->job.uuid), "%s",
             deneb_print_job_uuid_or_default(uuid));
    snprintf(registration->job.cloud_job_id,
             sizeof(registration->job.cloud_job_id), "%s",
             cloud_job_id ? cloud_job_id : "");
    snprintf(registration->job.material_guid,
             sizeof(registration->job.material_guid), "%s", target_guid);
    snprintf(registration->job.origin_material_guid,
             sizeof(registration->job.origin_material_guid), "%s",
             loaded_guid);
    snprintf(registration->job.origin_material_name,
             sizeof(registration->job.origin_material_name), "%s",
             loaded_name);
    snprintf(registration->job.target_material_name,
             sizeof(registration->job.target_material_name), "%s",
             target_name);
    snprintf(registration->job.material_brand,
             sizeof(registration->job.material_brand), "%s", target.brand);
    snprintf(registration->job.material_type,
             sizeof(registration->job.material_type), "%s", target_type);
    snprintf(registration->job.material_color,
             sizeof(registration->job.material_color), "%s", target.color);
    snprintf(registration->job.nozzle_id,
             sizeof(registration->job.nozzle_id), "%s", target_nozzle);
    snprintf(registration->job.origin_nozzle_id,
             sizeof(registration->job.origin_nozzle_id), "%s",
             loaded_nozzle);

    registration->job.material_change_required =
        meta->material_guid[0] && !deneb_print_profile_same_material(loaded_guid, target_guid);
    registration->job.print_core_change_required =
        loaded_nozzle[0] && target_nozzle[0] &&
        strcmp(loaded_nozzle, target_nozzle) != 0;

    registration->change_count =
        deneb_pending_job_change_count(&registration->job);
    registration->should_start_immediately =
        registration->change_count == 0;
    return 0;
}

int deneb_pending_job_registration_write_default(
    deneb_pending_job_registration_t *registration, int *start_lock)
{
    if (!registration || !start_lock)
        return -1;
    *start_lock = -1;
    if (registration->should_start_immediately)
        return deneb_pending_job_publish_start(&registration->job, start_lock,
                                               &registration->attempt);
    return deneb_pending_job_write_default(&registration->job);
}

int deneb_pending_job_registration_dispatch_start(
    const deneb_pending_job_registration_t *registration,
    const deneb_pending_job_registration_dispatch_ops_t *ops)
{
    deneb_print_job_start_plan_t plan;

    if (!registration)
        return -1;

    if (!registration->should_start_immediately)
        return 0;

    if (!ops || !ops->start_allowed || !ops->send_job)
        return -1;

    if (!ops->start_allowed(ops->ctx))
        return -1;

    if (deneb_print_job_start_plan_prepare(
            registration->job.path,
            registration->job.source,
            registration->job.uuid,
            registration->job.cloud_job_id,
            0.0f,
            0.0f,
            &plan) < 0)
        return -1;

    if (!registration->attempt.high)
        return -1;
    plan.tracker = registration->job.tracker;
    plan.attempt = registration->attempt;
    return ops->send_job(ops->ctx, &plan);
}
