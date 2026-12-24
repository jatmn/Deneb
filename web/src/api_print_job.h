/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Print job endpoint handlers. /api/v1/print_job/*
 */

#ifndef API_PRINT_JOB_H
#define API_PRINT_JOB_H

#include "api_http.h"
#include "upload_receipt.h"
#include "print_job_file.h"
#include "print_state_rules.h"
#include <sys/stat.h>

void api_print_job_get(const http_request_t *req, http_response_t *resp);
void api_print_job_state_get(const http_request_t *req, http_response_t *resp);
void api_print_job_progress_get(const http_request_t *req, http_response_t *resp);
void api_print_job_time_elapsed_get(const http_request_t *req, http_response_t *resp);
void api_print_job_time_total_get(const http_request_t *req, http_response_t *resp);
void api_print_job_name_get(const http_request_t *req, http_response_t *resp);
void api_print_job_uuid_get(const http_request_t *req, http_response_t *resp);
void api_print_job_source_get(const http_request_t *req, http_response_t *resp);
void api_print_job_datetime_started_get(const http_request_t *req, http_response_t *resp);
void api_print_job_datetime_finished_get(const http_request_t *req, http_response_t *resp);

/* M7 write endpoints */
void api_print_job_state_put(const http_request_t *req, http_response_t *resp);
void api_print_job_post(const http_request_t *req, http_response_t *resp);

typedef struct {
    deneb_print_job_upload_storage_plan_t storage;
    deneb_print_job_file_metadata_t metadata;
#ifdef DENEB_IMAGE_STORAGE
    int volume_fd; /* Borrowed from the request until after release_upload. */
    int spool_fd;
    char staged_directory[sizeof("/proc/self/fd/2147483647/.upload-XXXXXX")];
    char staged_gcode[sizeof("/proc/self/fd/2147483647/.upload-XXXXXX/job")];
#else
    char staged_directory[sizeof(DENEB_PRINT_JOB_SPOOL_DIR "/.upload-XXXXXX")];
    char staged_gcode[sizeof(DENEB_PRINT_JOB_SPOOL_DIR "/.upload-XXXXXX/job")];
#endif
    char staged_thumbnail[128];
    bool cluster_upload;
    struct cura_preview *preview;
    char job_instance_uuid[96];
    char cloud_job_id[96];
    char owner[32];
    int ufp_normalized;
    bool replaced; /* The staging name now holds the previous saved print. */
    bool reprint;
    struct stat original;
} api_print_upload_t;

/* Allocation units on a print volume that a staged file may use after the
 * 1 MiB metadata reserve (negative when the reserve is not met), and their
 * size. Nonzero if the volume cannot be measured. The upload stager and the
 * Web UI's free-space reading share this one calculation. */
int api_upload_room(int volume_fd, long long *units, unsigned long *unit);

#ifdef DENEB_IMAGE_STORAGE
#include <stdbool.h>
bool api_upload_spool_current(const api_print_upload_t *upload);
int api_upload_spool_space(const api_print_upload_t *upload, size_t bytes);
int api_upload_spool_stage(api_print_upload_t *upload);
/* Takes an open spool and leaves it locked if it found a candidate. Never
 * waits for the lock and never on the event loop. */
void api_upload_spool_reclaim(int spool);
#endif
typedef enum {
    UPLOAD_PUBLISHED = 0,
    UPLOAD_PUBLISH_FAILED = -1,
    UPLOAD_ROLLBACK_FAILED = -2
} upload_publish_result_t;
upload_publish_result_t api_upload_spool_publish(api_print_upload_t *upload);
int api_upload_spool_rollback(api_print_upload_t *upload);
bool api_upload_spool_reprint_current(const api_print_upload_t *upload);
void api_upload_spool_release(const api_print_upload_t *upload);

int api_print_job_prepare_upload(const char *boundary, const char *upload_path,
                                 api_print_upload_t *upload,
                                 http_response_t *resp,
                                 const atomic_bool *cancelled);
upload_result_t api_print_job_commit_upload(api_print_upload_t *upload,
                                  http_response_t *resp);
void api_print_job_release_upload(const api_print_upload_t *upload);
bool api_print_job_cura_preview(const char *uuid, http_response_t *resp);
int api_print_job_dispatch_action(const char *action, http_response_t *resp,
                                  const char *unknown_message);
int api_print_job_dispatch_plan(const deneb_print_action_plan_t *plan,
                                http_response_t *resp);

#endif
