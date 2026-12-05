/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * HTTP request parsing, routing, and response serialization.
 * Implements the UltiMaker REST API v1 endpoint map.
 */

#include "api_http.h"
#include "api_printer.h"
#include "api_print_job.h"
#include "api_system.h"
#include "api_materials.h"
#include "api_auth.h"
#include "api_deneb.h"
#include "api_cluster.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

/* Forward declarations for route handlers */
static void handle_not_found(const http_request_t *req, http_response_t *resp);
static void handle_method_not_allowed(const http_request_t *req, http_response_t *resp);

/* Route table */
static const api_route_t routes[] = {
    /* Printer endpoints */
    {"GET",  "/api/v1/printer",                                    api_printer_get,           0},
    {"GET",  "/api/v1/printer/status",                             api_printer_status_get,    0},
    {"GET",  "/api/v1/printer/bed",                                api_printer_bed_get,       0},
    {"GET",  "/api/v1/printer/bed/temperature",                    api_printer_bed_temp_get,  0},
    {"GET",  "/api/v1/printer/bed/type",                           api_printer_bed_type_get,  0},
    {"GET",  "/api/v1/printer/bed/pre_heat",                       api_printer_bed_preheat_get, 0},
    {"GET",  "/api/v1/printer/heads",                              api_printer_heads_get,     0},
    {"GET",  "/api/v1/printer/heads/0",                            api_printer_head_get,      0},
    {"GET",  "/api/v1/printer/heads/0/position",                   api_printer_position_get,  0},
    {"GET",  "/api/v1/printer/heads/0/extruders",                  api_printer_extruders_get, 0},
    {"GET",  "/api/v1/printer/heads/0/extruders/0",                api_printer_extruder_get,  0},
    {"GET",  "/api/v1/printer/heads/0/extruders/0/hotend",         api_printer_hotend_get,    0},
    {"GET",  "/api/v1/printer/heads/0/extruders/0/hotend/temperature", api_printer_hotend_temp_get, 0},
    {"GET",  "/api/v1/printer/heads/0/extruders/0/feeder",         api_printer_feeder_get,    0},
    {"GET",  "/api/v1/printer/heads/0/extruders/0/active_material",api_printer_material_get,  0},
    {"GET",  "/api/v1/printer/led",                                api_printer_led_get,       0},
    {"GET",  "/api/v1/printer/led/brightness",                     api_printer_led_brightness_get, 0},
    {"GET",  "/api/v1/printer/led/hue",                            api_printer_led_hue_get,    0},
    {"GET",  "/api/v1/printer/led/saturation",                     api_printer_led_saturation_get, 0},
    {"GET",  "/api/v1/printer/network",                            api_printer_network_get,   0},

    /* Print job endpoints */
    {"GET",  "/api/v1/print_job",                                  api_print_job_get,         0},
    {"GET",  "/api/v1/print_job/state",                            api_print_job_state_get,   0},
    {"GET",  "/api/v1/print_job/progress",                         api_print_job_progress_get,0},
    {"GET",  "/api/v1/print_job/time_elapsed",                     api_print_job_time_elapsed_get, 0},
    {"GET",  "/api/v1/print_job/time_total",                       api_print_job_time_total_get, 0},
    {"GET",  "/api/v1/print_job/name",                             api_print_job_name_get,    0},
    {"GET",  "/api/v1/print_job/uuid",                             api_print_job_uuid_get,    0},
    {"GET",  "/api/v1/print_job/source",                           api_print_job_source_get,  0},
    {"GET",  "/api/v1/print_job/datetime_started",                 api_print_job_datetime_started_get, 0},
    {"GET",  "/api/v1/print_job/datetime_finished",                api_print_job_datetime_finished_get, 0},

    /* System endpoints */
    {"GET",  "/api/v1/system",                                     api_system_get,            0},
    {"GET",  "/api/v1/system/name",                                api_system_name_get,       0},
    {"GET",  "/api/v1/system/hostname",                            api_system_hostname_get,   0},
    {"GET",  "/api/v1/system/firmware",                            api_system_firmware_get,   0},
    {"GET",  "/api/v1/system/hardware",                            api_system_hardware_get,   0},
    {"GET",  "/api/v1/system/type",                                api_system_type_get,       0},
    {"GET",  "/api/v1/system/variant",                             api_system_variant_get,    0},
    {"GET",  "/api/v1/system/platform",                            api_system_platform_get,   0},
    {"GET",  "/api/v1/system/memory",                              api_system_memory_get,     0},
    {"GET",  "/api/v1/system/uptime",                              api_system_uptime_get,     0},
    {"GET",  "/api/v1/system/language",                            api_system_language_get,   0},
    {"GET",  "/api/v1/system/country",                             api_system_country_get,    0},
    {"GET",  "/api/v1/system/time",                                api_system_time_get,       0},
    {"GET",  "/api/v1/system/guid",                                api_system_guid_get,       0},
    {"GET",  "/api/v1/system/log",                                 api_system_log_get,        0},

    /* Materials endpoints */
    {"GET",  "/api/v1/materials",                                  api_materials_get,         0},

    /* Auth endpoints */
    {"POST", "/api/v1/auth/request",                               api_auth_request_post,     0},
    {"GET",  "/api/v1/auth/check/",                                api_auth_check_get,        0},  /* prefix match */
    {"GET",  "/api/v1/auth/verify",                                api_auth_verify_get,       1},

    /* Ambient temperature */
    {"GET",  "/api/v1/ambient_temperature",                        api_printer_ambient_get,   0},

    /* Air manager */
    {"GET",  "/api/v1/airmanager",                                 api_printer_airmanager_get,0},

    /* Deneb extensions */
    {"GET",  "/api/v1/deneb/events",                               api_deneb_events_get,      0},
    {"GET",  "/api/v1/deneb/version",                              api_deneb_version_get,     0},
    {"GET",  "/api/v1/deneb/locale/",                              api_deneb_locale_get,      0},  /* prefix: /deneb/locale/{lang} */
    {"POST", "/api/v1/deneb/setup",                                api_deneb_setup_post,      0},
    {"POST", "/api/v1/deneb/auth",                                 api_deneb_auth_post,       0},
    {"GET",  "/api/v1/deneb/config",                               api_deneb_config_get,      0},
    {"GET",  "/api/v1/deneb/print_jobs",                           api_deneb_print_jobs_get,  0},
    {"GET",  "/api/v1/deneb/print_backend",                        api_deneb_print_backend_get, 0},

    /* Cura local cluster API endpoints */
    {"GET",  "/cluster-api/v1/materials",                           api_cluster_materials_get, 0},
    {"POST", "/cluster-api/v1/materials",                           api_cluster_materials_get, 0},
    {"GET",  "/cluster-api/v1/materials/",                          api_cluster_materials_get, 0},
    {"POST", "/cluster-api/v1/materials/",                          api_cluster_materials_get, 0},
    {"GET",  "/cluster-api/v1/printers",                            api_cluster_printers_get,  0},
    {"GET",  "/cluster-api/v1/print_jobs",                          api_cluster_print_jobs_get, 0},
    {"POST", "/cluster-api/v1/print_jobs",                          api_cluster_print_jobs_post, 0},
    {"GET",  "/cluster-api/v1/print_jobs/",                         api_cluster_print_job_preview_get, 0},
    {"POST", "/cluster-api/v1/print_jobs/",                         api_cluster_print_jobs_post, 0},
    {"PUT",  "/cluster-api/v1/print_jobs/",                         api_cluster_print_job_action_put, 0},
    {"DELETE", "/cluster-api/v1/print_jobs/",                       api_cluster_print_job_delete, 0},

    /* M7 write endpoints (PUT/POST) */
    {"PUT",  "/api/v1/print_job/state",                            api_print_job_state_put,   1},
    {"POST", "/api/v1/print_job",                                  api_print_job_post,        1},
    {"PUT",  "/api/v1/printer/bed/temperature",                    api_printer_bed_temp_put,  1},
    {"PUT",  "/api/v1/printer/heads/0/extruders/0/hotend/temperature", api_printer_hotend_temp_put, 1},
    {"PUT",  "/api/v1/printer/bed/pre_heat",                       api_printer_bed_preheat_put, 1},
    {"PUT",  "/api/v1/printer/heads/0/position",                   api_printer_position_put,  1},
    {"POST", "/api/v1/printer/heads/0/position",                   api_printer_position_post, 1},
    {"PUT",  "/api/v1/printer/led",                                api_printer_led_put,       1},
    {"PUT",  "/api/v1/printer/led/brightness",                     api_printer_led_brightness_put, 1},
    {"POST", "/api/v1/printer/validate_header",                    api_printer_validate_post, 1},

    /* CORS preflight (OPTIONS) - handled generically below */
    {NULL, NULL, NULL, 0}
};

