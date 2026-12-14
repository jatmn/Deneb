/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_PENDING_JOB_REGISTRATION_H
#define DENEB_PRINTSVC_PENDING_JOB_REGISTRATION_H

#include "pending_job.h"
#include "print_job_file.h"

typedef struct {
    deneb_pending_job_t job;
    deneb_start_attempt_t attempt;
    int change_count;
    int should_start_immediately;
    int failure_status_code;
    char failure_message[256];
} deneb_pending_job_registration_t;

typedef struct {
    void *ctx;
    int (*start_allowed)(void *ctx);
    int (*send_job)(void *ctx, const deneb_print_job_start_plan_t *plan);
} deneb_pending_job_registration_dispatch_ops_t;

void deneb_pending_job_registration_init(
    deneb_pending_job_registration_t *registration);
/* The path identifies the published job. Only meta supplies file contents. */
int deneb_pending_job_registration_from_metadata(
    const char *path,
    const deneb_print_job_file_metadata_t *meta,
    const char *source,
    const char *uuid,
    const char *cloud_job_id,
    long long tracker_seed,
    deneb_pending_job_registration_t *registration);
int deneb_pending_job_registration_prepare(
    const char *path,
    const char *source,
    const char *uuid,
    const char *cloud_job_id,
    long long tracker_seed,
    deneb_pending_job_registration_t *registration);
/* Close a nonnegative start_lock after the immediate dispatch returns. */
int deneb_pending_job_registration_write_default(
    deneb_pending_job_registration_t *registration, int *start_lock);
int deneb_pending_job_registration_dispatch_start(
    const deneb_pending_job_registration_t *registration,
    const deneb_pending_job_registration_dispatch_ops_t *ops);

#endif
