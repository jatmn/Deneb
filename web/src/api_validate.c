/* SPDX-License-Identifier: MPL-2.0 */
#include "api_printer.h"
#include "json_writer.h"
#include "print_job_file.h"
#include "print_profile.h"
#include "print_state_rules.h"
#include "print_utf8.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* A single form field. Never open the submitted text as a path or spool a job. */
static int decode_file(const http_request_t *req, char out[HTTP_MAX_BODY])
{
    static const char type[] = "application/x-www-form-urlencoded";
    const size_t n = sizeof(type) - 1;
    if (strncasecmp(req->content_type, type, n) ||
        (req->content_type[n] && req->content_type[n] != ';') ||
        req->body_len <= 5 || req->body_len >= HTTP_MAX_BODY || memcmp(req->body, "file=", 5))
        return -1;

    size_t used = 0;
    for (int i = 5; i < req->body_len; i++) {
        unsigned char c = req->body[i];
        if (c == '&') return -1;
        if (c == '+') c = ' ';
        else if (c == '%') {
            if (i + 2 >= req->body_len || !isxdigit((unsigned char)req->body[i + 1]) ||
                !isxdigit((unsigned char)req->body[i + 2])) return -1;
            char hex[] = {req->body[i + 1], req->body[i + 2], 0};
            c = (unsigned char)strtoul(hex, NULL, 16);
            i += 2;
        }
        if ((c < 32 && c != '\r' && c != '\n' && c != '\t') || c == 127)
            return -1;
        out[used++] = (char)c;
    }
    out[used] = 0;
    for (const unsigned char *p = (unsigned char *)out; *p;) {
        size_t len = *p < 128 ? 1 : utf8_character_length(p);
        if (!len) return -1;
        p += len;
    }
    return 0;
}

static void fault(json_writer_t *w, const char *code, const char *level, const char *message)
{
    json_obj_open(w);
    json_str(w, "fault_code", code);
    json_str(w, "fault_level", level);
    json_str(w, "message", message);
    json_str(w, "data", "");
    json_obj_close(w);
}

enum field {
    MIN_X, MIN_Y, MIN_Z, MAX_X, MAX_Y, MAX_Z,
    FLAVOR, VERSION, MACHINE, GENERATOR, GENERATOR_VERSION, BUILD_DATE,
    TIME_SECONDS, BED, VOLUME, HOTEND, NOZZLE, MATERIAL, FIELD_COUNT
};

static const char *const names[FIELD_COUNT] = {
    "PRINT.SIZE.MIN.X", "PRINT.SIZE.MIN.Y", "PRINT.SIZE.MIN.Z",
    "PRINT.SIZE.MAX.X", "PRINT.SIZE.MAX.Y", "PRINT.SIZE.MAX.Z",
    "FLAVOR", "HEADER_VERSION", "TARGET_MACHINE.NAME", "GENERATOR.NAME",
    "GENERATOR.VERSION", "GENERATOR.BUILD_DATE", "PRINT.TIME",
    "BUILD_PLATE.INITIAL_TEMPERATURE", "EXTRUDER_TRAIN.0.MATERIAL.VOLUME_USED",
    "EXTRUDER_TRAIN.0.INITIAL_TEMPERATURE", "EXTRUDER_TRAIN.0.NOZZLE.DIAMETER",
    "EXTRUDER_TRAIN.0.MATERIAL.GUID"
};

static int field_index(const char *key)
{
    static const char *const bounds[] = {
        "PRINT.MIN.X", "PRINT.MIN.Y", "PRINT.MIN.Z", "PRINT.MAX.X", "PRINT.MAX.Y", "PRINT.MAX.Z"
    };
    static const char *const cura[] = {"MINX", "MINY", "MINZ", "MAXX", "MAXY", "MAXZ"};
    for (int i = 0; i < FIELD_COUNT; i++)
        if (!strcasecmp(key, names[i])) return i;
    for (int i = MIN_X; i <= MAX_Z; i++)
        if (!strcasecmp(key, bounds[i]) || !strcasecmp(key, cura[i])) return i;
    if (!strcasecmp(key, "TIME")) return TIME_SECONDS;
    if (!strcasecmp(key, "material_guid")) return MATERIAL;
    if (!strcasecmp(key, "nozzle_size") || !strcasecmp(key, "NOZZLE_DIAMETER")) return NOZZLE;
    return -1;
}

static void invalid_field(json_writer_t *w, int field)
{
    char message[128];
    snprintf(message, sizeof(message), "Missing, invalid or repeated header field %s", names[field]);
    fault(w, "HEADER_MISSING_ITEM", "ERROR", message);
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len && isspace((unsigned char)s[len - 1])) s[--len] = 0;
    return s;
}

