/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Deneb extension endpoints. /api/v1/deneb/*
 * SSE events, version info, setup, session auth.
 */

#include "api_deneb.h"
#include "backend_zmq.h"
#include "json_field.h"
#include "json_writer.h"
#include "pending_job_file.h"
#include "print_history.h"
#include "print_record.h"
#include "command_format.h"
#ifdef DENEB_IMAGE_STORAGE
#include "history_queue.h"
#include "update_notice.h"
#endif
#include "print_job_summary.h"
#include "system_language.h"
#ifdef DENEB_IMAGE_STORAGE
#include "image_platform.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>

#include "api_auth.h"
#include "web_pairing.h"

#ifndef DENEB_API_LOCALE_DIR
#define DENEB_API_LOCALE_DIR "/www/deneb/locales"
#endif

static void generate_token(char *out, size_t len)
{
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "api_deneb: /dev/urandom unavailable!\n");
        for (size_t i = 0; i < len - 1; i++) out[i] = '0';
    } else {
        unsigned char buf[64];
        ssize_t r = read(fd, buf, sizeof(buf));
        close(fd);
        if (r < 0) r = 0;
        for (size_t i = 0; i < len - 1 && i < (size_t)r; i++)
            out[i] = "0123456789abcdef"[buf[i] & 0x0f];
    }
    out[len - 1] = '\0';
}

/* SSE: /api/v1/deneb/events */
void api_deneb_events_get(const http_request_t *req, http_response_t *resp)
{
    /* Validate token from query param if auth is enabled */
    if (!api_auth_is_disabled()) {
        const char *token = strstr(req->query, "token=");
        if (token) {
            token += 6;
            char tok[64];
            size_t i = 0;
            while (token[i] && token[i] != '&' && i < sizeof(tok) - 1) { tok[i] = token[i]; i++; }
            tok[i] = '\0';
            if (!api_auth_validate_token(tok)) {
                resp->status_code = 401;
                api_http_set_body_str(resp, "event: error\ndata: {\"message\":\"Unauthorized\"}\n\n");
                return;
            }
        } else {
            resp->status_code = 401;
            api_http_set_body_str(resp, "event: error\ndata: {\"message\":\"Unauthorized\"}\n\n");
            return;
        }
    }

    size_t len;
    uint64_t revision;
    const char *event = backend_zmq_get_status_event(&len, &revision);
    if (event)
        api_http_set_body(resp, event, len);
    if (!event || !resp->body) {
        resp->status_code = 500;
        api_http_set_body_str(resp, "{\"message\":\"Status unavailable\"}");
        return;
    }

    resp->sse_revision = revision;
    resp->keep_alive = 1;
    strcpy(resp->content_type, "text/event-stream");
}

/* Version: /api/v1/deneb/version */
void api_deneb_version_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[512];
    json_writer_t w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w);
    json_str(&w, "deneb_version", DENEB_VERSION);
#ifdef DENEB_IMAGE_STORAGE
    char platform[80];
    deneb_image_platform(platform, sizeof(platform));
    json_str(&w, "image_platform", platform);
#endif
    json_str(&w, "api_version", "1.0.0");
    json_str(&w, "printer_type", "Ultimaker 2+ Connect");
    json_bool(&w, "setup_complete", api_auth_is_setup_complete());
#ifdef DENEB_WEB_PAIR_PATH
    json_bool(&w, "pairing_required", api_auth_is_disabled());
#endif
    json_obj_close(&w);
    json_len(&w);
    api_http_set_body_str(resp, buf);
}

void api_deneb_print_backend_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[512];
    deneb_print_backend_t route_backend = backend_zmq_get_print_backend();
    const char *backend = backend_zmq_get_print_backend_name();
    json_writer_t w;

    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w);
    json_str(&w, "print_backend", backend);
    json_str(&w, "status_url", backend_zmq_get_print_backend_status_url());
    json_str(&w, "command_url", backend_zmq_get_print_backend_command_url());
    json_bool(&w, "native_printsvc",
              deneb_print_backend_is_native(route_backend));
    json_bool(&w, "native_only_route",
              deneb_print_backend_is_native(route_backend));
    json_obj_close(&w);
    json_len(&w);
    api_http_set_body_str(resp, buf);
}

/* Only the installed image's HTTPS proxy can mark a request secure.
 * The status image has no TLS listener. Preserve stock-based builds. */
