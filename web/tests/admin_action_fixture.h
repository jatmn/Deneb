/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_ADMIN_ACTION_FIXTURE_H
#define DENEB_ADMIN_ACTION_FIXTURE_H

#include "../../common/tests/fixture_host.h"
#include "../src/api_admin.c"

static printer_state_t state;
static bool setup_complete = true;
static char data[ADMIN_REPLY_CAP];

int api_auth_is_setup_complete(void) { return setup_complete; }
const printer_state_t *backend_zmq_get_state(void) { return &state; }
STUB_CALLBACK(api_http_set_body_str, (http_response_t *resp STUB_UNUSED, const char *str),
    strlen(str) < sizeof(data), strcpy(data, str))

/* The handler decides whether to schedule work. Leave the worker, including
 * abandonment before it starts, to the caller. */
static http_response_t admin_action(route_handler_t handle, bool https, enum admin_action worker,
                                    const char *method, const char *body)
{
    http_request_t req = {.image_https = https, .content_type = "text/plain"};
    http_response_t resp = {.status_code = 200, .admin_action = worker};
    fixture_format(req.method, "%s", method);
    DRIVE_VALUE(req.body_len, (int)strlen(fixture_format(req.body, "%s", body)), handle(&req, &resp));
    return resp;
}
#endif
