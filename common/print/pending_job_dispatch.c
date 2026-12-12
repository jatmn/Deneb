/* SPDX-License-Identifier: MPL-2.0 */
#include "pending_job_dispatch.h"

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

    return ops->send_job(ops->ctx, &start_plan);
}

static int dispatch(
    const char *pending_path,
    deneb_pending_job_file_t *uncleared_start,
    const deneb_pending_job_file_t *shown,
    const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops)
{
    deneb_pending_job_file_t job;
    deneb_pending_job_action_plan_t pending_plan;
    const char *path = pending_path && pending_path[0] ?
        pending_path : DENEB_PENDING_JOB_PATH;

    if (!ops || !ops->send_abort || !ops->send_job)
        return -1;

    int fd = deneb_pending_job_file_lock(path);
    if (fd < 0)
        return -1;
    int loaded = deneb_pending_job_file_load(path, &job);
    close(fd);
    if (shown && (loaded != 0 || !deneb_pending_job_file_has_conflict(&job) ||
                  !deneb_pending_job_file_matches(&job, shown)))
        return DENEB_PENDING_CONFLICT_STALE;
    if (loaded != 0 ||
        deneb_pending_job_file_plan_action(&job, instruction, &pending_plan) != 0)
        return -1;

    if (pending_plan.kind == DENEB_PENDING_JOB_ACTION_ABORT) {
        if (ops->send_abort(ops->ctx) != 0)
            return -1;
    } else if (pending_plan.kind == DENEB_PENDING_JOB_ACTION_START) {
        /* Status may still say idle after the backend accepted the job. */
        if (deneb_pending_job_file_matches(uncleared_start, &job))
            return DENEB_PENDING_CONFLICT_CLEANUP_FAILED;
        if (dispatch_start(&pending_plan, ops) != 0)
            return -1;
    } else {
        return -1;
    }

    /* Never hold the metadata lock across a backend call. */
    int result = deneb_pending_job_file_finish_action(path, &job, &pending_plan);
    /* The command was accepted. Do not offer to repeat it on cleanup failure. */
    if (result < 0) {
        if (uncleared_start && pending_plan.kind == DENEB_PENDING_JOB_ACTION_START)
            *uncleared_start = job;
        return DENEB_PENDING_CONFLICT_CLEANUP_FAILED;
    }
    return 0;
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

int deneb_pending_job_dispatch_from_path(
    const char *pending_path,
    const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops)
{
    return dispatch(pending_path, NULL, NULL, instruction, ops);
}

int deneb_pending_job_dispatch_default(
    const char *instruction,
    const deneb_pending_job_dispatch_ops_t *ops,
    deneb_pending_job_file_t *uncleared_start)
{
    return dispatch(DENEB_PENDING_JOB_PATH, uncleared_start, NULL, instruction, ops);
}