void api_http_init(void)
{
    api_auth_init();
}

int api_http_parse(http_request_t *req, const char *raw, size_t len)
{
    /* Avoid zeroing the ~4.8 KiB body/path arrays on every HTTP request. */
    req->method[0] = '\0';
    req->path[0] = '\0';
    req->query[0] = '\0';
    req->authorization[0] = '\0';
    req->body[0] = '\0';
    req->body_len = 0;
    req->content_type[0] = '\0';
    req->content_length = 0;
    req->upload_path[0] = '\0';
    req->upload_size = 0;
    req->multipart_boundary[0] = '\0';
    req->is_multipart = 0;

    /* Parse request line: METHOD PATH HTTP/1.x */
    const char *p = raw;
    const char *end = memchr(p, ' ', len);
    if (!end || (size_t)(end - p) >= sizeof(req->method)) return -1;
    memcpy(req->method, p, (size_t)(end - p));
    req->method[end - p] = '\0';
    p = end + 1;

    /* Path */
    end = memchr(p, ' ', (size_t)(raw + len - p));
    if (!end || (size_t)(end - p) >= sizeof(req->path)) return -1;
    memcpy(req->path, p, (size_t)(end - p));
    req->path[end - p] = '\0';

    /* Split query string */
    char *q = strchr(req->path, '?');
    if (q) {
        snprintf(req->query, sizeof(req->query), "%s", q + 1);
        *q = '\0';
    }

    /* Skip to headers */
    p = end + 1;
    const char *line_end = strstr(p, "\r\n");
    if (!line_end) line_end = strstr(p, "\n");
    if (line_end) p = line_end + (line_end[0] == '\r' ? 2 : 1);

    /* Parse only the headers the API consumes directly. */
    while (p < raw + len) {
        line_end = strstr(p, "\r\n");
        if (!line_end) line_end = strstr(p, "\n");
        if (!line_end || line_end == p) break;

        const char *colon = memchr(p, ':', (size_t)(line_end - p));
        if (colon) {
            size_t name_len = (size_t)(colon - p);
            const char *val = colon + 1;
            while (val < line_end && *val == ' ') val++;
            size_t val_len = (size_t)(line_end - val);

            if (name_len == 12 && strncasecmp(p, "Content-Type", 12) == 0) {
                size_t copy_len = val_len < sizeof(req->content_type) - 1 ? val_len : sizeof(req->content_type) - 1;
                memcpy(req->content_type, val, copy_len);
                req->content_type[copy_len] = '\0';
                /* Parse multipart boundary from full header value slice. */
                char ct_buf[HTTP_HEADER_VALUE_SIZE];
                size_t ct_len = val_len < sizeof(ct_buf) - 1 ? val_len : sizeof(ct_buf) - 1;
                memcpy(ct_buf, val, ct_len);
                ct_buf[ct_len] = '\0';
                const char *bp = strstr(ct_buf, "boundary=");
                if (bp) {
                    bp += 9;
                    if (*bp == '"') bp++;
                    const char *bend = strchr(bp, ';');
                    if (!bend) bend = bp + strlen(bp);
                    if (bend > bp && bend[-1] == '"') bend--;
                    size_t blen = (size_t)(bend - bp);
                    if (blen >= sizeof(req->multipart_boundary)) blen = sizeof(req->multipart_boundary) - 1;
                    memcpy(req->multipart_boundary, bp, blen);
                    req->multipart_boundary[blen] = '\0';
                    req->is_multipart = 1;
                }
            } else if (name_len == 14 && strncasecmp(p, "Content-Length", 14) == 0) {
                char cl_buf[32];
                size_t cl_len = val_len < sizeof(cl_buf) - 1 ? val_len : sizeof(cl_buf) - 1;
                memcpy(cl_buf, val, cl_len);
                cl_buf[cl_len] = '\0';
                long cl = strtol(cl_buf, NULL, 10);
                req->content_length =
                    (cl < 0 || cl > HTTP_MAX_CONTENT_LENGTH) ? 0 : (int)cl;
            } else if (name_len == 13 && strncasecmp(p, "Authorization", 13) == 0 &&
                       !req->authorization[0] && val_len >= 7 &&
                       (strncasecmp(val, "Bearer ", 7) == 0 ||
                        strncasecmp(val, "Digest ", 7) == 0)) {
                size_t copy_len = val_len < sizeof(req->authorization) - 1 ? val_len : sizeof(req->authorization) - 1;
                memcpy(req->authorization, val, copy_len);
                req->authorization[copy_len] = '\0';
            }
        }

        p = line_end + (line_end[0] == '\r' ? 2 : 1);
    }

    /* Find body (after double CRLF) */
    const char *body_start = strstr(raw, "\r\n\r\n");
    if (!body_start) body_start = strstr(raw, "\n\n");
    if (body_start) {
        body_start += (body_start[0] == '\r' ? 4 : 2);
        size_t body_avail = (size_t)(raw + len - body_start);
        if (body_avail >= HTTP_MAX_BODY) body_avail = HTTP_MAX_BODY - 1;
        memcpy(req->body, body_start, body_avail);
        req->body[body_avail] = '\0';
        req->body_len = (int)body_avail;
    }

    return 0;
}

