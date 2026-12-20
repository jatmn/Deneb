/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_PENDING_JOB_DISPATCH_H
#define DENEB_COMMON_PENDING_JOB_DISPATCH_H

#include "command_format.h"
#include "print_job_file.h"
#include "pending_job_file.h"

typedef struct {
    void *ctx;
    int (*start_allowed)(void *ctx);
    /* A waiting job is cancelled by confirming idle under the queue lock.
     * Return -1 on a lost read-only reply so the cancellation can be retried. */
    int (*send_abort)(void *ctx);
    /* A lost JOB reply must propagate DENEB_COMMAND_UNCONFIRMED. */
    int (*send_job)(void *ctx, const deneb_print_job_start_plan_t *plan);
} deneb_pending_job_dispatch_ops_t;

/* A stale prompt must be dismissed without issuing an instruction. */
#define DENEB_PENDING_CONFLICT_STALE DENEB_COMMAND_STALE
/* Accepted by the backend. Do not repeat the command on a cleanup error. */
#define DENEB_PENDING_CONFLICT_CLEANUP_FAILED (-3)
int deneb_pending_job_dispatch_conflict(
    const deneb_pending_job_file_t *shown,
    const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops);

int deneb_pending_job_dispatch_uuid(
    const char *uuid, const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops);
int deneb_pending_job_dispatch_default(
    const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops);
int deneb_pending_job_dispatch_from_path(
    const char *pending_path,
    const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops);

#endif
