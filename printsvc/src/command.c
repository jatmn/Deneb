/* SPDX-License-Identifier: MPL-2.0 */
#include "config.h"
#include "command.h"
#include "command_format.h"
#include "manual_operation.h"
#include "json_field.h"
#include "print_job_review.h"
#include "print_state_rules.h"

#include <stdlib.h>
#include <string.h>

static deneb_command_type_t command_type_from_verb(const char *verb)
{
    if (strcmp(verb, DENEB_COMMAND_VERB_GCODE) == 0) return DENEB_COMMAND_GCODE;
    if (strcmp(verb, DENEB_COMMAND_VERB_MACRO) == 0) return DENEB_COMMAND_MACRO;
    if (strcmp(verb, DENEB_COMMAND_VERB_JOB) == 0) return DENEB_COMMAND_JOB;
    if (strcmp(verb, DENEB_COMMAND_VERB_REVIEWED_JOB) == 0) return DENEB_COMMAND_JOB;
    if (strcmp(verb, DENEB_COMMAND_VERB_ABORT) == 0) return DENEB_COMMAND_ABORT;
    if (strcmp(verb, DENEB_COMMAND_VERB_CANCEL_MANUAL) == 0) return DENEB_COMMAND_CANCEL_MANUAL;
    if (strcmp(verb, DENEB_COMMAND_VERB_PAUSE) == 0) return DENEB_COMMAND_PAUSE;
    if (strcmp(verb, DENEB_COMMAND_VERB_RESUME) == 0) return DENEB_COMMAND_RESUME;
    if (strcmp(verb, DENEB_COMMAND_VERB_PLATE_CLEAR) == 0) return DENEB_COMMAND_PLATE_CLEAR;
    if (strcmp(verb, DENEB_COMMAND_VERB_CHECK_IDLE) == 0) return DENEB_COMMAND_CHECK_IDLE;
    if (strcmp(verb, DENEB_COMMAND_VERB_CHECK_COLD) == 0) return DENEB_COMMAND_CHECK_COLD;
    if (strcmp(verb, DENEB_COMMAND_VERB_DISMISS_NOTICE) == 0) return DENEB_COMMAND_DISMISS_NOTICE;
    if (strcmp(verb, DENEB_COMMAND_VERB_ACK_FILE_REFUSAL) == 0) return DENEB_COMMAND_ACK_FILE_REFUSAL;
    return DENEB_COMMAND_UNKNOWN;
}

const char *deneb_command_type_name(deneb_command_type_t type)
{
    switch (type) {
        case DENEB_COMMAND_GCODE: return DENEB_COMMAND_VERB_GCODE;
        case DENEB_COMMAND_MACRO: return DENEB_COMMAND_VERB_MACRO;
        case DENEB_COMMAND_JOB: return DENEB_COMMAND_VERB_JOB;
        case DENEB_COMMAND_ABORT: return DENEB_COMMAND_VERB_ABORT;
        case DENEB_COMMAND_CANCEL_MANUAL: return DENEB_COMMAND_VERB_CANCEL_MANUAL;
        case DENEB_COMMAND_PAUSE: return DENEB_COMMAND_VERB_PAUSE;
        case DENEB_COMMAND_RESUME: return DENEB_COMMAND_VERB_RESUME;
        case DENEB_COMMAND_PLATE_CLEAR: return DENEB_COMMAND_VERB_PLATE_CLEAR;
        case DENEB_COMMAND_CHECK_IDLE: return DENEB_COMMAND_VERB_CHECK_IDLE;
        case DENEB_COMMAND_CHECK_COLD: return DENEB_COMMAND_VERB_CHECK_COLD;
        case DENEB_COMMAND_DISMISS_NOTICE: return DENEB_COMMAND_VERB_DISMISS_NOTICE;
        case DENEB_COMMAND_ACK_FILE_REFUSAL: return DENEB_COMMAND_VERB_ACK_FILE_REFUSAL;
        default: return "UNKNOWN";
    }
}