static int require_image_https(const http_request_t *req, http_response_t *resp)
{
    (void)req;
#ifdef DENEB_IMAGE_ADMIN
    if (req->image_https)
        return 1;
#elif !defined(DENEB_WEB_PAIR_PATH)
    return 1;
#endif
    resp->status_code = 403;
    api_http_set_body_str(resp, "{\"message\":\"HTTPS required\"}");
    return 0;
}

/* Setup: /api/v1/deneb/setup (POST) */
void api_deneb_setup_post(const http_request_t *req, http_response_t *resp)
{
    if (!require_image_https(req, resp))
        return;
    /*
     * Body: {"password": "...", "auth_required": true/false}
     * Or:   {"password": "..."} (defaults to auth_required: true)
     *
     * After initial setup, requires valid auth token to change settings.
     */
    int already_setup = api_auth_is_setup_complete();

    if (already_setup && !api_http_check_auth(req)) {
        resp->status_code = 401;
        api_http_set_body_str(resp, "{\"message\":\"Unauthorized\"}");
        return;
    }

    const char *body = req->body;

    char password[128];
    int has_password = (deneb_json_get_value(body, "password", password, sizeof(password)) == 0);

    /* Parse auth_required */
    int auth_required = 1; /* default: enable auth */
    deneb_json_get_bool_value(body, "auth_required", &auth_required);

    if (auth_required && (!has_password || password[0] == '\0') && !api_auth_has_password()) {
        resp->status_code = 400;
        api_http_set_body_str(resp, "{\"message\":\"Missing password field\"}");
        return;
    }

#ifdef DENEB_WEB_PAIR_PATH
    /* Open Access does not confer permission to choose new credentials. */
    if (api_auth_is_disabled()) {
        char code[32];
        if (deneb_json_get_value(body, "pairing_code", code, sizeof(code)) ||
            !web_pair_consume(code)) {
            resp->status_code = 403;
            api_http_set_body_str(resp, "{\"message\":\"Use a fresh console pairing code\"}");
            return;
        }
    }
#endif

    /* Store password when supplied; auth-only updates can reuse the current hash. */
    if (auth_required && has_password && password[0] != '\0') {
        api_auth_set_password(password);
    }
    api_auth_set_setup_complete();
    api_auth_set_disabled(!auth_required);

    /* Generate session token for immediate use */
    char token[64];
    generate_token(token, sizeof(token));
    api_auth_add_session_token(token, 30);

    char buf[160];
    json_writer_t w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w);
    json_str(&w, "token", token);
    json_int(&w, "expires", (long long)(time(NULL) + 30 * 86400));
    json_bool(&w, "auth_enabled", auth_required);
    json_obj_close(&w);
    json_len(&w);
    api_http_set_body_str(resp, buf);
}

/* Auth: /api/v1/deneb/auth (POST) */
void api_deneb_auth_post(const http_request_t *req, http_response_t *resp)
{
    if (!require_image_https(req, resp))
        return;
    /*
     * Body: {"password": "..."}
     * Returns: {"token": "...", "expires": ...}
     */
    const char *body = req->body;

    char password[128];
    if (deneb_json_get_value(body, "password", password, sizeof(password)) < 0) {
        resp->status_code = 400;
        api_http_set_body_str(resp, "{\"message\":\"Missing password\"}");
        return;
    }

    if (!api_auth_check_password(password)) {
        resp->status_code = 401;
        api_http_set_body_str(resp, "{\"message\":\"Invalid password\"}");
        return;
    }

    char token[64];
    generate_token(token, sizeof(token));
    api_auth_add_session_token(token, 30);

    char buf[160];
    json_writer_t w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w);
    json_str(&w, "token", token);
    json_int(&w, "expires", (long long)(time(NULL) + 30 * 86400));
    json_obj_close(&w);
    json_len(&w);
    api_http_set_body_str(resp, buf);
}

