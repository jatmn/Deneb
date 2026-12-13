/* SPDX-License-Identifier: MPL-2.0 */
#include "api_admin.h"
#include "admin_settings.h"
#include "api_auth.h"
#include "sd_card.h"
#include "web_pairing.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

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
    char buf[160];
    snprintf(buf, sizeof(buf),
             "{\"ssh\":%s,\"data_mib\":%llu,\"logs_mib\":%llu}",
             ssh < 0 ? "null" : ssh ? "true" : "false", data, logs);
    api_http_set_body_str(resp, buf);
}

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

void api_admin_execute(http_response_t *resp)
{
    bool saved;
    switch (resp->admin_action) {
    case ADMIN_READ:
        read_settings(resp);
        return;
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
