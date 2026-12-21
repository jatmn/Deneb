/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINT_JOB_REVIEW_H
#define DENEB_PRINT_JOB_REVIEW_H

#include "print_job_file.h"
#include "sha256.h"
#include <sys/stat.h>

/* A saved upload is a single leaf below the approved volume. */
#define DENEB_SAVED_JOB_PREFIX DENEB_PRINT_JOB_SPOOL_DIR "/"
const char *deneb_print_job_saved_name(const char *path);
int deneb_print_job_open_at(int root, const char *relative, int flags);

/* Both the preview and admission hash this identity followed by the
 * metadata window and its one lookahead byte. */
#define DENEB_REVIEW_BYTES (DENEB_METADATA_SCAN_LIMIT + 1U)
int deneb_print_job_review_init(deneb_sha256_t *sha, const struct stat *identity);
int deneb_print_job_identity_current(int fd, const struct stat *original);

/* Leaves the stream offset unchanged. The token covers file identity and
 * the bounded review window, not G-code beyond the metadata scanner. */
int deneb_print_job_review(int fd, deneb_print_job_file_metadata_t *meta,
                           char token[65]);
/* Also check the optional time at the end of the file, for display only.
 * Same token window and offset guarantee. Use off the UI thread. */
int deneb_print_job_review_worker(int fd, deneb_print_job_file_metadata_t *meta,
                                  char token[65]);

#endif
