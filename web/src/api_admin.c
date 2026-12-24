/* SPDX-License-Identifier: MPL-2.0 */
#include "api_admin.h"
#ifdef DENEB_WEB_USB
#include "admin_usb.h"
#endif
#ifdef DENEB_RELEASE_CHECK
#include "release_check.h"
#endif
#include "admin_settings.h"
#include "background_action.h"
#include "manual_request.h"
#include "manual_operation.h"
#include "material_workflow.h"
#include "command_format.h"
#include <inttypes.h>
#include "api_auth.h"
#include "api_print_job.h"
#include "backend_zmq.h"
#include "diagnostics_export.h"
#include "json_writer.h"
#include "pending_job_file.h"
#include "pending_job_dispatch.h"
#include "print_job_review.h"
#include "print_profile.h"
#include "print_state_rules.h"
#include "print_utf8.h"
#include "sd_card.h"
#include "remote_activity.h"
#include "web_pairing.h"

#include <fcntl.h>
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <sys/file.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <time.h>
#ifdef DENEB_WIFI_PROFILE
#include <uci.h>
#endif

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

void api_admin_ack_file_refusal(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    uint64_t id = deneb_manual_id_parse(req->body);
    if (!id || req->body[0] == '0') {
        reject(resp, 400);
        return;
    }
    const printer_state_t *s = backend_zmq_get_state();
    if (!s || !s->connected || !s->has_error || s->native_active ||
        s->is_printing || s->is_paused || id != s->file_refusal_id) {
        reject(resp, 409);
        return;
    }

    /* Only printsvc can retire the matching refusal. Wait for its next
     * status frame even on success and never replay a lost reply. */
    int rc = backend_zmq_send_command(DENEB_COMMAND_VERB_ACK_FILE_REFUSAL, req->body);
    if (rc == DENEB_COMMAND_STALE) {
        reject(resp, 409);
    } else if (rc) {
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"outcome\":\"unknown\"}");
    } else {
        api_http_set_body_str(resp, "{\"acknowledged\":true}");
    }
}

void api_admin_get(const http_request_t *req, http_response_t *resp)
{
    if (allowed(req, resp)) resp->admin_action = ADMIN_READ;
}

void api_admin_profile_get(const http_request_t *req, http_response_t *resp)
{
    if (allowed(req, resp)) resp->admin_action = ADMIN_PROFILE;
}

#ifdef DENEB_WIFI_PROFILE
/* Read the same installed UCI package as the panel, once. A missing
 * option uses the factory setting. A malformed option is not a default. */
static const char *profile_option(struct uci_context *ctx, struct uci_section *system,
                                  const char *name, const char *fallback)
{
    struct uci_option *opt = uci_lookup_option(ctx, system, name);
    if (!opt) return fallback;
    return opt->type == UCI_TYPE_STRING && opt->v.string[0] ? opt->v.string : NULL;
}

