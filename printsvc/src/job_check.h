/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_JOB_CHECK_H
#define DENEB_PRINTSVC_JOB_CHECK_H

#include "service.h"

/* 1 waiting, 0 transferred the verified stream and lease, -1 failed. */
int deneb_job_check_begin(deneb_print_service_t *svc, const deneb_command_t *cmd,
                          int *seconds);
int deneb_job_check_poll(deneb_print_service_t *svc, int *seconds);
void deneb_job_check_cancel(deneb_print_service_t *svc);

#endif