static int match_path(const char *pattern, const char *path)
{
    /* Exact match */
    if (strcmp(pattern, path) == 0) return 1;
    /* Prefix match for patterns ending with / */
    size_t plen = strlen(pattern);
    if (plen > 0 && pattern[plen - 1] == '/') {
        return strncmp(pattern, path, plen) == 0;
    }
    return 0;
}

void api_http_route(const http_request_t *req, http_response_t *resp)
{
    /* Find matching route */
    for (const api_route_t *r = routes; r->method; r++) {
        if (strcmp(r->method, req->method) != 0) continue;
        if (match_path(r->pattern, req->path)) {
            /* Check auth if required */
            if (r->requires_auth && !api_http_check_auth(req)) {
                resp->status_code = 401;
                /* Send Digest auth challenge so Cura can authenticate */
                char challenge[256];
                snprintf(challenge, sizeof(challenge),
                    "Digest realm=\"%s\", nonce=\"%s\", qop=\"auth\"",
                    api_auth_get_realm(), api_auth_get_nonce());
                strncpy(resp->auth_challenge, challenge, sizeof(resp->auth_challenge) - 1);
                api_http_set_body_str(resp, "{\"message\":\"Unauthorized\"}");
                return;
            }
            r->handler(req, resp);
            return;
        }
    }

    /* Handle OPTIONS for CORS preflight */
    if (strcmp(req->method, "OPTIONS") == 0) {
        resp->status_code = 204;
        return;
    }

    /* Try method mismatch */
    for (const api_route_t *r = routes; r->method; r++) {
        if (strcmp(r->pattern, req->path) == 0) {
            handle_method_not_allowed(req, resp);
            return;
        }
    }

    handle_not_found(req, resp);
}

