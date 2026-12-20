/* SPDX-License-Identifier: MPL-2.0 */
#include "api_admin.h"
#ifdef DENEB_RELEASE_CHECK
#include "release_check.h"
#endif
#include "admin_settings.h"
#include "manual_request.h"
#include "material_workflow.h"
#include "command_format.h"
#include <inttypes.h>
#include "api_auth.h"
#include "api_print_job.h"
#include "backend_zmq.h"
#include "diagnostics_export.h"
#include "json_writer.h"
#include "sd_card.h"
#include "web_pairing.h"

#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <time.h>

static void reject(http_response_t *resp, int code)
{
    resp->status_code = code;
    api_http_set_body_str(resp, "{\"message\":\"Settings unavailable\",\"outcome\":\"rejected\"}");
}

/* Authentication already ran in api_http_route. Only the image's HTTPS
 * proxy supplies this marker. No remote administration before pairing. */
static bool allowed(const http_request_t *req, http_response_t *resp)
{
    if (!req->image_https || !api_auth_is_setup_complete()) {
        reject(resp, 403);
        return false;
    }
    if (resp->admin_action == ADMIN_BUSY) {
        reject(resp, 503);
        return false;
    }
    if (req->query[0] || (strcmp(req->method, "GET") &&
        (strcmp(req->content_type, "text/plain") ||
         req->body_len != (int)strlen(req->body)))) {
        reject(resp, 400);
        return false;
    }
    return true;
}

void api_admin_get(const http_request_t *req, http_response_t *resp)
{
    if (allowed(req, resp)) resp->admin_action = ADMIN_READ;
}

static void read_settings(http_response_t *resp)
{
    deneb_sd_layout_t layout;
    unsigned long long data = 0, logs = 0;
    if (deneb_sd_format_plan(&layout)) {
        data = layout.data_sectors / 2048;
        logs = layout.log_sectors / 2048;
    }
    int ssh = deneb_ssh_running();
    char buf[192];
    json_writer_t w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w);
    if (ssh < 0) json_null(&w, "ssh");
    else json_bool(&w, "ssh", ssh);
    json_int(&w, "data_mib", data);
    json_int(&w, "logs_mib", logs);
    json_bool(&w, "format", deneb_sd_format_supported());
#ifndef DENEB_RAM_PREVIEW
    if (deneb_web_pages_enabled() == 1) {
        int reject_jobs = deneb_reject_job_warnings();
        if (reject_jobs < 0) json_null(&w, "reject_job_warnings");
        else json_bool(&w, "reject_job_warnings", reject_jobs);
    }
#endif
    json_obj_close(&w);
    api_http_set_body(resp, buf, json_len(&w));
}

#ifndef DENEB_RAM_PREVIEW
void api_admin_job_policy_put(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    if (!strcmp(req->body, "on"))
        resp->admin_action = ADMIN_REJECT_WARNINGS;
    else if (!strcmp(req->body, "off"))
        resp->admin_action = ADMIN_ALLOW_WARNINGS;
    else
        reject(resp, 400);
}
#endif

void api_upload_reserve_post(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    if (strcmp(req->body, "reserve"))
        reject(resp, 400);
    else
        resp->admin_action = ADMIN_RESERVE;
}

