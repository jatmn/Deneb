/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_PENDING_JOB_FILE_H
#define DENEB_COMMON_PENDING_JOB_FILE_H

#include "print_profile.h"
#include "start_attempt.h"
#include <stddef.h>
#include <stdint.h>

#ifndef DENEB_PENDING_JOB_PATH
#define DENEB_PENDING_JOB_PATH "/tmp/deneb-cluster-print-job.json"
#endif

typedef struct {
    char loaded[DENEB_PRINT_PROFILE_FULL_NAME]; /* empty if nobody has confirmed what is loaded */
    char target[DENEB_PRINT_PROFILE_FULL_NAME];
    char target_id[64];
    int required;
} deneb_pending_change_t;

typedef struct {
    char path[1024];
    char name[128];
    char uuid[64];
    char source[32];
    char cloud_job_id[96];
    int tracker;
    deneb_pending_change_t material;
    deneb_pending_change_t nozzle;
    int invalid_changes;
} deneb_pending_job_file_t;

/* Continue can rewrite the record while retaining this upload identity. */
typedef struct {
    char path[256];
    char uuid[64];
    int tracker;
    deneb_start_attempt_t attempt;
} deneb_pending_job_key_t;

typedef enum {
    DENEB_PENDING_JOB_ABSENT,
    DENEB_PENDING_JOB_TRACKED,
    DENEB_PENDING_JOB_UNTRACKED
} deneb_pending_job_file_state_t;

typedef enum {
    DENEB_PENDING_JOB_ACTION_NONE = 0,
    DENEB_PENDING_JOB_ACTION_START,
    DENEB_PENDING_JOB_ACTION_ABORT
} deneb_pending_job_action_kind_t;

typedef struct {
    deneb_pending_job_action_kind_t kind;
    char command[16];
    char path[1024];
    char source[32];
    char uuid[64];
    char cloud_job_id[96];
    int tracker;
    deneb_start_attempt_t attempt;
    int mark_handled_after_success;
    int clear_after_success;
} deneb_pending_job_action_plan_t;

typedef enum {
    DENEB_PENDING_JOB_UPLOAD_CLEAR = 0,
    DENEB_PENDING_JOB_UPLOAD_DUPLICATE,
    DENEB_PENDING_JOB_UPLOAD_BLOCKED
} deneb_pending_job_upload_status_t;

typedef struct {
    deneb_pending_job_upload_status_t status;
    char uuid[64];
    char path[1024];
    char display_name[128];
    int tracker;
} deneb_pending_job_upload_check_t;

typedef struct {
    char job_name[128];
    deneb_pending_change_t material;
    deneb_pending_change_t nozzle;
    int is_pending;
    int has_conflict;
    int invalid_changes;
} deneb_pending_job_conflict_prompt_t;

void deneb_pending_job_file_init(deneb_pending_job_file_t *job);
void deneb_pending_job_action_plan_init(deneb_pending_job_action_plan_t *plan);
void deneb_pending_job_upload_check_init(deneb_pending_job_upload_check_t *check);
void deneb_pending_job_conflict_prompt_init(
    deneb_pending_job_conflict_prompt_t *prompt);
int deneb_pending_job_file_load(const char *path,
                                deneb_pending_job_file_t *job);
int deneb_pending_job_file_load_default(deneb_pending_job_file_t *job);
int deneb_pending_job_file_load_pending_default(deneb_pending_job_file_t *job);
int deneb_pending_job_file_load_conflict_default(deneb_pending_job_file_t *job);
/* Bind a choice to the exact waiting record shown by a remote client.
 * The locked dispatcher must still compare the parsed job at commit. */
int deneb_pending_job_file_review(const char *json, deneb_pending_job_file_t *job,
                                  char id[65]);
int deneb_pending_job_file_has_pending_default(void);
/* Only a confirmed missing file is absent. Read errors are untracked. */
deneb_pending_job_file_state_t deneb_pending_job_file_state_default(void);
int deneb_pending_job_file_has_conflict_default(void);
int deneb_pending_job_file_plan_action(const deneb_pending_job_file_t *job,
                                       const char *instruction,
                                       deneb_pending_job_action_plan_t *plan);
/* Serialize metadata updates across replacement of the job inode.
 * Close the returned descriptor after the mutation. Never unlink the lock. */