int api_http_serialize_headers(const http_response_t *resp, char *buf, size_t cap)
{
    const char *status_text;
    switch (resp->status_code) {
        case 200: status_text = "OK"; break;
        case 201: status_text = "Created"; break;
        case 204: status_text = "No Content"; break;
        case 400: status_text = "Bad Request"; break;
        case 401: status_text = "Unauthorized"; break;
        case 403: status_text = "Forbidden"; break;
        case 404: status_text = "Not Found"; break;
        case 405: status_text = "Method Not Allowed"; break;
        case 409: status_text = "Conflict"; break;
        case 500: status_text = "Internal Server Error"; break;
        case 501: status_text = "Not Implemented"; break;
        case 503: status_text = "Service Unavailable"; break;
        default: status_text = "OK"; break;
    }

    const char *challenge_prefix = resp->auth_challenge[0] ? "WWW-Authenticate: " : "";
    const char *challenge_end = resp->auth_challenge[0] ? "\r\n" : "";

    int n;
    if (resp->sse_revision) {
        n = snprintf(buf, cap,
            "HTTP/1.1 %d %s\r\n"
            "Content-Type: %s\r\n"
            "Connection: keep-alive\r\n"
            "Cache-Control: no-store\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "Access-Control-Allow-Origin: *\r\n"
            "Access-Control-Allow-Methods: GET, PUT, POST, DELETE, OPTIONS\r\n"
            "Access-Control-Allow-Headers: Authorization, Content-Type\r\n"
            "%s%s%s"
            "\r\n",
            resp->status_code, status_text,
            resp->content_type[0] ? resp->content_type : "text/event-stream",
            challenge_prefix, resp->auth_challenge, challenge_end);
    } else {
        n = snprintf(buf, cap,
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: %s\r\n"
        "Cache-Control: no-store\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: GET, PUT, POST, DELETE, OPTIONS\r\n"
        "Access-Control-Allow-Headers: Authorization, Content-Type\r\n"
        "%s%s%s"
        "\r\n",
        resp->status_code, status_text,
        resp->content_type[0] ? resp->content_type : "application/json",
        resp->body_len,
        resp->keep_alive ? "keep-alive" : "close",
        challenge_prefix, resp->auth_challenge, challenge_end);
    }

    return n < 0 || (size_t)n >= cap ? -1 : n;
}

