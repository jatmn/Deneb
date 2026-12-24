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
#ifdef DENEB_IMAGE_ADMIN
#include "api_admin.h"
#include "remote_activity.h"
#endif

#include <stdbool.h>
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
#ifdef DENEB_IMAGE_ADMIN
    {"POST", "/api/v1/deneb/admin/ack-file-refusal",               api_admin_ack_file_refusal,1},
    {"POST", "/api/v1/deneb/admin/jog",                            api_jog_prepare,           1},
    {"PUT",  "/api/v1/deneb/admin/jog",                            api_jog_submit,            1},
    {"GET",  "/api/v1/deneb/admin",                                api_admin_get,             1},
    {"POST", "/api/v1/deneb/admin/upload",                         api_upload_reserve_post,   1},
    {"GET",  "/api/v1/deneb/admin/storage",                        api_admin_storage_get,     1},
    {"POST", "/api/v1/deneb/admin/files",                          api_admin_files,           1},
    {"PUT",  "/api/v1/deneb/admin/files",                          api_admin_files,           1},
    {"POST", "/api/v1/deneb/admin/files/inspect",                  api_admin_inspect,         1},
#ifdef DENEB_WEB_USB
    {"POST", "/api/v1/deneb/admin/usb",                            api_admin_usb,             1},
    {"PUT",  "/api/v1/deneb/admin/usb",                            api_admin_usb,             1},
#endif
    {"POST", "/api/v1/deneb/admin/reprint",                        api_admin_reprint,         1},
    {"PUT",  "/api/v1/deneb/admin/conflict",                       api_admin_conflict,        1},
#ifdef DENEB_RELEASE_CHECK
    {"POST", "/api/v1/deneb/admin/release",                        api_admin_release_post,    1},
#endif
    {"PUT",  "/api/v1/deneb/admin/ssh",                            api_admin_ssh_put,         1},
#ifndef DENEB_RAM_PREVIEW
    {"PUT",  "/api/v1/deneb/admin/touch-sound",                    api_admin_touch_sound_put, 1},
#endif
    {"PUT",  "/api/v1/deneb/admin/password",                       api_admin_password_put,    1},
#ifndef DENEB_RAM_PREVIEW
    {"PUT",  "/api/v1/deneb/admin/reject-job-warnings",            api_admin_job_policy_put,  1},
#endif
    {"PUT",  "/api/v1/deneb/admin/wifi",                           api_admin_wifi_put,        1},
    {"GET",  "/api/v1/deneb/admin/activity",                       api_admin_activity_get,    1},
    {"GET",  "/api/v1/deneb/admin/diagnostics",                    api_admin_diagnostics_get, 1},
    {"GET",  "/api/v1/deneb/admin/profile",                        api_admin_profile_get,     1},
    {"POST", "/api/v1/deneb/admin/format",                         api_admin_format_post,     1},
    {"PUT",  "/api/v1/deneb/admin/format",                         api_admin_format_put,      1},
#ifdef DENEB_WEB_RESTART
    {"POST", "/api/v1/deneb/admin/restart",                        api_admin_restart,         1},
    {"PUT",  "/api/v1/deneb/admin/restart",                        api_admin_restart,         1},
#endif
#endif
    {"GET",  "/api/v1/deneb/events",                               api_deneb_events_get,      0},
    {"GET",  "/api/v1/deneb/version",                              api_deneb_version_get,     0},
    {"GET",  "/api/v1/deneb/locale/",                              api_deneb_locale_get,      0},  /* prefix: /deneb/locale/{lang} */
    {"POST", "/api/v1/deneb/setup",                                api_deneb_setup_post,      0},
    {"POST", "/api/v1/deneb/auth",                                 api_deneb_auth_post,       0},
    {"GET",  "/api/v1/deneb/config",                               api_deneb_config_get,      0},
    {"GET",  "/api/v1/deneb/print_jobs",                           api_deneb_print_jobs_get,  1},
    {"GET",  "/api/v1/deneb/print_backend",                        api_deneb_print_backend_get, 0},
    {"GET",  "/api/v1/deneb/notices",                              api_deneb_notices_get,     1},
    {"POST", "/api/v1/deneb/notices/dismiss",                      api_deneb_notices_dismiss_post, 1},

    /* Cura local cluster API endpoints */
    {"GET",  CLUSTER_MATERIALS_PATH,                                api_cluster_materials_get, 0},
    {"POST", CLUSTER_MATERIALS_PATH,                                api_cluster_materials_get, 0},
    {"GET",  CLUSTER_MATERIALS_PATH "/",                            api_cluster_materials_get, 0},
    {"POST", CLUSTER_MATERIALS_PATH "/",                            api_cluster_materials_get, 0},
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

    {NULL, NULL, NULL, 0}
};

void api_http_init(void)
{
    api_auth_init();
}

