/* SPDX-License-Identifier: MPL-2.0 */
#include "pending_job_dispatch.h"
#include "print_state_rules.h"
#include "settings_store.h"

#include <string.h>
#include <unistd.h>

static int dispatch_start(const deneb_pending_job_action_plan_t *pending_plan,
                          const deneb_pending_job_dispatch_ops_t *ops)
{
    deneb_print_job_start_plan_t start_plan;

    if (!ops || !ops->start_allowed || !ops->send_job ||
        !ops->start_allowed(ops->ctx))
        return -1;

    if (deneb_print_job_start_plan_prepare(
            pending_plan->path, pending_plan->source, pending_plan->uuid,
            pending_plan->cloud_job_id, 0.0f, 0.0f, &start_plan) < 0)
        return -1;

    start_plan.tracker = pending_plan->tracker;
    start_plan.attempt = pending_plan->attempt;
    return ops->send_job(ops->ctx, &start_plan);
}

static int dispatch_locked(
    int fd,
    const char *path,
    const char *uuid,
    const deneb_pending_job_file_t *shown,
    const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops)
{
    deneb_pending_job_file_t job;
    deneb_pending_job_action_plan_t plan;
    int loaded = deneb_pending_job_file_load(path, &job);
    if (uuid && (loaded != 0 || strcmp(job.uuid, uuid)))
        return DENEB_COMMAND_STALE;
    if (shown && (loaded != 0 || !deneb_pending_job_file_has_conflict(&job) ||
                  !deneb_pending_job_file_matches(&job, shown)))
        return DENEB_PENDING_CONFLICT_STALE;
    if (loaded != 0 || deneb_pending_job_file_plan_action(&job, instruction, &plan) != 0)
        return -1;

    int claim = deneb_pending_job_file_claim(fd, &plan);
    if (claim != 0)
        return claim > 0 ? DENEB_COMMAND_UNCONFIRMED : -1;

    int rc = plan.kind == DENEB_PENDING_JOB_ACTION_ABORT ?
        ops->send_abort(ops->ctx) : dispatch_start(&plan, ops);
    /* A lost reply may follow a committed command. Keep both the record
     * and its claim so neither client can automatically repeat it. */
    if (rc == DENEB_COMMAND_UNCONFIRMED)
        return rc;
    if (rc != 0) {
        deneb_pending_job_file_release_claim(fd, &plan);
        return rc == DENEB_COMMAND_STALE ? rc : -1;
    }

    /* Every client comes here to continue, so one answer is enough. */
    if (plan.kind == DENEB_PENDING_JOB_ACTION_START && job.material.required)
        deneb_settings_confirm_material(job.material.target_id);

    /* A committed claim survives both a failed cleanup and a client restart. */
    if (deneb_pending_job_file_finish_locked(path, &job, &plan) != 0)
        return DENEB_PENDING_CONFLICT_CLEANUP_FAILED;
    if (plan.clear_after_success && ftruncate(fd, 0) != 0)
        return DENEB_PENDING_CONFLICT_CLEANUP_FAILED;
    return 0;
}

static int dispatch(
    const char *path,
    const char *uuid,
    const deneb_pending_job_file_t *shown,
    const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops)
{
    if (!ops || !ops->send_abort || !ops->send_job)
        return -1;

    /* Claim from validation through the bounded RPC and cleanup. All other
     * queue writers and dispatchers take this same nonblocking lock. */
    int fd = deneb_pending_job_file_lock(path);
    if (fd < 0)
        return -1;
    int rc = dispatch_locked(fd, path, uuid, shown, instruction, ops);
    close(fd);
    return rc;
}

int deneb_pending_job_dispatch_conflict(
    const deneb_pending_job_file_t *shown,
    const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops)
{
    if (!shown)
        return DENEB_PENDING_CONFLICT_STALE;
    return dispatch(DENEB_PENDING_JOB_PATH, NULL, shown, instruction, ops);
}

int deneb_pending_job_dispatch_uuid(
    const char *uuid, const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops)
{
    if (!deneb_print_is_job_uuid(uuid))
        return DENEB_COMMAND_STALE;
    return dispatch(DENEB_PENDING_JOB_PATH, uuid, NULL, instruction, ops);
}

int deneb_pending_job_dispatch_from_path(
    const char *pending_path,
    const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops)
{
    return dispatch(pending_path && *pending_path ? pending_path : DENEB_PENDING_JOB_PATH,
                    NULL, NULL, instruction, ops);
}

int deneb_pending_job_dispatch_default(
    const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops)
{
    return dispatch(DENEB_PENDING_JOB_PATH, NULL, NULL, instruction, ops);
}