int deneb_command_extract_json_string(const char *json, const char *key,
                                      char *out, size_t out_sz)
{
    if (!json || !key || !out || out_sz == 0)
        return -1;
    out[0] = '\0';
    return deneb_json_get_value(json, key, out, out_sz);
}

static int parse_gcode_array(const char *payload, deneb_command_t *out)
{
    const char *p = payload;

    while ((p = strchr(p, '"')) != NULL) {
        if (out->gcode_count == DENEB_PRINTSVC_MAX_COMMANDS)
            return -1;
        const char *start = ++p;
        const char *end = start;
        size_t len;

        while (*end) {
            if (*end == '"' && (end == start || end[-1] != '\\'))
                break;
            end++;
        }
        if (*end != '"')
            return -1;

        len = (size_t)(end - start);
        if (len >= DENEB_PRINTSVC_MAX_GCODE_LINE)
            return -1;
        memcpy(out->gcode[out->gcode_count], start, len);
        out->gcode[out->gcode_count][len] = '\0';
        out->gcode_count++;
        p = end + 1;
    }

    return out->gcode_count > 0 ? 0 : -1;
}

int deneb_command_parse(const char *frame, deneb_command_t *out)
{
    const char *sep;
    size_t verb_len;
    size_t payload_len;

    if (!frame || !out)
        return -1;
    memset(out, 0, sizeof(*out));

    sep = strchr(frame, '<');
    if (!sep)
        return -1;

    verb_len = (size_t)(sep - frame);
    if (verb_len == 0 || verb_len >= sizeof(out->verb))
        return -1;
    memcpy(out->verb, frame, verb_len);
    out->verb[verb_len] = '\0';

    out->type = command_type_from_verb(out->verb);

    payload_len = strlen(sep + 1);
    if (payload_len >= sizeof(out->payload))
        return -1;
    memcpy(out->payload, sep + 1, payload_len);
    out->payload[payload_len] = '\0';

    if (out->type == DENEB_COMMAND_DISMISS_NOTICE && strcmp(out->payload, "{}")) {
        /* Keep the touchscreen's {} form. Never downgrade a malformed review. */
        const char prefix[] = "{\"review\":\"";
        const char *id = out->payload + sizeof(prefix) - 1;
        if (strncmp(out->payload, prefix, sizeof(prefix) - 1) ||
            strspn(id, "0123456789abcdef") != 64 || strcmp(id + 64, "\"}"))
            return -1;
        memcpy(out->review, id, 64);
        return 0;
    }
    if (out->type == DENEB_COMMAND_CHECK_IDLE && !strcmp(out->payload, DENEB_COMMAND_CHECK_IDLE_FORMAT))
        return 0;
    if (out->type == DENEB_COMMAND_CHECK_IDLE || out->type == DENEB_COMMAND_CHECK_COLD ||
        out->type == DENEB_COMMAND_DISMISS_NOTICE)
        return strcmp(out->payload, "{}") == 0 ? 0 : -1;
    if (out->type == DENEB_COMMAND_PLATE_CLEAR) {
        /* Require exactly the decimal string from the current status. */
        static const char prefix[] = "{\"id\":\"";
        size_t start = sizeof(prefix) - 1;
        if (payload_len <= start + 2 || strncmp(out->payload, prefix, start) ||
            strcmp(out->payload + payload_len - 2, "\"}") || out->payload[start] == '0')
            return -1;
        out->payload[payload_len - 2] = '\0';
        out->plate_id = deneb_manual_id_parse(out->payload + start);
        out->payload[payload_len - 2] = '"';
        return out->plate_id ? 0 : -1;
    }
    if (!strcmp(out->verb, DENEB_COMMAND_VERB_REVIEWED_JOB)) {
        /* Never downgrade a malformed touchscreen request to plain JOB. */
        char canonical[sizeof(out->payload) + sizeof(out->verb)];
        if (deneb_command_extract_json_string(out->payload, "file", out->file,
                                              sizeof(out->file)) ||
            deneb_command_extract_json_string(out->payload, "review", out->review,
                                              sizeof(out->review)) ||
            deneb_command_format_reviewed_job(out->file, out->review, canonical,
                                               sizeof(canonical)) < 0 ||
            strcmp(canonical, frame))
            return -1;
        strcpy(out->source, deneb_print_job_saved_name(out->file) ? "SD" : DENEB_PRINT_USB_JOB_SOURCE);
        strcpy(out->uuid, DENEB_PRINT_DEFAULT_JOB_UUID);
        return 0;
    }
    if (out->type == DENEB_COMMAND_JOB) {
        if (deneb_command_extract_json_string(out->payload, "file", out->file,
                                             sizeof(out->file)) != 0) {
            deneb_command_extract_json_string(out->payload, "path", out->file,
                                             sizeof(out->file));
        }
        deneb_command_extract_json_string(out->payload, "source", out->source,
                                         sizeof(out->source));
        deneb_command_extract_json_string(out->payload, "uuid", out->uuid,
                                         sizeof(out->uuid));
        if (deneb_json_field_present(out->payload, "deneb_start")) {
            char start[41];
            if (deneb_command_extract_json_string(out->payload, "deneb_start",
                                                  start, sizeof(start)) ||
                strlen(start) != 40 || strspn(start, "0123456789abcdef") != 40 ||
                start[0] > '7' || !deneb_print_is_job_uuid(out->uuid))
                return -1;
            out->attempt.low = strtoull(start + 24, NULL, 16);
            start[24] = '\0';
            out->attempt.high = strtoull(start + 8, NULL, 16);
            if (!out->attempt.high)
                return -1;
            start[8] = '\0';
            out->tracker = (int)strtoul(start, NULL, 16);
        }
        deneb_command_extract_json_string(out->payload, "cloud_job_id",
                                         out->cloud_job_id,
                                         sizeof(out->cloud_job_id));
        deneb_json_get_float_value(out->payload, "bedTset", &out->bed_target);
        if (out->bed_target <= 0.0f)
            deneb_json_get_float_value(out->payload, "bed_temperature", &out->bed_target);
        deneb_json_get_float_value(out->payload, "headTset", &out->head_target);
        if (out->head_target <= 0.0f)
            deneb_json_get_float_value(out->payload, "nozzle_temperature", &out->head_target);
    } else if (out->type == DENEB_COMMAND_MACRO) {
        deneb_command_extract_json_string(out->payload, "macro", out->macro,
                                         sizeof(out->macro));
    } else if (out->type == DENEB_COMMAND_GCODE) {
        return parse_gcode_array(out->payload, out);
    } else if (out->type == DENEB_COMMAND_ACK_FILE_REFUSAL) {
        out->file_refusal_id = deneb_manual_id_parse(out->payload);
        if (!out->file_refusal_id || out->payload[0] == '0')
            return -1;
    } else if ((out->type == DENEB_COMMAND_PAUSE || out->type == DENEB_COMMAND_RESUME ||
                out->type == DENEB_COMMAND_ABORT) && strcmp(out->payload, "{}")) {
        /* Only the existing empty frame is unscoped. Never downgrade a
         * malformed job-specific request to a command for the current job. */
        static const char prefix[] = "{\"uuid\":\"";
        size_t id_len = payload_len - (sizeof(prefix) - 1) - 2;
        if (payload_len < sizeof(prefix) + 2 || id_len >= sizeof(out->uuid) ||
            memcmp(out->payload, prefix, sizeof(prefix) - 1) ||
            strcmp(out->payload + payload_len - 2, "\"}"))
            return -1;
        memcpy(out->uuid, out->payload + sizeof(prefix) - 1, id_len);
        out->uuid[id_len] = '\0';
        /* USB and card jobs share one fixed ID. */
        if (!deneb_print_is_job_uuid(out->uuid) && strcmp(out->uuid, DENEB_PRINT_DEFAULT_JOB_UUID))
            return -1;
    }

    return 0;
}
