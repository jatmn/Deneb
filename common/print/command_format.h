/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMAND_FORMAT_H
#define DENEB_COMMAND_FORMAT_H

#include <stddef.h>
#include <stdint.h>
#include "print_job_file.h"

#define DENEB_COMMAND_VERB_GCODE "GCODE"
#define DENEB_COMMAND_VERB_MACRO "MACRO"
#define DENEB_COMMAND_VERB_JOB "JOB"
#define DENEB_COMMAND_VERB_REVIEWED_JOB "REVIEWED_JOB"
#define DENEB_COMMAND_VERB_ABORT "ABORT"
#define DENEB_COMMAND_VERB_CANCEL_MANUAL "CANCEL_MANUAL"
#define DENEB_COMMAND_VERB_PAUSE "PAUSE"
#define DENEB_COMMAND_VERB_RESUME "RESUME"
#define DENEB_COMMAND_VERB_PLATE_CLEAR "PLATE_CLEAR"
#define DENEB_COMMAND_VERB_CHECK_IDLE "CHECK_IDLE"
#define DENEB_COMMAND_CHECK_IDLE_FORMAT "{\"format\":true}"
#define DENEB_COMMAND_VERB_CHECK_COLD "CHECK_COLD"
/* Removes the interrupted-print notice. Never resumes, moves or heats. */
#define DENEB_COMMAND_VERB_DISMISS_NOTICE "DISMISS_NOTICE"
#define DENEB_COMMAND_VERB_ACK_FILE_REFUSAL "ACK_FILE_REJECT"

/* A stale UUID is a definitive refusal. A missing or malformed reply
 * leaves the outcome unknown, so the client must not retry. */
#define DENEB_COMMAND_STALE (-2)
#define DENEB_COMMAND_UNCONFIRMED (-4)
/* The print still prepares, so it cannot pause yet. Nothing has changed, and
 * the same request can work later. */
#define DENEB_COMMAND_PREPARING (-5)
#define DENEB_COMMAND_PREPARING_MESSAGE "Pause is not possible yet. The print has to heat the nozzle first."
/* Resume waits until a person has confirmed on the touchscreen what a material
 * change has loaded. The print stays paused. */
#define DENEB_COMMAND_MATERIAL (-6)
/* Resume waits for the end of the change itself. There is nothing to confirm yet. */
#define DENEB_COMMAND_CHANGING (-7)
/* For both of them */
#define DENEB_COMMAND_MATERIAL_MESSAGE \
    "Resume is not possible yet. Finish the material change on the touchscreen first."
/* An accepted manual move can do more or less than asked. Both can apply. */
#define DENEB_COMMAND_HOMES_FIRST 1
#define DENEB_COMMAND_SHORTENED 2
/* An accepted ABORT found nothing to stop, because the print service has just
 * started. A client reports success and leaves a waiting job in the queue. */
#define DENEB_COMMAND_NOTHING_STOPPED 4
int deneb_command_reply_result(const void *data, size_t size);
/* A tracked batch needs one valid operation ID in its acceptance reply. */
int deneb_command_reply_operation(const void *data, size_t size, uint64_t *operation);

typedef struct {
    int len;
    int has_job_path;
    char job_path[256];
} deneb_command_frame_plan_t;

int deneb_command_format_gcode(const char *const *lines, size_t count,
                               char *out, size_t out_sz);
int deneb_command_format_macro(const char *macro, char *out, size_t out_sz);
int deneb_command_format_reviewed_job(const char *path, const char *review,
                                      char *out, size_t out_sz);
int deneb_command_format_job(const deneb_print_job_start_plan_t *plan,
                             char *out, size_t out_sz);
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