/* Locale: /api/v1/deneb/locale/{lang} (GET) */
void api_deneb_locale_get(const http_request_t *req, http_response_t *resp)
{
    /* Extract lang from path: /api/v1/deneb/locale/{lang} */
    const char *lang = req->path + strlen("/api/v1/deneb/locale/");
    if (!*lang) lang = "en";

    /* Sanitize: only allow alphanumeric and hyphens */
    char safe_lang[16];
    size_t i = 0;
    while (*lang && i < sizeof(safe_lang) - 1 &&
           ((*lang >= 'a' && *lang <= 'z') || (*lang >= 'A' && *lang <= 'Z') ||
            (*lang >= '0' && *lang <= '9') || *lang == '-')) {
        safe_lang[i++] = *lang++;
    }
    safe_lang[i] = '\0';
    if (i == 0) { resp->status_code = 404; api_http_set_body_str(resp, "{}"); return; }

    char path[128];
    snprintf(path, sizeof(path), DENEB_API_LOCALE_DIR "/%s.json", safe_lang);

    FILE *f = fopen(path, "r");
    if (!f) {
        resp->status_code = 404;
        api_http_set_body_str(resp, "{\"message\":\"Locale not found\"}");
        return;
    }

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);

    /* Cap at 64KB to prevent OOM on corrupted files */
    if (sz < 0 || sz > 65536) {
        fclose(f);
        resp->status_code = 500;
        api_http_set_body_str(resp, "{}");
        return;
    }

    char *buf = malloc((size_t)sz + 1);
    if (buf) {
        size_t n = fread(buf, 1, (size_t)sz, f);
        buf[n] = '\0';
        free(resp->body);
        resp->body = buf;
        resp->body_len = n;
    } else {
        resp->status_code = 500;
        api_http_set_body_str(resp, "{}");
    }
    fclose(f);
}

/* Config: /api/v1/deneb/config (GET) */
void api_deneb_config_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char lang[16] = "en";
    deneb_system_language_read(lang, sizeof(lang));

    char buf[256];
    json_writer_t w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w);
    json_str(&w, "language", lang);
    json_bool(&w, "auth_enabled", !api_auth_is_disabled());
#ifdef DENEB_IMAGE_ADMIN
    json_bool(&w, "image_admin", req->image_https && api_auth_is_setup_complete());
#endif
#ifdef DENEB_RELEASE_CHECK
    json_bool(&w, "release_check", true);
#endif
#ifdef DENEB_WEB_PAIR_PATH
    json_bool(&w, "pairing_required", api_auth_is_disabled());
#endif
    json_int(&w, "max_sse_clients", 4);
    json_obj_close(&w);
    json_len(&w);
    api_http_set_body_str(resp, buf);
}

void api_deneb_print_jobs_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
#if defined(DENEB_WEB_PAIR_PATH) && !defined(DENEB_IMAGE_ADMIN)
    /* The status-only image has no trusted HTTPS request marker. */
    resp->status_code = 403;
    api_http_set_body_str(resp, "{\"message\":\"Print history unavailable\"}");
    return;
#elif defined(DENEB_WEB_PAIR_PATH)
    /* Route auth also permits unconfigured systems. Keep saved records
     * private until setup explicitly selects a password or Open Access. */
    if (!req->image_https || !api_auth_is_setup_complete()) {
        resp->status_code = 403;
        api_http_set_body_str(resp, "{\"message\":\"Print history unavailable\"}");
        return;
    }
#endif
    enum { PRINT_JOBS_BODY_CAP = 32768, PRINT_JOBS_FILE_CAP = 16384 };
    char *buf = malloc(PRINT_JOBS_BODY_CAP);
    char *file_buf = malloc(PRINT_JOBS_FILE_CAP);
    if (!buf || !file_buf) {
        free(buf);
        free(file_buf);
        resp->status_code = 500;
        api_http_set_body_str(resp, "{\"message\":\"Out of memory\"}");
        return;
    }

    json_writer_t w;
    json_init(&w, buf, PRINT_JOBS_BODY_CAP);
    json_obj_open(&w);

    /* The shared summary treats every error as active and supplies a
     * fallback identity. A failed file check releases the job, while a
     * fault during a print can leave its identity even when inactive. */
    deneb_print_job_summary_t summary;
    backend_zmq_get_job_summary(&summary);
    const printer_state_t *state = backend_zmq_get_state();
    bool has_identity = state->filename[0] || state->uuid[0] ||
                        state->source[0] || state->cloud_job_id[0];
    if (summary.active && (summary.started || !state->has_native_active || has_identity)) {
        char current_buf[512];
        if (deneb_print_job_summary_format_deneb_current_response(
                &summary, current_buf, sizeof(current_buf)) < 0) {
            free(file_buf);
            free(buf);
            resp->status_code = 500;
            api_http_set_body_str(
                resp, "{\"message\":\"Print job response too large\"}");
            return;
        }
        json_raw(&w, "current", current_buf);
    } else {
        json_null(&w, "current");
    }

    /* Pending jobs */
    deneb_pending_job_file_read_default_array_or_empty(file_buf, PRINT_JOBS_FILE_CAP);
    json_raw(&w, "pending", file_buf);

    /* History */
    int history_flags = deneb_print_history_read_default_array_or_empty(
        file_buf, DENEB_PRINT_HISTORY_MAX_BYTES + 1);
    if (history_flags < 0) {
        free(buf);
        free(file_buf);
        resp->status_code = 500;
        api_http_set_body_str(resp, "{\"message\":\"Print history unavailable\"}");
        return;
    }
    json_raw(&w, "history", file_buf);
    if (history_flags & DENEB_HISTORY_BLOCKED)
        json_bool(&w, "history_blocked", true);
    if (history_flags & DENEB_HISTORY_UNAVAILABLE)
        json_bool(&w, "history_unavailable", true);
