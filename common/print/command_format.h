/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMAND_FORMAT_H
#define DENEB_COMMAND_FORMAT_H

#include <stddef.h>

#define DENEB_COMMAND_VERB_GCODE "GCODE"
#define DENEB_COMMAND_VERB_MACRO "MACRO"
#define DENEB_COMMAND_VERB_JOB "JOB"
#define DENEB_COMMAND_VERB_ABORT "ABORT"
#define DENEB_COMMAND_VERB_CANCEL_MANUAL "CANCEL_MANUAL"
#define DENEB_COMMAND_VERB_PAUSE "PAUSE"
#define DENEB_COMMAND_VERB_RESUME "RESUME"

/* After a successful send, only an explicit error makes it safe to retry.
 * Return 0 for ok, -1 for error and this value for an unknown outcome. */
#define DENEB_COMMAND_UNCONFIRMED (-4)
int deneb_command_reply_result(const void *data, size_t size);

typedef struct {
    int len;
    int has_job_path;
    char job_path[256];
} deneb_command_frame_plan_t;

int deneb_command_format_gcode(const char *const *lines, size_t count,
                               char *out, size_t out_sz);
int deneb_command_format_macro(const char *macro, char *out, size_t out_sz);
int deneb_command_format_job(const char *path, const char *source,
                             const char *uuid, const char *cloud_job_id,
                             float bed_target,
                             float head_target, char *out, size_t out_sz);
int deneb_command_format_action(const char *verb, char *out, size_t out_sz);
int deneb_command_format_raw(const char *verb, const char *payload,
                             char *out, size_t out_sz);
int deneb_command_extract_job_path(const char *args_json, char *out,
                                   size_t out_sz);
void deneb_command_frame_plan_init(deneb_command_frame_plan_t *plan);
int deneb_command_plan_frame(const char *verb,
                             const char *payload,
                             char *out,
                             size_t out_sz,
                             deneb_command_frame_plan_t *plan);

#endif