void api_http_response_init(http_response_t *resp)
{
    memset(resp, 0, sizeof(*resp));
    resp->status_code = 200;
    strcpy(resp->content_type, "application/json");
}

void api_http_set_body(http_response_t *resp, const char *data, size_t len)
{
    if (resp->body) free(resp->body);
    resp->body = malloc(len + 1);
    if (resp->body) {
        memcpy(resp->body, data, len);
        resp->body[len] = '\0';
        resp->body_len = len;
    } else {
        resp->body_len = 0;
    }
}

void api_http_set_body_str(http_response_t *resp, const char *str)
{
    api_http_set_body(resp, str, strlen(str));
}

const char *api_http_authorization(const http_request_t *req)
{
    return req->authorization[0] ? req->authorization : NULL;
}

int api_http_check_auth(const http_request_t *req)
{
    const char *value = api_http_authorization(req);
    if (value) {
        if (strncasecmp(value, "Bearer ", 7) == 0)
            return api_auth_validate_token(value + 7);
        return api_auth_validate_digest(value + 7, req->method, req->path);
    }
    return api_auth_is_disabled();
}

static void handle_not_found(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    resp->status_code = 404;
    api_http_set_body_str(resp, "{\"message\":\"Not found\"}");
}

static void handle_method_not_allowed(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    resp->status_code = 405;
    api_http_set_body_str(resp, "{\"message\":\"Method not allowed\"}");
}