#ifdef DENEB_IMAGE_STORAGE
    json_int(&w, "history_pending", history_queue_pending());
    json_int(&w, "history_overflow_dropped", history_queue_overflow_dropped());
    json_int(&w, "history_approval_dropped", history_queue_approval_dropped());
    if (history_queue_unconfirmed())
        json_bool(&w, "history_unconfirmed", true);
#endif
    free(file_buf);

    json_obj_close(&w);
    size_t body_len = json_len(&w);
    char *shrunk = realloc(buf, body_len + 1);
    free(resp->body);
    resp->body = shrunk ? shrunk : buf;
    resp->body_len = body_len;
}

static void notice_time(json_writer_t *w, const char *key, long long seconds)
{
    char text[32] = "";
    time_t t = (time_t)seconds;
    struct tm utc;
    if (seconds > 0 && (long long)t == seconds && gmtime_r(&t, &utc))
        strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &utc);
    json_str(w, key, text);
}

/* Notices: /api/v1/deneb/notices. Read only. The print service owns the
 * interrupted-print record and the touchscreen owns the version check. */
void api_deneb_notices_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[1024];
    json_writer_t w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w);
    deneb_print_record_t record;
    if (!backend_zmq_get_state()->print_interrupted) {
        json_null(&w, "print_interrupted");
    } else {
        json_key(&w, "print_interrupted");
        json_obj_open(&w);
        /* The flag comes from the print service. Details need the card. */
        if (deneb_print_record_read_notice(&record) == 1) {
            json_str(&w, "name", record.file);
            json_str(&w, "uuid", record.uuid);
            json_str(&w, "source", record.source);
            json_float(&w, "progress", record.progress_tenths / 10.0);
            json_int(&w, "time_elapsed", record.elapsed);
            json_int(&w, "time_total", record.time_total);
            notice_time(&w, "started_at", record.started_at);
            notice_time(&w, "last_saved_at", record.updated_at);
        }
        json_obj_close(&w);
    }
#ifdef DENEB_IMAGE_STORAGE
    deneb_update_notice_t update;
    int dir = open(DENEB_UPDATE_NOTICE_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir >= 0 && deneb_update_notice_read(dir, &update) == 1) {
        json_key(&w, "update");
        json_obj_open(&w);
        json_str(&w, "version", update.version);
        json_str(&w, "previous", update.previous);
        json_obj_close(&w);
    } else {
        json_null(&w, "update");
    }
    if (dir >= 0)
        close(dir);
#else
    json_null(&w, "update");
#endif
    json_obj_close(&w);
    json_len(&w);
    api_http_set_body_str(resp, buf);
}

/* Dismiss one notice. Never resumes a print, moves or heats. */
void api_deneb_notices_dismiss_post(const http_request_t *req, http_response_t *resp)
{
    char notice[32];
    if (deneb_json_get_value(req->body, "notice", notice, sizeof(notice))) {
        resp->status_code = 400;
        api_http_set_body_str(resp, "{\"message\":\"Missing notice\"}");
        return;
    }
    if (!strcmp(notice, "print_interrupted")) {
        if (backend_zmq_send_command(DENEB_COMMAND_VERB_DISMISS_NOTICE, "{}") != 0) {
            resp->status_code = 409;
            api_http_set_body_str(resp, "{\"message\":\"No notice to dismiss\"}");
            return;
        }
#ifdef DENEB_IMAGE_STORAGE
    } else if (!strcmp(notice, "update")) {
        int dir = open(DENEB_UPDATE_NOTICE_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        int rc = dir >= 0 ? deneb_update_notice_dismiss(dir) : -1;
        if (dir >= 0)
            close(dir);
        if (rc) {
            resp->status_code = 500;
            api_http_set_body_str(resp, "{\"message\":\"Notice could not be removed\"}");
            return;
        }
#endif
    } else {
        resp->status_code = 400;
        api_http_set_body_str(resp, "{\"message\":\"Unknown notice\"}");
        return;
    }
    api_http_set_body_str(resp, "{\"message\":\"Dismissed\"}");
}
