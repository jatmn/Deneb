/* SPDX-License-Identifier: MPL-2.0 */
#include "command_format.h"
#include "json_field.h"
#include "manual_operation.h"
#include "print_state_rules.h"

#include <stdio.h>
#include <string.h>

static int append(char *out, size_t out_sz, size_t *pos, const char *text)
{
    size_t len;

    if (!out || !pos || !text || *pos >= out_sz)
        return -1;
    len = strlen(text);
    if (len >= out_sz - *pos)
        return -1;
    memcpy(out + *pos, text, len);
    *pos += len;
    out[*pos] = '\0';
    return 0;
}

static int append_escaped(char *out, size_t out_sz, size_t *pos,
                          const char *text)
{
    if (!text)
        text = "";

    for (size_t i = 0; text[i]; i++) {
        char tmp[3] = {0};
        unsigned char c = (unsigned char)text[i];
        if (c == '"' || c == '\\') {
            tmp[0] = '\\';
            tmp[1] = (char)c;
            if (append(out, out_sz, pos, tmp) != 0)
                return -1;
        } else if (c >= 0x20) {
            tmp[0] = (char)c;
            if (append(out, out_sz, pos, tmp) != 0)
                return -1;
        }
    }

    return 0;
}

int deneb_command_format_gcode(const char *const *lines, size_t count,
                               char *out, size_t out_sz)
{
    size_t pos = 0;

    if (!lines || count == 0 || !out || out_sz == 0)
        return -1;
    out[0] = '\0';

    if (append(out, out_sz, &pos, DENEB_COMMAND_VERB_GCODE "<[") != 0)
        return -1;
    for (size_t i = 0; i < count; i++) {
        if (i > 0 && append(out, out_sz, &pos, ",") != 0)
            return -1;
        if (append(out, out_sz, &pos, "\"") != 0 ||
            append_escaped(out, out_sz, &pos, lines[i]) != 0 ||
            append(out, out_sz, &pos, "\"") != 0)
            return -1;
    }
    if (append(out, out_sz, &pos, "]") != 0)
        return -1;
    return (int)pos;
}

int deneb_command_format_macro(const char *macro, char *out, size_t out_sz)
{
    size_t pos = 0;

    if (!macro || !*macro || !out || out_sz == 0)
        return -1;
    out[0] = '\0';

    if (append(out, out_sz, &pos, DENEB_COMMAND_VERB_MACRO "<{\"macro\":\"") != 0 ||
        append_escaped(out, out_sz, &pos, macro) != 0 ||
        append(out, out_sz, &pos, "\"}") != 0)
        return -1;
    return (int)pos;
}

int deneb_command_format_reviewed_job(const char *path, const char *review,
                                      char *out, size_t out_sz)
{
    if (!path || !*path || !review || strlen(review) != 64 ||
        strspn(review, "0123456789abcdef") != 64 || !out || !out_sz)
        return -1;
    for (const unsigned char *p = (const unsigned char *)path; *p; ++p)
        if (*p < 0x20)
            return -1;
    size_t pos = 0;
    if (append(out, out_sz, &pos, DENEB_COMMAND_VERB_REVIEWED_JOB "<{\"file\":\"") ||
        append_escaped(out, out_sz, &pos, path) ||
        append(out, out_sz, &pos, "\",\"review\":\"") ||
        append(out, out_sz, &pos, review) || append(out, out_sz, &pos, "\"}"))
        return -1;
    return (int)pos;
}