int api_http_parse(http_request_t *req, const char *raw, size_t len)
{
    const char *body = strstr(raw, "\r\n\r\n");
    if (!body)
        return memchr(raw, '\0', len) ? HTTP_PARSE_ERROR : HTTP_PARSE_MORE;
    body += 4;
    req->body_offset = (size_t)(body - raw);
    int length_seen = 0;

    /* Avoid zeroing the ~4.8 KiB body/path arrays on every HTTP request. */
    req->method[0] = '\0';
    req->path[0] = '\0';
    req->query[0] = '\0';
    req->authorization[0] = '\0';
    req->body[0] = '\0';
    req->body_len = 0;
    req->content_type[0] = '\0';
    req->content_length = 0;
#ifdef DENEB_IMAGE_ADMIN
    req->image_https = 0;
    req->upload_key[0] = 0;
#endif
    req->upload_path[0] = '\0';
    req->upload_size = 0;
    req->multipart_boundary[0] = '\0';
    req->is_multipart = 0;

    /* Parse request line: METHOD PATH HTTP/1.x */
    const char *p = raw;
    const char *line_end = strstr(p, "\r\n");
    const char *end = memchr(p, ' ', (size_t)(line_end - p));
    if (!end || end == p || (size_t)(end - p) >= sizeof(req->method))
        return HTTP_PARSE_ERROR;
    memcpy(req->method, p, (size_t)(end - p));
    req->method[end - p] = '\0';
    p = end + 1;

    /* Path */
    end = memchr(p, ' ', (size_t)(line_end - p));
    if (!end || end == p || (size_t)(end - p) >= sizeof(req->path))
        return HTTP_PARSE_ERROR;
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
    if (line_end - p != 8 || memcmp(p, "HTTP/1.", 7) || (p[7] != '0' && p[7] != '1'))
        return HTTP_PARSE_ERROR;
    p = line_end + 2;

    /* Parse only the headers the API consumes directly. */
    while (p < body - 2) {
        line_end = strstr(p, "\r\n");
        if (!line_end || line_end == p)
            return HTTP_PARSE_ERROR;

        const char *colon = memchr(p, ':', (size_t)(line_end - p));
        if (colon) {
            size_t name_len = (size_t)(colon - p);
            if (!name_len || strcspn(p, " \t\r\n") < name_len)
                return HTTP_PARSE_ERROR;
            const char *val = colon + 1;
            while (val < line_end && (*val == ' ' || *val == '\t')) val++;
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
                /* Header validation takes a bounded form, never a streamed upload. */
                if (bp && strcmp(req->path, "/api/v1/printer/validate_header")) {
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
                if (length_seen++ || val == line_end || !isdigit((unsigned char)*val))
                    return HTTP_PARSE_ERROR;
                while (val < line_end && isdigit((unsigned char)*val)) {
                    int digit = *val++ - '0';
                    if (req->content_length > (HTTP_MAX_CONTENT_LENGTH - digit) / 10)
                        return HTTP_PARSE_ERROR;
                    req->content_length = req->content_length * 10 + digit;
                }
                while (val < line_end && (*val == ' ' || *val == '\t')) val++;
                if (val != line_end)
                    return HTTP_PARSE_ERROR;
            } else if (name_len == 17 && strncasecmp(p, "Transfer-Encoding", 17) == 0) {
                /* The packaged proxy decodes chunked requests before forwarding. */
                return HTTP_PARSE_ERROR;
#ifdef DENEB_IMAGE_ADMIN
            } else if (name_len == 13 && !strncasecmp(p, "X-Deneb-HTTPS", 13)) {
                if (req->image_https || val_len != 1 || *val != '1') return HTTP_PARSE_ERROR;
                req->image_https = 1;
            } else if (name_len == 15 && !strncasecmp(p, "Idempotency-Key", 15)) {
                if (req->upload_key[0] || val_len != UPLOAD_KEY_LEN)
                    return HTTP_PARSE_ERROR;
                memcpy(req->upload_key, val, UPLOAD_KEY_LEN);
                req->upload_key[UPLOAD_KEY_LEN] = 0;
                if (!upload_key_valid(req->upload_key))
                    return HTTP_PARSE_ERROR;
#endif
            } else if (name_len == 13 && strncasecmp(p, "Authorization", 13) == 0 &&
                       !req->authorization[0] && val_len >= 7 &&
                       (strncasecmp(val, "Bearer ", 7) == 0 ||
                        strncasecmp(val, "Digest ", 7) == 0)) {
                /* Keep only the scheme of an oversized value. Part of a Digest
                 * header would look like a wrong password. */
                size_t copy_len = val_len < sizeof(req->authorization) ? val_len : 7;
                memcpy(req->authorization, val, copy_len);
                req->authorization[copy_len] = '\0';
            }
        } else {
            return HTTP_PARSE_ERROR;
        }
        p = line_end + 2;
    }

#ifdef DENEB_IMAGE_ADMIN
    if (req->upload_key[0] && (!req->image_https || !req->is_multipart ||
        strcmp(req->method, "POST") || strcmp(req->path, "/api/v1/print_job")))
        return HTTP_PARSE_ERROR;
#endif
    size_t available = len - req->body_offset;
    if (available > (size_t)req->content_length)
        return HTTP_PARSE_ERROR;
    if (req->is_multipart && !strcmp(req->method, "POST"))
        return req->content_length ? HTTP_PARSE_READY : HTTP_PARSE_ERROR;
    if (req->content_length >= HTTP_MAX_BODY)
        return HTTP_PARSE_ERROR;
    if (available < (size_t)req->content_length)
        return HTTP_PARSE_MORE;

    memcpy(req->body, body, available);
    req->body[available] = '\0';
    req->body_len = (int)available;
    return HTTP_PARSE_READY;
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

#ifdef DENEB_IMAGE_ADMIN
int api_http_reject_unconfigured(const http_request_t *req, http_response_t *resp)
{
    /* The absence of a password is not a choice of Open Access. */
    if (api_auth_is_setup_complete())
        return 0;
    if (!strcmp(req->method, "POST")) {
        if (strcmp(req->path, "/api/v1/print_job") &&
            strcmp(req->path, "/api/v1/printer/heads/0/position"))
            return 0;
    } else if (!strcmp(req->method, "PUT")) {
        if (!strcmp(req->path, "/api/v1/print_job/state")) {
            char action[16];
            if (!deneb_print_action_parse(req->body, action, sizeof(action)) &&
                (deneb_print_action_is_stop(action) || deneb_print_action_is_abort(action)))
                return 0;
        } else if (strncmp(req->path, "/api/v1/printer/", sizeof("/api/v1/printer/") - 1))
            return 0;
    } else {
        return 0;
    }
    deneb_remote_attempt(req->path, req->method, true);
    resp->status_code = 403;
    api_http_set_body_str(resp, "{\"message\":\"Complete Web setup first\",\"outcome\":\"rejected\"}");
    return 1;
}
#endif

void api_http_route(const http_request_t *req, http_response_t *resp)
{
#ifdef DENEB_RAM_PREVIEW
    /* The dashboard needs only telemetry, language strings and version. */
    const char *locale = "/api/v1/deneb/locale/";
    if (strcmp(req->method, "GET") ||
        (strcmp(req->path, "/api/v1/printer") &&
         strcmp(req->path, "/api/v1/deneb/events") &&
         strcmp(req->path, "/api/v1/deneb/version") &&
         strncmp(req->path, locale, strlen(locale)))) {
        handle_not_found(req, resp);
        return;
    }
#endif
    /* Find matching route */
    for (const api_route_t *r = routes; r->method; r++) {
        if (strcmp(r->method, req->method) != 0) continue;
        if (match_path(r->pattern, req->path)) {
#ifdef DENEB_IMAGE_ADMIN
            if (r->requires_auth && api_http_reject_unconfigured(req, resp))
                return;
#endif
            /* Check auth if required */
            bool denied = r->requires_auth && !api_http_check_auth(req);
#ifdef DENEB_IMAGE_ADMIN
            deneb_remote_attempt(r->pattern, r->method, denied);
#endif
            if (denied) {
                if (api_http_refuse_paused(req, resp))
                    return;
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
        case 429: status_text = "Too Many Requests"; break;
        case 500: status_text = "Internal Server Error"; break;
        case 501: status_text = "Not Implemented"; break;
        case 503: status_text = "Service Unavailable"; break;
        case 507: status_text = "Insufficient Storage"; break;
        default: status_text = "OK"; break;
    }

    const char *challenge_prefix = resp->auth_challenge[0] ? "WWW-Authenticate: " : "";
    const char *challenge_end = resp->auth_challenge[0] ? "\r\n" : "";

    int n;
    if (resp->status_code == 204) {
        n = snprintf(buf, cap,
            "HTTP/1.1 %d %s\r\n"
            "Connection: %s\r\n"
            "Cache-Control: no-store\r\n\r\n",
            resp->status_code, status_text,
            resp->keep_alive ? "keep-alive" : "close");
    } else if (resp->sse_revision) {
        n = snprintf(buf, cap,
            "HTTP/1.1 %d %s\r\n"
            "Content-Type: %s\r\n"
            "Connection: keep-alive\r\n"
            "Cache-Control: no-store\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "%s%s%s"
            "\r\n",
            resp->status_code, status_text,
            resp->content_type[0] ? resp->content_type : "text/event-stream",
            challenge_prefix, resp->auth_challenge, challenge_end);
    } else {
        char retry[32] = "";
        if (resp->retry_after)
            snprintf(retry, sizeof(retry), "Retry-After: %u\r\n", resp->retry_after);
        n = snprintf(buf, cap,
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: %s\r\n"
        "Cache-Control: no-store\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "%s%s"
        "%s%s%s"
        "\r\n",
        resp->status_code, status_text,
        resp->content_type[0] ? resp->content_type : "application/json",
        resp->body_len,
        resp->keep_alive ? "keep-alive" : "close",
        resp->catalog_read_only ? "X-Deneb-Material-Catalog: stock-only\r\n" : "",
        retry,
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

int api_http_refuse_paused(const http_request_t *req, http_response_t *resp)
{
    const char *value = api_http_authorization(req);
    return value && strncasecmp(value, "Digest ", 7) == 0 && api_auth_refuse_paused(resp);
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
