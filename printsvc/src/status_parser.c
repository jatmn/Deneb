/* SPDX-License-Identifier: MPL-2.0 */
#include "status_parser.h"
#include "error_map.h"
#include "print_control.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Connect sends adjacent fields, e.g. Z:3.75E:-1.50. scanf may consume
 * the E as an incomplete exponent. strtof stops before that field label. */
static int parse_position_field(const char **cursor, char axis, float *value)
{
    const char *p = *cursor;
    char *end;
    if (p[0] != axis || p[1] != ':')
        return 0;
    p += 2;
    *value = strtof(p, &end);
    if (end == p || !isfinite(*value) ||
        (axis == 'E' && *end && !isspace((unsigned char)*end) &&
         strncmp(end, "R0:", 3) != 0))
        return 0;
    while (isspace((unsigned char)*end))
        end++;
    *cursor = end;
    return 1;
}

static int parse_temperature_pair(const char *line, const char *key,
                                  float *current, float *target)
{
    const char *p = strstr(line, key);
    float cur = 0.0f;
    float set = 0.0f;
    int consumed = 0;

    if (!p)
        return 0;
    p += strlen(key);

    if (sscanf(p, "%f /%f%n", &cur, &set, &consumed) >= 1) {
        *current = cur;
        if (consumed > 0)
            *target = set;
        return consumed > 0 ? 2 : 1;
    }

    return 0;
}

static int parse_head_temperature(const char *line, float *current,
                                  float *target)
{
    int fields = parse_temperature_pair(line, "T:", current, target);
    if (fields)
        return fields;

    for (unsigned int i = 0; i < 10; i++) {
        char key[4];
        snprintf(key, sizeof(key), "T%u:", i);
        fields = parse_temperature_pair(line, key, current, target);
        if (fields)
            return fields;
    }

    return 0;
}

static int parse_bed_temperature(const char *line, float *current,
                                 float *target, unsigned int *reports)
{
    const char *p = line;
    float cur = 0.0f;
    float set = 0.0f;
    int consumed = 0;

    if (parse_temperature_pair(line, "B:", current, target)) {
        (*reports)++;
        return 1;
    }

    while ((p = strchr(p, 'B')) != NULL) {
        const char *v = p + 1;
        if (*v == '-' || *v == '+' || isdigit((unsigned char)*v)) {
            if (sscanf(v, "%f/%f%n", &cur, &set, &consumed) == 2 &&
                consumed > 0 && v[consumed] == '@') {
                *current = cur;
                *target = set;
                (*reports)++;
                return 1;
            }
        }
        p++;
    }

    return 0;
}

static int parse_topcap_temperature(const char *line, float *current,
                                    bool *present)
{
    const char *p = line;
    int topcap_present = 0;
    float cur = 0.0f;
    int consumed = 0;

    while ((p = strchr(p, 't')) != NULL) {
        const char *v = p + 1;
        if (isdigit((unsigned char)*v) &&
            sscanf(v, "%d/%f%n", &topcap_present, &cur, &consumed) == 2 &&
            consumed > 0) {
            *present = topcap_present == 1;
            *current = cur;
            return 1;
        }
        p++;
    }

    return 0;
}

static int contains_home_distance_marker(const char *line)
{
    char compact[64];
    size_t ci = 0;

    if (!line)
        return 0;

    for (size_t i = 0; line[i] && ci + 1 < sizeof(compact); i++) {
        if (isalnum((unsigned char)line[i]))
            compact[ci++] = (char)tolower((unsigned char)line[i]);
    }
    compact[ci] = '\0';

    return strstr(compact, "homedistance") != NULL ||
           strstr(compact, "g28distance") != NULL;
}

static int parse_axis_value(const char *line, char axis, float *out)
{
    const char *p = line;

    while ((p = strchr(p, axis)) != NULL) {
        const char *v = p + 1;
        while (*v && isspace((unsigned char)*v))
            v++;
        if (*v == ':' || *v == '=')
            v++;
        else {
            p++;
            continue;
        }
        while (*v && isspace((unsigned char)*v))
            v++;
        if (sscanf(v, "%f", out) == 1)
            return 1;
        p++;
    }

    return 0;
}

static int parse_prefixed_value(const char *line, const char *key, float *out)
{
    const char *p;

    if (!line || !key || !out)
        return 0;
    p = strstr(line, key);
    if (!p)
        return 0;
    p += strlen(key);
    if (*p == ':' || *p == '=')
        p++;
    while (*p && isspace((unsigned char)*p))
        p++;
    return sscanf(p, "%f", out) == 1;
}

static int parse_home_distance(const char *line, deneb_status_t *status)
{
    float x = status->home_x;
    float y = status->home_y;
    float z = status->home_z;
    int matched = 0;

    if (!contains_home_distance_marker(line))
        return 0;

    matched |= parse_axis_value(line, 'X', &x);
    matched |= parse_axis_value(line, 'Y', &y);
    matched |= parse_axis_value(line, 'Z', &z);
    matched |= parse_axis_value(line, 'x', &x);
    matched |= parse_axis_value(line, 'y', &y);
    matched |= parse_axis_value(line, 'z', &z);
    if (!matched)
        return 0;

    status->home_x = x;
    status->home_y = y;
    status->home_z = z;
    status->home_distance_valid = true;
    return 1;
}

static void copy_until_marker(const char *src, const char *marker,
                              char *out, size_t out_sz)
{
    size_t len;

    if (!src || !out || out_sz == 0)
        return;

    len = marker && strstr(src, marker) ?
        (size_t)(strstr(src, marker) - src) : strlen(src);
    while (len > 0 && isspace((unsigned char)src[len - 1]))
        len--;
    if (len >= out_sz)
        len = out_sz - 1;
    memcpy(out, src, len);
    out[len] = '\0';
}