int deneb_command_format_job(const deneb_print_job_start_plan_t *plan,
                             char *out, size_t out_sz)
{
    if (!plan)
        return -1;
    const char *path = plan->path, *source = plan->source;
    const char *uuid = plan->uuid, *cloud_job_id = plan->cloud_job_id;
    float bed_target = plan->bed_target, head_target = plan->nozzle_target;
    size_t pos = 0;
    char tmp[96];

    if (!path || !*path || !out || out_sz == 0)
        return -1;
    out[0] = '\0';

    if (append(out, out_sz, &pos, DENEB_COMMAND_VERB_JOB "<{\"file\":\"") != 0 ||
        append_escaped(out, out_sz, &pos, path) != 0 ||
        append(out, out_sz, &pos, "\"") != 0)
        return -1;

    if (source && *source) {
        if (append(out, out_sz, &pos, ",\"source\":\"") != 0 ||
            append_escaped(out, out_sz, &pos, source) != 0 ||
            append(out, out_sz, &pos, "\"") != 0)
            return -1;
    }

    if (uuid && *uuid) {
        if (append(out, out_sz, &pos, ",\"uuid\":\"") != 0 ||
            append_escaped(out, out_sz, &pos, uuid) != 0 ||
            append(out, out_sz, &pos, "\"") != 0)
            return -1;
    }

    if (cloud_job_id && *cloud_job_id) {
        if (append(out, out_sz, &pos, ",\"cloud_job_id\":\"") != 0 ||
            append_escaped(out, out_sz, &pos, cloud_job_id) != 0 ||
            append(out, out_sz, &pos, "\"") != 0)
            return -1;
    }

    if (plan->attempt.high) {
        if (plan->tracker < 0 || !deneb_print_is_job_uuid(uuid))
            return -1;
        snprintf(tmp, sizeof(tmp), ",\"deneb_start\":\"%08x%016llx%016llx\"",
                 (unsigned)plan->tracker, (unsigned long long)plan->attempt.high,
                 (unsigned long long)plan->attempt.low);
        if (append(out, out_sz, &pos, tmp))
            return -1;
    }

    if (bed_target > 0.0f) {
        snprintf(tmp, sizeof(tmp), ",\"bedTset\":%.1f", bed_target);
        if (append(out, out_sz, &pos, tmp) != 0)
            return -1;
    }

    if (head_target > 0.0f) {
        snprintf(tmp, sizeof(tmp), ",\"headTset\":%.1f", head_target);
        if (append(out, out_sz, &pos, tmp) != 0)
            return -1;
    }

    if (append(out, out_sz, &pos, "}") != 0)
        return -1;
    return (int)pos;
}

int deneb_command_format_action(const char *verb, char *out, size_t out_sz)
{
    return deneb_command_format_raw(verb, "{}", out, out_sz);
}