static void reserve_upload(http_response_t *resp)
{
    char key[UPLOAD_KEY_LEN + 1], body[64];
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    int result = deneb_sd_acquire(&lease);
    if (!result) result = upload_reserve(lease.volume, key);
    deneb_sd_release(&lease);
#else
    /* Host-only HTTPS fixture, isolated working directory. */
    int fd = open(".", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    int result = fd < 0 ? -1 : upload_reserve(fd, key);
    if (fd >= 0) close(fd);
#endif
    if (result) {
        reject(resp, 503);
        return;
    }
    snprintf(body, sizeof(body), "{\"key\":\"%s\"}", key);
    api_http_set_body_str(resp, body);
}

void api_admin_storage_get(const http_request_t *req, http_response_t *resp)
{
    if (allowed(req, resp)) resp->admin_action = ADMIN_STORAGE;
}

/* Bytes a staged print file may use now, by the stager's own rule. A
 * reading only: it never enrolls or mounts a card, and the upload checks
 * again when it stages. */
static void read_storage(http_response_t *resp)
{
    long long units;
    unsigned long unit;
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    int result = deneb_sd_acquire_ready(&lease);
    if (!result) result = api_upload_room(lease.volume, &units, &unit);
    deneb_sd_release(&lease);
#else
    /* Host-only HTTPS fixture, isolated working directory. */
    int fd = open(".", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    int result = fd < 0 ? -1 : api_upload_room(fd, &units, &unit);
    if (fd >= 0) close(fd);
#endif
    if (result) {
        reject(resp, 503);
        return;
    }
    char body[48];
    snprintf(body, sizeof(body), "{\"free_bytes\":%llu}",
             units > 0 ? (unsigned long long)units * unit : 0ULL);
    api_http_set_body_str(resp, body);
}

#ifdef DENEB_RELEASE_CHECK
void api_admin_release_post(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    if (strcmp(req->body, "check"))
        reject(resp, 400);
    else
        resp->admin_action = ADMIN_RELEASE;
}

static void check_release(http_response_t *resp)
{
    char stable[DENEB_RELEASE_SIZE];
    const char *result;
    switch (deneb_check_release(DENEB_VERSION, stable)) {
    case DENEB_RELEASE_NONE: result = "none"; break;
    case DENEB_RELEASE_NEWER: result = "newer"; break;
    case DENEB_RELEASE_CURRENT: result = "current"; break;
    case DENEB_RELEASE_DEVELOPMENT: result = "development"; break;
    default:
        reject(resp, 503);
        return;
    }
    char json[96];
    snprintf(json, sizeof(json), "{\"result\":\"%s\",\"stable\":\"%s\"}", result, stable);
    api_http_set_body_str(resp, json);
}
#endif

void api_admin_ssh_put(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    if (strcmp(req->body, "on") && strcmp(req->body, "off"))
        reject(resp, 400);
    else
        resp->admin_action = !strcmp(req->body, "on") ? ADMIN_SSH_ON : ADMIN_SSH_OFF;
}

/* Two lines of text. A fresh pairing code (empty for a signed-in owner),
 * followed by the exact password. Neither value goes in the URL or argv. */
void api_admin_password_put(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    const char *split = strchr(req->body, '\n');
    if (!split || !deneb_ssh_password_valid(split + 1)) {
        reject(resp, 400);
        return;
    }
    size_t len = strlen(split + 1);
    if (len >= sizeof(resp->admin_password)) {
        reject(resp, 400);
        return;
    }
    if (api_auth_is_disabled()) {
        char code[17] = {0};
        if (split - req->body != 16) {
            reject(resp, 403);
            return;
        }
        memcpy(code, req->body, 16);
        if (!web_pair_consume(code)) {
            reject(resp, 403);
            return;
        }
        resp->admin_action = ADMIN_PAIRED_PASSWORD;
    } else {
        if (split != req->body || strncasecmp(req->authorization, "Bearer ", 7)) {
            reject(resp, 403);
            return;
        }
        resp->admin_action = ADMIN_PASSWORD;
    }
    memcpy(resp->admin_password, split + 1, len + 1);
}

/* The reformat confirmation. Only the event loop (after allowed(), so no
 * worker runs) and the single admin worker touch it; they never overlap.
 * The confirmation is random, single-use and expires; sd_card.c binds its
 * own token to the exact card the warning described. */
#define FORMAT_CONFIRM_SECONDS 60
static struct {
    uint64_t offer, confirmed;
    char confirm[33];
    time_t issued;
    int lock;
} format = { .lock = -1 };

static time_t monotonic_seconds(void)
{
    struct timespec now;
    return clock_gettime(CLOCK_MONOTONIC, &now) ? 0 : now.tv_sec;
}

/* No print, pause, error, pending Stop or manual work, and the printer
 * link is up. Uploads and job admission are excluded by the lock. The
 * printer state belongs to the event loop, so only it calls this. */
static bool format_idle(void)
{
    const printer_state_t *s = backend_zmq_get_state();
    return s && backend_zmq_print_start_allowed() && !backend_zmq_has_active_job() &&
           !s->native_active && !deneb_status_state_has_abort_context(s, 0);
}

static void forget_format(void)
{
    if (format.lock >= 0) close(format.lock);
    memset(&format, 0, sizeof(format));
    format.lock = -1;
}

static void refuse_format(http_response_t *resp)
{
    resp->status_code = 409;
    api_http_set_body_str(resp, "{\"message\":\"Formatting unavailable\",\"outcome\":\"rejected\"}");
}

void api_admin_format_post(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    forget_format();
    if (strcmp(req->body, "prepare"))
        reject(resp, 400);
    else if (!deneb_sd_format_supported() || !format_idle())
        refuse_format(resp);
    else
        resp->admin_action = ADMIN_FORMAT_OFFER;
}

void api_admin_format_put(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    if (strspn(req->body, "0123456789abcdef") != 32 || req->body[32]) {
        reject(resp, 400);
        return;
    }
    uint64_t offer = format.offer;
    bool fresh = offer && monotonic_seconds() - format.issued < FORMAT_CONFIRM_SECONDS;
    bool match = !strcmp(req->body, format.confirm);
    /* Any attempt spends the confirmation, matching or not. */
    forget_format();
    if (!fresh || !match) {
        resp->status_code = 409;
        api_http_set_body_str(resp, "{\"message\":\"Confirmation expired\",\"outcome\":\"expired\"}");
        return;
    }
    /* Take the lock here and check again under it, so nothing that
     * started after the check above can be running when the owner starts.
     * The worker inherits the lock; api_admin_abandon() drops it if the
     * worker never starts. */
    format.lock = deneb_sd_format_lock();
    if (format.lock < 0 || !format_idle()) {
        forget_format();
        refuse_format(resp);
        return;
    }
    format.confirmed = offer;
    resp->admin_action = ADMIN_FORMAT;
}

void api_admin_abandon(http_response_t *resp)
{
    if (resp->admin_action == ADMIN_FORMAT) forget_format();
}

static void offer_format_card(http_response_t *resp)
{
    deneb_sd_layout_t layout;
    unsigned char bytes[16];
    forget_format();
    uint64_t offer = deneb_sd_format_offer(&layout);
    if (!offer || getrandom(bytes, sizeof(bytes), 0) != (ssize_t)sizeof(bytes)) {
        refuse_format(resp);
        return;
    }
    for (size_t i = 0; i < sizeof(bytes); ++i)
        snprintf(format.confirm + 2 * i, 3, "%02x", bytes[i]);
    format.offer = offer;
    format.issued = monotonic_seconds();
    char json[160];
    snprintf(json, sizeof(json),
             "{\"confirm\":\"%s\",\"data_mib\":%llu,\"logs_mib\":%llu,\"expires\":%d}",
             format.confirm, (unsigned long long)(layout.data_sectors / 2048),
             (unsigned long long)(layout.log_sectors / 2048), FORMAT_CONFIRM_SECONDS);
    api_http_set_body_str(resp, json);
}

/* The lock was taken on the event loop before the idle check and is held
 * until the owner has accepted the card again or failed. No print or
 * upload can start meanwhile. */
static void format_card(http_response_t *resp)
{
    uint64_t offer = format.confirmed;
    int lock = format.lock;
    format.confirmed = 0;
    format.lock = -1;
    deneb_sd_state_t state = lock >= 0 ? deneb_sd_format(offer, lock) : DENEB_SD_UNKNOWN;
    if (lock >= 0) close(lock);
    if (state == DENEB_SD_READY) {
        api_http_set_body_str(resp, "{\"formatted\":true}");
    } else {
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"outcome\":\"failed\"}");
    }
}

void api_admin_execute(http_response_t *resp)
{
    bool saved;
    switch (resp->admin_action) {
    case ADMIN_FORMAT_OFFER:
        offer_format_card(resp);
        return;
    case ADMIN_FORMAT:
        format_card(resp);
        return;
    case ADMIN_READ:
        read_settings(resp);
        return;
    case ADMIN_RESERVE:
        reserve_upload(resp);
        return;
#ifndef DENEB_RAM_PREVIEW
    case ADMIN_REJECT_WARNINGS:
    case ADMIN_ALLOW_WARNINGS: {
        if (deneb_web_pages_enabled() != 1) {
            reject(resp, 403);
            return;
        }
        bool enabled = resp->admin_action == ADMIN_REJECT_WARNINGS;
        saved = deneb_set_reject_job_warnings(enabled);
        if (!saved) break;
        api_http_set_body_str(resp, enabled ?
            "{\"saved\":true,\"reject_job_warnings\":true}" :
            "{\"saved\":true,\"reject_job_warnings\":false}");
        return;
    }
#endif
    case ADMIN_STORAGE:
        read_storage(resp);
        return;
#ifdef DENEB_RELEASE_CHECK
    case ADMIN_RELEASE:
        check_release(resp);
        return;
#endif
    case ADMIN_WPA2:
    case ADMIN_WPA3: {
        int result = deneb_wifi_client(resp->admin_ssid, resp->admin_password,
                                       resp->admin_action == ADMIN_WPA3);
        memset(resp->admin_password, 0, sizeof(resp->admin_password));
        memset(resp->admin_ssid, 0, sizeof(resp->admin_ssid));
        if (result == -2) {
            resp->status_code = 503;
            api_http_set_body_str(resp, "{\"outcome\":\"unknown\"}");
        } else if (result < 0) reject(resp, 503);
        else api_http_set_body_str(resp, result == 0 ?
            "{\"saved\":true,\"reload\":true}" : "{\"saved\":true,\"reload\":false}");
        return;
    }
    case ADMIN_PAIRED_PASSWORD:
    case ADMIN_PASSWORD:
        saved = deneb_ssh_password_set(resp->admin_password);
        memset(resp->admin_password, 0, sizeof(resp->admin_password));
        break;
    case ADMIN_SSH_ON:
    case ADMIN_SSH_OFF:
        saved = deneb_ssh_set(resp->admin_action == ADMIN_SSH_ON);
        break;
    default:
        saved = false;
        break;
    }
    if (!saved) {
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"outcome\":\"unknown\"}");
    } else
        api_http_set_body_str(resp, "{\"saved\":true}");
}

