/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_JOB_CHECK_H
#define DENEB_PRINTSVC_JOB_CHECK_H

#include "service.h"
#include "print_job_file.h"

typedef struct {
    int seconds;
    char material[40];
    /* First command outside the reviewed set, if any. Admission warns. */
    char warning[128];
    /* On success the caller must publish or discard this optional stage. */
    char thumbnail[sizeof(DENEB_ACTIVE_THUMB_PATH ".XXXXXX")];
} deneb_job_check_result_t;

/* Begin can refuse before launching a worker. A refused Continue is retryable.
 * Otherwise 1 waits, 0 transfers the verified stream and lease, -1 rejects. */
enum { DENEB_JOB_CHECK_REFUSED = -2 };
int deneb_job_check_begin(deneb_print_service_t *svc, const deneb_command_t *cmd,
                          deneb_job_check_result_t *result);
int deneb_job_check_poll(deneb_print_service_t *svc, deneb_job_check_result_t *result);
void deneb_job_check_cancel(deneb_print_service_t *svc);

#endif