static const char *after_label(const char *line, const char *label)
{
    size_t n = strlen(label);
    return strncmp(line, label, n) == 0 ? line + n + strspn(line + n, " \t") : NULL;
}

/* The carried 1.5.3 controller starts at PCB_ID. The public Connect
 * source also sends MACHINE_TYPE. Validate the entire line either way. */
static int parse_connect_identity(const char *type, const char *board,
                                  deneb_status_t *status)
{
    size_t n = type ? strcspn(type, " \t") : 0;
    if (type && (!n || n >= sizeof(status->machine_type)))
        return 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)type[i];
        if (c > 127 || (!isalnum(c) && !strchr("-_.", c)))
            return 0;
    }

    if (type)
        board = after_label(type + n + strspn(type + n, " \t"), "PCB_ID:");
    if (!board || !isdigit((unsigned char)*board))
        return 0;
    char *end;
    errno = 0;
    long id = strtol(board, &end, 10);
    if (errno || id > INT_MAX || (*end != ' ' && *end != '\t'))
        return 0;

    const char *build = after_label(end + strspn(end, " \t"), "BUILD:");
    if (!build || *build++ != '"')
        return 0;
    const char *quote = strchr(build, '"');
    if (!quote || quote[1 + strspn(quote + 1, " \t\r\n")])
        return 0;
    size_t len = (size_t)(quote - build);
    if (len >= sizeof(status->firmware) || strspn(build, " ") == len)
        return 0;
    for (size_t i = 0; i < len; ++i)
        if (!isprint((unsigned char)build[i]))
            return 0;

    if (type) {
        memcpy(status->machine_type, type, n);
        status->machine_type[n] = '\0';
    } else if (status->machine_type[0]) {
        /* Never combine a shorter response with an earlier machine name. */
        return 1;
    }
    status->pcb_id = (int)id;
    status->pcb_id_valid = true;
    memcpy(status->firmware, build, len);
    status->firmware[len] = '\0';
    return 1;
}

static int parse_version_line(const char *line, deneb_status_t *status)
{
    line += strspn(line, " \t");
    const char *echo = after_label(line, "echo:");
    if (echo)
        line = echo;
    const char *type = after_label(line, "MACHINE_TYPE:");
    const char *board = after_label(line, "PCB_ID:");
    if (type || board)
        return parse_connect_identity(type, board, status);

    const char *firmware = strstr(line, "FIRMWARE_NAME:");
    if (firmware) {
        /* A generic banner cannot replace a complete Connect report. */
        firmware += strlen("FIRMWARE_NAME:");
        firmware += strspn(firmware, " \t");
        if (!status->pcb_id_valid)
            copy_until_marker(firmware, " SOURCE_CODE_URL:", status->firmware,
                              sizeof(status->firmware));
        return 1;
    }

    if (strstr(line, "Cap:"))
        return 1;

    return 0;
}

deneb_status_parse_result_t deneb_status_parse_marlin_line(deneb_status_t *status,
                                                           const char *line)
{
    float x, y, z, e;

    if (!status || !line || !*line)
        return DENEB_PARSE_NO_MATCH;

    if ((strstr(line, "Error:") || strstr(line, "!!") || strstr(line, "Fault")) &&
        !deneb_error_line_is_recoverable_serial(line)) {
        /* A complaint about one packet, even our own temperature request,
         * never replaces the fault that already stopped the printer. */
        if ((status->fault || status->state == DENEB_PRINT_STATE_ERROR) &&
            strstr(line, "ProtoError:"))
            return DENEB_PARSE_FAULT;
        status->fault = true;
        status->error = deneb_error_from_marlin_line(line);
        status->state = DENEB_PRINT_STATE_ERROR;
        snprintf(status->req, sizeof(status->req), "%s",
                 deneb_print_control_req_for_phase(DENEB_PRINT_PHASE_ERROR));
        return DENEB_PARSE_FAULT;
    }

    if (parse_version_line(line, status)) {
        return DENEB_PARSE_VERSION;
    }

    int parsed_temp = parse_head_temperature(line, &status->head_t_cur,
                                             &status->head_t_set);
    if (parsed_temp) {
        /* Heater waits can overwrite the displayed setpoint. Keep the
         * actual reported target for a fresh Resume confirmation. */
        status->head_report_target = parsed_temp == 2 ? status->head_t_set : NAN;
        status->head_report_count++;
    }
    parsed_temp |= parse_bed_temperature(line, &status->bed_t_cur,
                                         &status->bed_t_set, &status->bed_report_count);
    parsed_temp |= parse_topcap_temperature(line, &status->topcap_t_cur,
                                            &status->topcap_present);
    if (parsed_temp) {
        return DENEB_PARSE_TEMPERATURE;
    }

    if (parse_home_distance(line, status))
        return DENEB_PARSE_HOME_DISTANCE;

    const char *cursor = line;
    if (parse_position_field(&cursor, 'X', &x) &&
        parse_position_field(&cursor, 'Y', &y) &&
        parse_position_field(&cursor, 'Z', &z) &&
        parse_position_field(&cursor, 'E', &e)) {
        status->x = x;
        status->y = y;
        status->z = z;
        status->e = e;
        (void)parse_prefixed_value(line, "R0", &status->r0);
        status->position_report_count++;
        return DENEB_PARSE_POSITION;
    }

    return DENEB_PARSE_NO_MATCH;
}