int deneb_pending_job_file_lock(const char *path);
/* Reserve an empty queue until close. Fail on unreadable records too. */
int deneb_pending_job_file_lock_empty_default(void);
/* Keep an empty-queue reservation inherited from the process that took
 * it. Returns fd, or -1 if it is not that lock or the queue is in use.
 * The caller still owns fd either way. */
int deneb_pending_job_file_adopt_empty_default(int fd);
/* Publish a complete record while holding the queue lock. Preserve claims. */
int deneb_pending_job_file_write_locked(const char *path, const char *json, size_t len);
int deneb_pending_job_file_matches(const deneb_pending_job_file_t *a,
                                   const deneb_pending_job_file_t *b);
/* The caller owns the metadata lock through claim, RPC and completion.
 * Claim returns one for an existing guard, negative on error. A guard
 * alone cannot tell us whether the previous action was accepted. */
int deneb_pending_job_file_claim_start(int fd, int tracker, const char *uuid,
                                       const char *path, deneb_start_attempt_t *out);
int deneb_pending_job_file_claim(int fd, deneb_pending_job_action_plan_t *plan);
void deneb_pending_job_file_release_claim(int fd, const deneb_pending_job_action_plan_t *plan);
int deneb_pending_job_file_finish_locked(
    const char *path, const deneb_pending_job_file_t *expected,
    const deneb_pending_job_action_plan_t *plan);
int deneb_pending_job_file_finish_action(
    const char *path, const deneb_pending_job_file_t *expected,
    const deneb_pending_job_action_plan_t *plan);
int deneb_pending_job_file_check_upload(const deneb_pending_job_file_t *job,
                                        const char *candidate_path,
                                        const char *fallback_name,
                                        deneb_pending_job_upload_check_t *check);
int deneb_pending_job_file_check_upload_default(
    const char *candidate_path,
    const char *fallback_name,
    deneb_pending_job_upload_check_t *check);
int deneb_pending_job_file_conflict_prompt(
    const deneb_pending_job_file_t *job,
    deneb_pending_job_conflict_prompt_t *prompt);
int deneb_pending_job_file_conflict_prompt_default(
    deneb_pending_job_conflict_prompt_t *prompt);
int deneb_pending_job_file_display_name(const deneb_pending_job_file_t *job,
                                        char *out, size_t out_sz);
int deneb_pending_job_file_display_value(const char *value,
                                         char *out, size_t out_sz);
int deneb_pending_job_file_default_display_name(char *out, size_t out_sz);
int deneb_pending_job_file_is_pending(const deneb_pending_job_file_t *job);
int deneb_pending_job_file_has_path(const deneb_pending_job_file_t *job);
int deneb_pending_job_file_has_conflict(const deneb_pending_job_file_t *job);
int deneb_pending_job_file_same_path(const char *pending_path,
                                     const char *candidate_path);
int deneb_pending_job_file_clear(const char *path);
int deneb_pending_job_file_clear_default(void);
int deneb_pending_job_file_rollback_upload(const char *uuid);
/* Caller still holds the lock acquired when publishing this upload. */
int deneb_pending_job_file_rollback_locked(int fd, const char *uuid);
/* Only the single print service consumes a start, before checking its file.
 * Returns 0 on success, DENEB_COMMAND_STALE for an absent, mismatched or
 * consumed claim, and -1 if the claim could not be read or recorded. */
int deneb_pending_job_file_consume_start(const deneb_pending_job_key_t *key);
/* Returns 1 for a busy lock, 0 if cleared, DENEB_COMMAND_STALE for a
 * missing or replaced job and -1 on error. */
int deneb_pending_job_file_clear_key(const deneb_pending_job_key_t *key);
/* For a started job whose key was lost with the service that ran it. A job
 * that still waits for the operator is stale too. Same results. */
int deneb_pending_job_file_clear_started(const char *uuid);
/* Run the service check after validating the UUID, under the queue lock.
 * Only an explicit idle confirmation permits removal. */
int deneb_pending_job_file_clear_if_idle(const char *uuid, int (*confirm_idle)(void));
int deneb_pending_job_file_clear_after_stop_uuid(const char *uuid);
int deneb_pending_job_file_clear_after_stop(void);
int deneb_pending_job_file_read_raw_array(const char *path,
                                          char *out,
                                          size_t out_sz,
                                          size_t *out_len);
int deneb_pending_job_file_read_default_raw_array(char *out,
                                                  size_t out_sz,
                                                  size_t *out_len);
void deneb_pending_job_file_read_default_array_or_empty(char *out,
                                                        size_t out_sz);

#endif