int deneb_command_format_raw(const char *verb, const char *payload,
                             char *out, size_t out_sz)
{
    int n;

    if (!verb || !*verb || !out || out_sz == 0)
        return -1;
    n = snprintf(out, out_sz, "%s<%s", verb, payload ? payload : "{}");
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_command_extract_job_path(const char *args_json, char *out,
                                   size_t out_sz)
{
    if (!out || out_sz == 0)
        return -1;
    out[0] = '\0';

    if (!args_json)
        return -1;

    if (deneb_json_get_value(args_json, "path", out, out_sz) != 0 ||
        !out[0] || strcmp(out, DENEB_PRINT_NONE_VALUE) == 0) {
        if (deneb_json_get_value(args_json, "file", out, out_sz) != 0)
            return -1;
    }

    if (!out[0] || strcmp(out, DENEB_PRINT_NONE_VALUE) == 0) {
        out[0] = '\0';
        return -1;
    }

    return 0;
}

void deneb_command_frame_plan_init(deneb_command_frame_plan_t *plan)
{
    if (!plan)
        return;

    plan->len = -1;
    plan->has_job_path = 0;
    plan->job_path[0] = '\0';
}

static int is_empty_action_payload(const char *payload)
{
    return !payload || strcmp(payload, "{}") == 0;
}

static int is_simple_action_verb(const char *verb)
{
    return strcmp(verb, DENEB_COMMAND_VERB_ABORT) == 0 ||
           strcmp(verb, DENEB_COMMAND_VERB_PAUSE) == 0 ||
           strcmp(verb, DENEB_COMMAND_VERB_RESUME) == 0;
}

int deneb_command_plan_frame(const char *verb,
                             const char *payload,
                             char *out,
                             size_t out_sz,
                             deneb_command_frame_plan_t *plan)
{
    int len;

    if (plan)
        deneb_command_frame_plan_init(plan);

    if (!verb || !*verb || !out || out_sz == 0)
        return -1;

    if (strcmp(verb, DENEB_COMMAND_VERB_JOB) == 0 && payload && plan &&
        deneb_command_extract_job_path(payload, plan->job_path,
                                       sizeof(plan->job_path)) == 0) {
        plan->has_job_path = 1;
    }

    if (is_simple_action_verb(verb) && is_empty_action_payload(payload))
        len = deneb_command_format_action(verb, out, out_sz);
    else
        len = deneb_command_format_raw(verb, payload, out, out_sz);

    if (plan)
        plan->len = len;
    return len;
}

/* Native command replies are a flat object of string fields. Consume the whole
 * frame: a matching substring in a message or a truncated reply is not an ACK. */
static void reply_space(const char **p, const char *end)
{
    while (*p < end && strchr(" \t\r\n", **p) && **p)
        ++*p;
}

static int reply_string(const char **p, const char *end,
                         const char **start, size_t *len)
{
    if (*p == end || *(*p)++ != '"')
        return -1;
    *start = *p;
    while (*p < end) {
        unsigned char c = (unsigned char)*(*p)++;
        if (c == '"') {
            *len = (size_t)(*p - *start - 1);
            return 0;
        }
        if (c < 0x20)
            return -1;
        if (c == '\\') {
            if (*p == end)
                return -1;
            c = (unsigned char)*(*p)++;
            if (c == 'u') {
                for (int i = 0; i < 4; ++i) {
                    if (*p == end || !**p || !strchr("0123456789abcdefABCDEF", *(*p)++))
                        return -1;
                }
            } else if (!c || !strchr("\"\\/bfnrt", c)) {
                return -1;
            }
        }
    }
    return -1;
}

int deneb_command_reply_result(const void *data, size_t size)
{
    return deneb_command_reply_operation(data, size, NULL);
}

int deneb_command_reply_operation(const void *data, size_t size, uint64_t *operation)
{
    const char *p = data;
    const char *end;
    int result = DENEB_COMMAND_UNCONFIRMED;
    int seen_status = 0;
    int notes = 0;
    uint64_t id = 0;

    if (operation)
        *operation = 0;
    if (!data || !size || size > 1024)
        return DENEB_COMMAND_UNCONFIRMED;
    end = p + size;
    reply_space(&p, end);
    if (p == end || *p++ != '{')
        return DENEB_COMMAND_UNCONFIRMED;
    for (;;) {
        const char *key, *value;
        size_t key_len, value_len;
        reply_space(&p, end);
        if (reply_string(&p, end, &key, &key_len) != 0)
            return DENEB_COMMAND_UNCONFIRMED;
        reply_space(&p, end);
        if (p == end || *p++ != ':')
            return DENEB_COMMAND_UNCONFIRMED;
        reply_space(&p, end);
        if (reply_string(&p, end, &value, &value_len) != 0)
            return DENEB_COMMAND_UNCONFIRMED;
        if (key_len == 6 && memcmp(key, "status", 6) == 0) {
            if (seen_status++)
                return DENEB_COMMAND_UNCONFIRMED;
            if (value_len == 2 && memcmp(value, "ok", 2) == 0)
                result = 0;
            else if (value_len == 5 && memcmp(value, "error", 5) == 0)
                result = -1;
            else if (value_len == 5 && memcmp(value, "stale", 5) == 0)
                result = DENEB_COMMAND_STALE;
            else if (value_len == 9 && memcmp(value, "preparing", 9) == 0)
                result = DENEB_COMMAND_PREPARING;
            else if (value_len == 8 && memcmp(value, "material", 8) == 0)
                result = DENEB_COMMAND_MATERIAL;
            else if (value_len == 8 && memcmp(value, "changing", 8) == 0)
                result = DENEB_COMMAND_CHANGING;
        } else if (operation && key_len == 9 && !memcmp(key, "operation", 9)) {
            char token[21]; /* uint64_t decimal and terminator */
            if (id || value_len >= sizeof(token))
                return DENEB_COMMAND_UNCONFIRMED;
            memcpy(token, value, value_len);
            token[value_len] = '\0';
            id = deneb_manual_id_parse(token);
            if (!id)
                return DENEB_COMMAND_UNCONFIRMED;
        } else if (key_len == 10 && memcmp(key, "homesFirst", 10) == 0) {
            notes |= DENEB_COMMAND_HOMES_FIRST;
        } else if (key_len == 9 && memcmp(key, "shortened", 9) == 0) {
            notes |= DENEB_COMMAND_SHORTENED;
        } else if (key_len == 14 && memcmp(key, "nothingStopped", 14) == 0) {
            notes |= DENEB_COMMAND_NOTHING_STOPPED;
        }
        reply_space(&p, end);
        if (p == end)
            return DENEB_COMMAND_UNCONFIRMED;
        if (*p == '}') {
            ++p;
            reply_space(&p, end);
            if (p != end)
                return DENEB_COMMAND_UNCONFIRMED;
            if (operation && !result) {
                if (!id)
                    return DENEB_COMMAND_UNCONFIRMED;
                *operation = id;
            }
            return result ? result : notes;
        }
        if (*p++ != ',')
            return DENEB_COMMAND_UNCONFIRMED;
    }
}
