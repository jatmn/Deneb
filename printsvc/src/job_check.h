/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_JOB_CHECK_H
#define DENEB_PRINTSVC_JOB_CHECK_H

#include "service.h"
#include "print_job_file.h"

typedef struct {
    int seconds;
    deneb_pending_job_key_t upload;
    /* On success the caller must publish or discard this optional stage. */
    char thumbnail[sizeof(DENEB_ACTIVE_THUMB_PATH ".XXXXXX")];
} deneb_job_check_result_t;

/* 1 waiting, 0 transferred the verified stream and lease, -1 failed. */
int deneb_job_check_begin(deneb_print_service_t *svc, const deneb_command_t *cmd,
                          deneb_job_check_result_t *result);
int deneb_job_check_poll(deneb_print_service_t *svc, deneb_job_check_result_t *result);
void deneb_job_check_cancel(deneb_print_service_t *svc);

#endif