static int decimal(const char *value, float *out)
{
    if (!value || !*value || value[strspn(value, "+-0123456789.eE")]) return -1;
    char *end;
    errno = 0;
    *out = strtof(value, &end);
    return errno || *end || !isfinite(*out) ? -1 : 0;
}

/* Return the field to correct, or -1 if no field-specific error remains. */
static int validate(char *text, json_writer_t *w)
{
    const char *value[FIELD_COUNT] = {0};
    int lines = 0;
    char *next;
    for (char *line = strtok_r(text, "\r\n", &next); line; line = strtok_r(NULL, "\r\n", &next)) {
        line = trim(line);
        if (!*line) continue;
        if (*line != ';' || !strncasecmp(line, ";LAYER:", 7) ||
            !strcasecmp(line, ";END_OF_HEADER")) break;
        if (++lines > 100) {
            fault(w, "HEADER_MISSING_ITEM", "ERROR", "G-code header exceeds 100 lines");
            return -1;
        }
        char *colon = strchr(line, ':');
        if (!colon) continue;
        *colon = 0;
        char *key = trim(line + 1);
        if (!strncasecmp(key, "EXTRUDER_TRAIN.", 15) && strncmp(key + 15, "0.", 2)) {
            fault(w, "NOZZLE_AMOUNT_MISMATCH", "ERROR", "This printer has only extruder 0");
            return -1;
        }
        int i = field_index(key);
        if (i < 0) continue;
        if (value[i]) return i;
        value[i] = trim(colon + 1);
    }

    if (!value[FLAVOR]) {
        fault(w, "HEADER_NOT_PRESENT", "ERROR", "Start with a Griffin or UltiGCode header");
        return -1;
    }
    int griffin = !strcmp(value[FLAVOR], "Griffin");
    if (!griffin && strcmp(value[FLAVOR], "UltiGCode")) return FLAVOR;
    if (griffin) {
        for (int i = VERSION; i <= NOZZLE; i++)
            if (!value[i] || !*value[i]) return i;
        if (strcmp(value[VERSION], "0.1")) return VERSION;
        const char *time = value[TIME_SECONDS];
        errno = 0;
        if (time[strspn(time, "0123456789")] || strtoul(time, NULL, 10) > INT_MAX || errno)
            return TIME_SECONDS;
        for (int i = BED; i <= HOTEND; i++) {
            float number;
            if (decimal(value[i], &number) || number < 0) return i;
        }
    }

    deneb_print_job_file_metadata_t meta = {.has_bounds = 1};
    float *bounds[] = {&meta.min_x, &meta.min_y, &meta.min_z, &meta.max_x, &meta.max_y, &meta.max_z};
    for (int i = MIN_X; i <= MAX_Z; i++) {
        if (decimal(value[i], bounds[i])) return i;
        meta.bounds_field_mask |= 1u << i;
    }
    char error[256];
    if (deneb_print_job_file_check_build_volume(&meta, error, sizeof(error)) < 0)
        fault(w, "MACHINE_TOO_SMALL_FOR_GCODE", "ERROR", error);

    if (value[MATERIAL]) {
        if (!deneb_print_is_cluster_guid(value[MATERIAL])) return MATERIAL;
        deneb_print_profile_materials_t materials;
        deneb_print_profile_read_materials(&materials);
        if (!deneb_print_is_cluster_guid(materials.confirmed))
            fault(w, "MATERIAL_NOT_LOADED", "WARNING", "Check the loaded material");
        else if (!deneb_print_profile_same_material(materials.confirmed, value[MATERIAL]))
            fault(w, "GUID_MISMATCH", "WARNING", "Load the material specified in the header");
    }
    if (value[NOZZLE]) {
        float diameter, current;
        if (decimal(value[NOZZLE], &diameter) || diameter <= 0) return NOZZLE;
        char loaded[24];
        deneb_print_profile_read_loaded_nozzle_size(loaded, sizeof(loaded));
        if (decimal(loaded, &current) || current != diameter)
            fault(w, "NOZZLE_MISMATCH", "WARNING", "Check the installed nozzle diameter");
    }
    return -1;
}

void api_printer_validate_post(const http_request_t *req, http_response_t *resp)
{
    char text[HTTP_MAX_BODY];
    if (decode_file(req, text)) {
        resp->status_code = 400;
        api_http_set_body_str(resp, "{\"message\":\"Send one form-encoded file of plain UTF-8 G-code\"}");
        return;
    }

    /* At most three entries: volume, material, nozzle. No raw fields are echoed. */
    char result[1536];
    json_writer_t w;
    json_init(&w, result, sizeof(result));
    json_arr_open(&w);
    int bad = validate(text, &w);
    if (bad >= 0) invalid_field(&w, bad);
    json_arr_close(&w);
    api_http_set_body(resp, result, json_len(&w));
}