static bool configured_profile(char *size, size_t cap, deneb_material_record_t *material)
{
    struct uci_context *ctx = uci_alloc_context();
    if (!ctx) return false;
    bool ok = false;
    struct uci_package *pkg;
    if (uci_load(ctx, "deneb", &pkg) != UCI_OK) goto done;
    struct uci_section *system = uci_lookup_section(ctx, pkg, "system");
    if (!system || strcmp(system->type, "system")) goto done;
    const char *nozzle = profile_option(ctx, system, "nozzle_size",
                                        DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_SIZE);
    const char *guid = profile_option(ctx, system, "material_guid",
                                      DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    if (!nozzle || strlen(nozzle) >= cap ||
        deneb_print_profile_normalize_nozzle_size(nozzle, size, cap) ||
        !guid || !deneb_material_catalog_guid_is_safe(guid))
        goto done;
    if (deneb_print_profile_material_label_from_guid(guid)) {
        deneb_print_profile_material_details(guid, material);
        ok = true;
    } else {
        /* A removed card or a legacy GUID-only record cannot tell us
         * what was selected. Never substitute the generic PLA labels. */
        ok = !deneb_material_catalog_lookup(guid, material) && material->brand[0];
    }
done:
    uci_free_context(ctx);
    return ok;
}
#endif

static void read_profile(http_response_t *resp)
{
#ifdef DENEB_WIFI_PROFILE
    char size[16], body[1024];
    deneb_material_record_t material;
    if (configured_profile(size, sizeof(size), &material)) {
        json_writer_t writer;
        json_init(&writer, body, sizeof(body));
        json_obj_open(&writer);
        json_str(&writer, "nozzle_mm", size);
        json_str(&writer, "brand", material.brand);
        json_str(&writer, "material", material.type);
        json_str(&writer, "color", material.color);
        json_obj_close(&writer);
        size_t len = json_len(&writer);
        if (len < sizeof(body) - 1) {
            api_http_set_body(resp, body, len);
            return;
        }
    }
#endif
    reject(resp, 503);
}

/* Why the card takes no print, named for the browser's own texts. NULL if
 * nothing is known to be wrong. A first card is not a problem either: the
 * upload accepts it. */
static const char *card_problem(void)
{
    switch (deneb_sd_report()) {
    case DENEB_SD_READY:
    case DENEB_SD_FIRST_USE: return NULL;
    case DENEB_SD_MISSING: return "missing";
    case DENEB_SD_TOO_SMALL: return "too_small";
    case DENEB_SD_CHANGED: return "changed";
    case DENEB_SD_READ_ONLY: return "read_only";
    case DENEB_SD_NO_VOLUME: return "no_volume";
    default: return "unavailable";
    }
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
    bool restart = false;
    char buf[192];
    json_writer_t w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w);
    if (ssh < 0) json_null(&w, "ssh");
    else json_bool(&w, "ssh", ssh);
    json_int(&w, "data_mib", data);
    json_int(&w, "logs_mib", logs);
    json_bool(&w, "format", deneb_sd_format_supported());
    const char *problem = card_problem();
    if (problem) json_str(&w, "card_problem", problem);
    else json_null(&w, "card_problem");
#ifndef DENEB_RAM_PREVIEW
    if (deneb_web_pages_enabled() == 1) {
        int reject_jobs = deneb_reject_job_warnings();
        if (reject_jobs < 0) json_null(&w, "reject_job_warnings");
        else json_bool(&w, "reject_job_warnings", reject_jobs);
        int sound = deneb_touch_sound_enabled();
        if (sound < 0) json_null(&w, "touch_sound");
        else json_bool(&w, "touch_sound", sound);
#ifdef DENEB_WEB_RESTART
        restart = true;
#endif
    }
#endif
    json_bool(&w, "restart", restart);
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

/* Bytes a staged print file may use now, by the stager's own rule. It never
 * enrolls or mounts a card, and the upload checks again when it stages. The
 * browser sends no file that is too large for this reading, so interrupted
 * uploads must be cleared here too or they could refuse every new one. */
static void read_storage(http_response_t *resp)
{
    long long units;
    unsigned long unit;
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    int result = deneb_sd_acquire_ready(&lease);
    if (!result) {
        int spool = deneb_print_job_open_at(lease.volume, DENEB_PRINT_JOB_SPOOL_NAME, O_DIRECTORY);
        if (spool >= 0) {
            api_upload_spool_reclaim(spool);
            close(spool);
        }
        result = api_upload_room(lease.volume, &units, &unit);
    }
    deneb_sd_release(&lease);
#else
    /* Host-only HTTPS fixture, isolated working directory. */
    int fd = open(".", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    int result = fd < 0 ? -1 : api_upload_room(fd, &units, &unit);
    if (fd >= 0) close(fd);
#endif
    if (result) {
        const char *problem = card_problem();
        reject(resp, 503);
        if (problem) {
            char refusal[96];
            snprintf(refusal, sizeof(refusal),
                     "{\"message\":\"Card unavailable\",\"outcome\":\"rejected\",\"reason\":\"%s\"}", problem);
            api_http_set_body_str(resp, refusal);
        }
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

#ifndef DENEB_RAM_PREVIEW
void api_admin_touch_sound_put(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    if (!strcmp(req->body, "on"))
        resp->admin_action = ADMIN_TOUCH_SOUND_ON;
    else if (!strcmp(req->body, "off"))
        resp->admin_action = ADMIN_TOUCH_SOUND_OFF;
    else
        reject(resp, 400);
}
#endif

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

/* The event loop owns printer state. The caller holds the admission lock. */
static bool print_idle(void)
{
    const printer_state_t *s = backend_zmq_get_state();
    return s && backend_zmq_print_start_allowed() && !backend_zmq_has_active_job() &&
           !s->native_active && !deneb_status_state_has_abort_context(s, 0);
}

/* A refused file permits a corrected print, never a maintenance action. */
static bool maintenance_idle(void)
{
    return print_idle() && !backend_zmq_get_state()->has_error;
}

#ifdef DENEB_WEB_RESTART
#define DENEB_RESTART_CONFIRM_SECONDS 15

/* Only the event loop owns the offer. Never hold a lease while waiting
 * for a person to decide, or keep a copy of their bearer credential. */
static struct {
    char confirm[33];
    uint8_t session[32];
    struct timespec issued;
    bool active;
} restart;

static bool restart_fresh(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return false;
    time_t elapsed = now.tv_sec - restart.issued.tv_sec;
    if (now.tv_nsec < restart.issued.tv_nsec) --elapsed;
    return elapsed >= 0 && elapsed < DENEB_RESTART_CONFIRM_SECONDS;
}

void api_admin_forget_restart(void)
{
    memset(&restart, 0, sizeof(restart));
}

void api_admin_restart(const http_request_t *req, http_response_t *resp)
{
    bool prepare = !strcmp(req->method, "POST");
    bool active = restart.active;
    restart.active = false; /* Every authorized attempt spends the previous offer. */
    if (!allowed(req, resp)) return;
    if (req->authorization[0] && strncasecmp(req->authorization, "Bearer ", 7)) {
        reject(resp, 403);
        return;
    }
    deneb_sha256_t hash;
    uint8_t session[32];
    deneb_sha256_init(&hash);
    deneb_sha256_update(&hash, (const uint8_t *)req->authorization, strlen(req->authorization));
    deneb_sha256_final(&hash, session);
    if (prepare && strcmp(req->body, "prepare")) {
        reject(resp, 400);
        return;
    }
    if (!prepare && (!active || !restart_fresh() ||
                     strcmp(restart.confirm, req->body) ||
                     memcmp(session, restart.session, sizeof(session)))) {
        resp->status_code = 409;
        api_http_set_body_str(resp, "{\"outcome\":\"expired\"}");
        return;
    }

    /* Both checks take the same exclusive lease as card maintenance.
     * This excludes all image uploads, including bodies still arriving,
     * panel changes to Web visibility, and new print or manual commands. */
    int lock = deneb_sd_format_lock();
    int queue = lock < 0 ? -1 : deneb_pending_job_file_lock_empty_default();
    if (queue < 0 || resp->upload_active || deneb_web_pages_enabled() != 1 ||
        backend_zmq_get_print_backend() != DENEB_PRINT_BACKEND_NATIVE ||
        !maintenance_idle() || backend_zmq_send_command(DENEB_COMMAND_VERB_CHECK_COLD, "{}")) {
        reject(resp, 409);
    } else if (!prepare) {
        resp->restart_lock = lock;
        resp->queue_lock = queue;
        resp->admin_action = ADMIN_RESTART;
        return;
    } else {
        unsigned char bytes[16];
        if (getrandom(bytes, sizeof(bytes), GRND_NONBLOCK) != (ssize_t)sizeof(bytes)) {
            reject(resp, 503);
        } else if (clock_gettime(CLOCK_MONOTONIC, &restart.issued)) {
            reject(resp, 409);
        } else {
            for (size_t i = 0; i < sizeof(bytes); ++i)
                snprintf(restart.confirm + 2 * i, 3, "%02x", bytes[i]);
            memcpy(restart.session, session, sizeof(session));
            restart.active = true;
            char body[80];
            snprintf(body, sizeof(body), "{\"confirm\":\"%s\",\"expires\":%d}",
                     restart.confirm, DENEB_RESTART_CONFIRM_SECONDS);
            api_http_set_body_str(resp, body);
        }
    }
    if (queue >= 0) close(queue);
    if (lock >= 0) close(lock);
}

static void restart_printer(http_response_t *resp)
{
    /* Seal before the fixed handoff. Even if the helper times out, or the
     * API dies, this boot must not admit work while init might restart. */
    if (deneb_background_action_seal(resp->restart_lock)) {
        reject(resp, 503);
    } else if (deneb_reset_restart()) {
        api_http_set_body_str(resp, "{\"accepted\":true}");
    } else {
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"outcome\":\"unknown\"}");
    }
    api_admin_abandon(resp);
}
#endif

#ifdef DENEB_WEB_USB
void api_admin_usb(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    bool save = !strcmp(req->method, "PUT");
    enum admin_action action = save ? ADMIN_USB_SAVE : ADMIN_USB_LIST;
    if (!strcmp(req->method, "POST")) {
        if (!strcmp(req->body, "updates")) action = ADMIN_USB_UPDATES;
        if (!strcmp(req->body, "versions")) action = ADMIN_USB_VERSIONS;
    }
    if (!admin_usb_available(action)) {
        reject(resp, 403);
        return;
    }
    if (action == ADMIN_USB_UPDATES || action == ADMIN_USB_VERSIONS) {
        resp->admin_action = action;
        return;
    }
    if (req->body_len >= (int)sizeof(resp->file_request) ||
        !admin_usb_valid(save, req->body)) {
        reject(resp, 400);
        return;
    }
    /* Only the event loop can use this RPC socket. A saved print starts
     * under the queue lock, so confirm idle while holding it. The media
     * child keeps the lock through the copy and takes the spool lock. */
    int queue = save ? deneb_pending_job_file_lock_empty_default() : -1;
    if (save && (queue < 0 || resp->upload_active || !maintenance_idle() ||
                 backend_zmq_get_print_backend() != DENEB_PRINT_BACKEND_NATIVE ||
                 backend_zmq_send_command(DENEB_COMMAND_VERB_CHECK_IDLE, "{}"))) {
        if (queue >= 0) close(queue);
        resp->status_code = 409;
        api_http_set_body_str(resp, "{\"outcome\":\"rejected\",\"reason\":\"busy\"}");
        return;
    }
    if (save) resp->queue_lock = queue;
    memcpy(resp->file_request, req->body, req->body_len + 1);
    resp->admin_action = action;
}
#endif

static int conflict_start_allowed(void *ctx)
{
    (void)ctx;
    return print_idle();
}

static int conflict_start(void *ctx, const deneb_print_job_start_plan_t *plan)
{
    (void)ctx;
    return backend_zmq_send_job(plan);
}

static int conflict_cancel(void *ctx)
{
    (void)ctx;
    /* No active job to abort. While the dispatcher holds the queue lock,
     * require a fresh idle reply before it removes the reviewed record.
     * A lost read-only reply leaves the cancellation safe to retry. */
    return backend_zmq_send_command(DENEB_COMMAND_VERB_CHECK_IDLE, "{}") == 0 ? 0 : -1;
}

void api_admin_conflict(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    if (strspn(req->body, "0123456789abcdef") != 64 || req->body[64] != '\n' ||
        (strcmp(req->body + 65, "continue") && strcmp(req->body + 65, "cancel"))) {
        reject(resp, 400);
        return;
    }
    char json[8192], id[65];
    deneb_pending_job_file_t shown;
    deneb_pending_job_file_read_default_array_or_empty(json, sizeof(json));
    if (!print_idle() || deneb_pending_job_file_review(json, &shown, id) ||
        memcmp(req->body, id, 64)) {
        reject(resp, 409);
        return;
    }
    /* Never fall back to an active-job command if the queue changes. */
    const deneb_pending_job_dispatch_ops_t ops = {
        .start_allowed = conflict_start_allowed,
        .send_abort = conflict_cancel,
        .send_job = conflict_start,
    };
    int rc = deneb_pending_job_dispatch_conflict(&shown,
        !strcmp(req->body + 65, "continue") ? DENEB_PRINT_REQ_PREPARE : DENEB_COMMAND_VERB_ABORT,
        &ops);
    if (rc == DENEB_COMMAND_UNCONFIRMED || rc == DENEB_PENDING_CONFLICT_CLEANUP_FAILED) {
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"outcome\":\"unknown\"}");
    } else if (rc) {
        reject(resp, 409);
    } else {
        api_http_set_body_str(resp, "{\"accepted\":true}");
    }
}

/* The upload worker converts UFP to G-code before publication. Never
 * expose private staging directories, card records or arbitrary paths. */
static bool stored_name(const char *name)
{
    if (!*name || *name == '.' || strlen(name) >= 128 || strpbrk(name, "/\\") ||
        !deneb_print_job_file_has_extension(name, ".gcode"))
        return false;
    for (const unsigned char *p = (const unsigned char *)name; *p;) {
        if (*p < 32 || *p == 127) return false;
        size_t n = *p < 128 ? 1 : utf8_character_length(p);
        if (!n) return false;
        p += n;
    }
    return true;
}

static bool stored_selection(const char *selection)
{
    return strspn(selection, "0123456789abcdef") == 64 &&
           selection[64] == '\n' && stored_name(selection + 65);
}

void api_admin_reprint(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    if (req->body_len <= UPLOAD_KEY_LEN || req->body[UPLOAD_KEY_LEN] != '\n' ||
        strspn(req->body, "0123456789abcdef") != UPLOAD_KEY_LEN ||
        !stored_selection(req->body + UPLOAD_KEY_LEN + 1)) {
        reject(resp, 400);
        return;
    }
    resp->prepare_print_upload = 1;
}

void api_admin_inspect(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    if (!stored_selection(req->body)) {
        reject(resp, 400);
        return;
    }
    memcpy(resp->file_request, req->body, req->body_len + 1);
    resp->admin_action = ADMIN_INSPECT;
}

void api_admin_files(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    if (!strcmp(req->method, "POST")) {
        if (!req->body_len || req->body_len > 9 || req->body[strspn(req->body, "0123456789")]) {
            reject(resp, 400);
            return;
        }
        resp->admin_action = ADMIN_FILES;
    } else {
        if (!stored_selection(req->body)) {
            reject(resp, 400);
            return;
        }
        /* The status feed may lag. Check with the print service while
         * holding the queue lock and keep it through the worker's unlink. */
        int lock = deneb_pending_job_file_lock_empty_default();
        if (lock < 0 || !maintenance_idle() ||
            backend_zmq_send_command(DENEB_COMMAND_VERB_CHECK_IDLE, "{}") != 0) {
            if (lock >= 0) close(lock);
            reject(resp, 409);
            return;
        }
        resp->queue_lock = lock;
        resp->admin_action = ADMIN_REMOVE;
    }
    memcpy(resp->file_request, req->body, req->body_len + 1);
}

/* A selection identifies the file and the card approval at listing time.
 * The receipt is replaced when a different card is accepted. Never send
 * its contents, or trust a directory offset as authority to delete. */
static bool stored_id(int dir, const struct stat *approval, const char *name,
                      struct stat *entry, char id[65])
{
    deneb_sha256_t hash;
    if (fstatat(dir, name, entry, AT_SYMLINK_NOFOLLOW) || entry->st_nlink != 1 ||
        deneb_print_job_review_init(&hash, entry))
        return false;
    uint64_t identity[] = { approval->st_dev, approval->st_ino,
                            approval->st_ctim.tv_sec, approval->st_ctim.tv_nsec };
    deneb_sha256_update(&hash, (const uint8_t *)identity, sizeof(identity));
    deneb_sha256_update(&hash, (const uint8_t *)name, strlen(name));
    uint8_t digest[32];
    deneb_sha256_final(&hash, digest);
    deneb_sha256_hex(digest, id);
    return true;
}

/* Use the upload worker's existing lease. Keep the spool locked until
 * the event loop has registered or refused the job and saved its receipt. */
bool api_admin_prepare_reprint(const char *selection, api_print_upload_t *upload,
                               http_response_t *resp)
{
    const char *name = selection + 65;
    int pin = -1, dir = -1, fd = -1, failure = 503;
    struct stat approval;
    char id[65];
#ifdef DENEB_IMAGE_STORAGE
    pin = deneb_sd_pin_approval();
    if (pin < 0 || fstat(pin, &approval)) goto done;
    dir = upload->spool_fd = openat(upload->volume_fd, DENEB_PRINT_JOB_SPOOL_NAME,
                                    O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (!api_upload_spool_current(upload)) goto done;
#else
    if (stat(".", &approval)) goto done;
    approval.st_ctim = (struct timespec){0};
    dir = open(DENEB_PRINT_JOB_SPOOL_DIR, O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
#endif
    if (dir < 0 || flock(dir, LOCK_EX | LOCK_NB)) goto done;
    failure = 409;
    if (deneb_print_job_file_upload_storage_plan(name, &upload->storage) ||
        strcmp(name, upload->storage.filename) ||
        !stored_id(dir, &approval, name, &upload->original, id) ||
        memcmp(id, selection, 64)) goto done;
    fd = openat(dir, name, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0 || !deneb_print_job_identity_current(fd, &upload->original)) goto done;
    deneb_print_job_file_metadata_init(&upload->metadata);
    failure = 503;
    if (deneb_print_job_file_metadata_fd(fd, &upload->metadata) < 0 ||
        !deneb_print_job_identity_current(fd, &upload->original)) goto done;
#ifdef DENEB_IMAGE_STORAGE
    if (!deneb_sd_approval_current(pin)) goto done;
#endif
    /* Native registration checks the build volume and material profile. */
    upload->reprint = true;
    failure = 0;
done:
    if (fd >= 0) close(fd);
    if (pin >= 0) close(pin);
#ifndef DENEB_IMAGE_STORAGE
    if (dir >= 0) close(dir);
#endif
    if (failure) reject(resp, failure);
    return !failure;
}

static bool list_files(DIR *dir, const struct stat *approval, http_response_t *resp)
{
    unsigned skip = (unsigned)atoi(resp->file_request), count = 0;
    /* Eight names, each at most 127 bytes doubled by JSON escaping. */
    char body[4096];
    json_writer_t w;
    json_init(&w, body, sizeof(body));
    json_obj_open(&w);
    json_key(&w, "files");
    json_arr_open(&w);
    bool more = false;
    for (;;) {
        errno = 0;
        struct dirent *item = readdir(dir);
        if (!item) {
            if (errno) return false;
            break;
        }
        struct stat st;
        char id[65];
        if (!stored_name(item->d_name)) continue;
        errno = 0;
        if (!stored_id(dirfd(dir), approval, item->d_name, &st, id)) {
            if (errno) return false;
            continue;
        }
        if (skip) {
            --skip;
            continue;
        }
        if (count++ == 8) {
            more = true;
            break;
        }
        json_obj_open(&w);
        json_str(&w, "name", item->d_name);
        json_int(&w, "bytes", st.st_size);
        json_str(&w, "id", id);
        json_obj_close(&w);
    }
    json_arr_close(&w);
    json_bool(&w, "more", more);
    json_obj_close(&w);
    api_http_set_body(resp, body, json_len(&w));
    return true;
}

/* Only called on finite, ordered coordinates within the build volume. */
static int span_um(float min_mm, float max_mm)
{
    return (int)(((double)max_mm - min_mm) * 1000.0 + 0.5);
}

static void describe_file(const deneb_print_job_file_metadata_t *meta, http_response_t *resp)
{
    deneb_material_record_t record;
    char imported[sizeof(record.brand) + sizeof(record.type) + sizeof(record.color)];
    char nozzle[sizeof(meta->nozzle_size)], body[512];
    /* A missing or unsupported requirement must not become the factory nozzle. */
    if (!meta->nozzle_size[0] ||
        deneb_print_profile_normalize_nozzle_size(meta->nozzle_size, nozzle, sizeof(nozzle)))
        nozzle[0] = '\0';
    const char *material = deneb_print_profile_material_label_from_guid(meta->material_guid);
    if (!material && deneb_print_is_cluster_guid(meta->material_guid)) {
        material = meta->material_guid;
        if (!deneb_material_catalog_lookup(material, &record) && record.brand[0]) {
            snprintf(imported, sizeof(imported), "%s %s %s", record.brand, record.type, record.color);
            material = imported;
        }
    }
    /* Report the native decision on declared bounds, without inferring a
     * fit from missing bounds or treating this as approval to print. */
    bool inside = meta->has_bounds && !deneb_print_job_file_check_build_volume(meta, NULL, 0);
    json_writer_t w;
    json_init(&w, body, sizeof(body));
    json_obj_open(&w);
    json_str(&w, "nozzle_mm", nozzle);
    json_str(&w, "material", material ? material : "");
    json_int(&w, "print_time_seconds", meta->print_time_seconds);
    json_str(&w, "bounds", !meta->has_bounds ? "unknown" : inside ? "inside" : "outside");
    if (inside && meta->bounds_field_mask) {
        json_int(&w, "size_x_um", span_um(meta->min_x, meta->max_x));
        json_int(&w, "size_y_um", span_um(meta->min_y, meta->max_y));
        json_int(&w, "size_z_um", span_um(meta->min_z, meta->max_z));
    }
    json_obj_close(&w);
    api_http_set_body(resp, body, json_len(&w));
}

static void stored_files(http_response_t *resp)
{
    bool remove = resp->admin_action == ADMIN_REMOVE;
    bool inspect = resp->admin_action == ADMIN_INSPECT;
    int failure = 503;
    int pin = -1, fd = -1, file = -1;
    DIR *dir = NULL;
    struct stat approval, volume, spool;
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
#ifdef DENEB_IMAGE_STORAGE
    if (deneb_sd_acquire_ready(&lease)) goto done;
    /* Every admitted print and upload holds a shared lease. Upgrading can
     * drop our shared lock, so check the volume again after the upgrade. */
    if (remove && flock(lease.lock, LOCK_EX | LOCK_NB)) {
        failure = 409;
        goto done;
    }
    if (!deneb_sd_lease_current(&lease)) goto done;
    pin = deneb_sd_pin_approval();
    if (pin < 0 || fstat(pin, &approval)) goto done;
    const char *spool_name = DENEB_PRINT_JOB_SPOOL_NAME;
#else
    /* HTTPS host fixture uses a private working directory. */
    lease.volume = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (lease.volume < 0 || fstat(lease.volume, &approval)) goto done;
    approval.st_ctim = (struct timespec){0}; /* Other fixtures write here. */
    const char *spool_name = DENEB_PRINT_JOB_SPOOL_DIR;
#endif
    fd = openat(lease.volume, spool_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        if (errno == ENOENT && inspect) failure = 409;
        if (errno == ENOENT && resp->admin_action == ADMIN_FILES) {
            api_http_set_body_str(resp, "{\"files\":[],\"more\":false}");
            failure = 0;
        }
        goto done;
    }
    if (fstat(lease.volume, &volume) || fstat(fd, &spool) || spool.st_dev != volume.st_dev ||
        flock(fd, (remove ? LOCK_EX : LOCK_SH) | LOCK_NB)) goto done;
    if (remove || inspect) {
        failure = 409;
        const char *name = resp->file_request + 65;
        struct stat st;
        char id[65];
#ifdef DENEB_IMAGE_STORAGE
        if (!deneb_sd_lease_current(&lease) || !deneb_sd_approval_current(pin)) goto done;
#endif
        if (!stored_id(fd, &approval, name, &st, id) || memcmp(id, resp->file_request, 64))
            goto done;
        if (inspect) {
            if (st.st_dev != volume.st_dev) goto done;
            file = openat(fd, name, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
            if (file < 0 || !deneb_print_job_identity_current(file, &st)) goto done;
            deneb_print_job_file_metadata_t meta;
            deneb_print_job_file_metadata_init(&meta);
            failure = 503;
            if (deneb_print_job_file_metadata_fd(file, &meta) < 0) goto done;
            describe_file(&meta, resp);
            /* The descriptor alone cannot detect replacement of the spool
             * or its entry while reading metadata or looking up a label. */
            failure = 409;
            struct stat named;
            if (fstatat(lease.volume, spool_name, &named, AT_SYMLINK_NOFOLLOW) ||
                named.st_dev != spool.st_dev || named.st_ino != spool.st_ino ||
                !stored_id(fd, &approval, name, &st, id) || memcmp(id, resp->file_request, 64) ||
                !deneb_print_job_identity_current(file, &st)) goto done;
#ifdef DENEB_IMAGE_STORAGE
            if (!deneb_sd_lease_current(&lease) || !deneb_sd_approval_current(pin)) goto done;
#endif
            failure = 0;
            goto done;
        }
        failure = 503;
        if (unlinkat(fd, name, 0)) goto done;
        if (fsync(fd)) {
            resp->status_code = 503;
            api_http_set_body_str(resp, "{\"outcome\":\"unknown\"}");
        } else {
            api_http_set_body_str(resp, "{\"deleted\":true}");
        }
    } else {
        dir = fdopendir(fd);
        if (!dir || !list_files(dir, &approval, resp)) goto done;
#ifdef DENEB_IMAGE_STORAGE
        if (!deneb_sd_lease_current(&lease) || !deneb_sd_approval_current(pin)) goto done;
#endif
    }
    failure = 0;
done:
    if (remove) close(resp->queue_lock);
    if (file >= 0) close(file);
    if (dir) closedir(dir);
    else if (fd >= 0) close(fd);
    if (pin >= 0) close(pin);
    deneb_sd_release(&lease);
    if (failure) reject(resp, failure);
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
    else if (!deneb_sd_format_supported() || !maintenance_idle())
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
    /* Cached status can predate an admitted manual command. The lock
     * blocks new work while the service processes CHECK_IDLE after any
     * command that already passed admission. The worker inherits the
     * lock. api_admin_abandon() drops it if the worker never starts. */
    format.lock = deneb_sd_format_lock();
    if (format.lock < 0 || !maintenance_idle() ||
        backend_zmq_send_command(DENEB_COMMAND_VERB_CHECK_IDLE, DENEB_COMMAND_CHECK_IDLE_FORMAT)) {
        forget_format();
        refuse_format(resp);
        return;
    }
    format.confirmed = offer;
    resp->admin_action = ADMIN_FORMAT;
}

void api_admin_abandon(http_response_t *resp)
{
    if (resp->admin_action == ADMIN_REMOVE || resp->admin_action == ADMIN_RESTART ||
        resp->admin_action == ADMIN_USB_SAVE)
        close(resp->queue_lock);
    if (resp->admin_action == ADMIN_RESTART) close(resp->restart_lock);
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
#ifdef DENEB_WEB_RESTART
    case ADMIN_RESTART:
        restart_printer(resp);
        return;
#endif
    case ADMIN_FORMAT_OFFER:
        offer_format_card(resp);
        return;
    case ADMIN_FORMAT:
        format_card(resp);
        return;
    case ADMIN_READ:
        read_settings(resp);
        return;
    case ADMIN_PROFILE:
        read_profile(resp);
        return;
    case ADMIN_RESERVE:
        reserve_upload(resp);
        return;
#ifndef DENEB_RAM_PREVIEW
    case ADMIN_REJECT_WARNINGS:
    case ADMIN_ALLOW_WARNINGS: {
        bool enabled = resp->admin_action == ADMIN_REJECT_WARNINGS;
        int result = deneb_web_set_reject_job_warnings(enabled);
        if (result > 0) {
            reject(resp, 403);
            return;
        }
        saved = !result;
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
    case ADMIN_FILES:
    case ADMIN_INSPECT:
    case ADMIN_REMOVE:
        stored_files(resp);
        return;
#ifdef DENEB_WEB_USB
    case ADMIN_USB_LIST:
    case ADMIN_USB_SAVE:
    case ADMIN_USB_UPDATES:
    case ADMIN_USB_VERSIONS:
        admin_usb_execute(resp);
        return;
#endif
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
#ifndef DENEB_RAM_PREVIEW
    case ADMIN_TOUCH_SOUND_ON:
    case ADMIN_TOUCH_SOUND_OFF: {
        bool enabled = resp->admin_action == ADMIN_TOUCH_SOUND_ON;
        int result = deneb_web_touch_sound_set(enabled);
        if (result > 0) {
            reject(resp, 403);
            return;
        }
        saved = !result;
        if (!saved) break;
        api_http_set_body_str(resp, enabled ?
            "{\"saved\":true,\"touch_sound\":true}" :
            "{\"saved\":true,\"touch_sound\":false}");
        return;
    }
#endif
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
    if (backend_zmq_get_state()->has_error || backend_zmq_has_active_job()) {
        reject(resp, 409);
        return;
    }
    memcpy(resp->admin_password, split + 1, strlen(split + 1) + 1);
    resp->admin_action = sae ? ADMIN_WPA3 : ADMIN_WPA2;
}

void api_admin_activity_get(const http_request_t *req, http_response_t *resp)
{
    if (!allowed(req, resp)) return;
    static const char *const groups[] = {
        [LAN_PRINTER] = "printer", [LAN_CLUSTER] = "cluster",
        [LAN_SETTINGS] = "settings", [LAN_JOB] = "job"
    };
    deneb_remote_event_t events[DENEB_ACTIVITY_ROWS];
    unsigned count = deneb_remote_history(events);

    /* Both strings come from fixed vocabularies, never from the request or file. */
    char json[512] = "{\"events\":[";
    size_t used = strlen(json);
    for (unsigned i = 0; i < count; i++) {
        const deneb_remote_event_t *event = &events[i];
        int n = snprintf(json + used, sizeof(json) - used,
                         "%s{\"age_seconds\":%lld,\"group\":\"%s\",\"method\":\"%s\",\"denied\":%s}",
                         i ? "," : "", event->age, groups[event->group], event->method,
                         event->denied ? "true" : "false");
        if (n < 0 || (size_t)n + 2 >= sizeof(json) - used) {
            reject(resp, 503);
            return;
        }
        used += (size_t)n;
    }
    memcpy(json + used, "]}", 2);
    api_http_set_body(resp, json, used + 2);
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
