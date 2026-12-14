/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_PENDING_JOB_H
#define DENEB_PRINTSVC_PENDING_JOB_H

#include "start_attempt.h"
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char path[256];
    char name[128];
    char uuid[64];
    char source[32];
    char cloud_job_id[96];
    char owner[32];
    char machine_variant[64];
    char machine_family[64];
    char material_guid[64];
    char origin_material_guid[64];
    char origin_material_name[64];
    char target_material_name[64];
    char material_brand[32];
    char material_type[32];
    char material_color[16];
    char nozzle_id[24];
    char origin_nozzle_id[24];
    int tracker;
    int material_change_required;
    int print_core_change_required;
} deneb_pending_job_t;

void deneb_pending_job_init(deneb_pending_job_t *job, const char *path);
int deneb_pending_job_change_count(const deneb_pending_job_t *job);
int deneb_pending_job_serialize(const deneb_pending_job_t *job,
                                char *out, size_t out_sz);
/* A failure after publication returns DENEB_COMMAND_UNCONFIRMED. */
int deneb_pending_job_write_file(const deneb_pending_job_t *job,
                                 const char *path);
/* On success the caller holds the queue lock through dispatch. */
int deneb_pending_job_publish_start(const deneb_pending_job_t *job, int *start_lock,
                                    deneb_start_attempt_t *attempt);
int deneb_pending_job_write_default(const deneb_pending_job_t *job);

#endif