/* Two bounded values after the exact mode line. Reject embedded NULs in
 * allowed() before interpreting the text. Only an installed image can apply. */
void api_admin_wifi_put(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    bool sae = !strncmp(req->body, "sae\n", 4);
    if (!sae && strncmp(req->body, "psk2\n", 5)) {
        reject(resp, 400);
        return;
    }
    const char *ssid = req->body + (sae ? 4 : 5);
    const char *split = strchr(ssid, '\n');
    if (!split || (size_t)(split - ssid) >= sizeof(resp->admin_ssid)) {
        reject(resp, 400);
        return;
    }
    memcpy(resp->admin_ssid, ssid, (size_t)(split - ssid));
    resp->admin_ssid[split - ssid] = '\0';
    if (!deneb_wifi_valid(resp->admin_ssid, split + 1)) {
        reject(resp, 400);
        return;
    }
    if (backend_zmq_has_active_job()) {
        reject(resp, 409);
        return;
    }
    memcpy(resp->admin_password, split + 1, strlen(split + 1) + 1);
    resp->admin_action = sae ? ADMIN_WPA3 : ADMIN_WPA2;
}

void api_admin_diagnostics_get(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    char json[DENEB_DIAGNOSTICS_SUMMARY_SIZE];
    int n = deneb_diagnostics_summary(backend_zmq_get_state(), json, sizeof(json));
    if (n < 0)
        reject(resp, 503);
    else
        api_http_set_body(resp, json, (size_t)n);
}

