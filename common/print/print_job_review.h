/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINT_JOB_REVIEW_H
#define DENEB_PRINT_JOB_REVIEW_H

#include "print_job_file.h"

/* Leaves the stream offset unchanged. The token covers file identity and
 * the bounded review window, not G-code beyond the metadata scanner. */
int deneb_print_job_review(int fd, deneb_print_job_file_metadata_t *meta,
                           char token[65]);

#endif