/* Event-loop owned. Bind one confirmation to the sampled setpoint and
 * direction. The service independently checks fresh numbered feedback. */
static struct {
    uint64_t request;
    int target;
    const char *action;
} jog;

static int jog_target(void)
{
    const printer_state_t *s = backend_zmq_get_state();
    if (!s || !s->connected || s->is_printing || s->is_paused || s->has_error ||
        s->nozzle_temp_missing || s->bed_temp_missing || s->bed_temp_set ||
        s->manual_state == DENEB_MANUAL_RUNNING || s->manual_state == DENEB_MANUAL_CANCELLING ||
        !deneb_material_temperature_ready(s->nozzle_temp_cur, s->nozzle_temp_set))
        return 0;
    int target = (int)s->nozzle_temp_set;
    return target == s->nozzle_temp_set ? target : 0;
}

void api_jog_prepare(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    jog.request = 0;
    if (strcmp(req->body, "feed") && strcmp(req->body, "retract")) {
        reject(resp, 400);
        return;
    }
    jog.target = jog_target();
    if (!jog.target || !(jog.request = deneb_manual_request_now())) {
        reject(resp, 409);
        return;
    }
    jog.action = !strcmp(req->body, "feed") ? "feed" : "retract";
    char json[96];
    snprintf(json, sizeof(json), "{\"request\":\"%" PRIu64 "\",\"target\":%d}",
             jog.request, jog.target);
    api_http_set_body_str(resp, json);
}

void api_jog_submit(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    uint64_t id = deneb_manual_id_parse(req->body);
    uint64_t now = deneb_manual_request_now();
    if (!id || id != jog.request) {
        reject(resp, 409);
        return;
    }
    jog.request = 0;
    char payload[128];
    if (now < id || now - id >= UINT64_C(5000000000) || jog_target() != jog.target ||
        deneb_material_payload(payload, sizeof(payload), jog.action, jog.target, jog.target, id)) {
        reject(resp, 409);
        return;
    }
    if (backend_zmq_send_command(DENEB_COMMAND_VERB_MACRO, payload)) {
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"outcome\":\"unknown\"}");
        return;
    }
    api_http_set_body_str(resp, "{\"accepted\":true}");
}
