/* SPDX-License-Identifier: MPL-2.0 */
#include "../src/api_admin.c"
#include <assert.h>

static printer_state_t state;
static char data[192], frame[192];
static int calls, lost;

int api_auth_is_setup_complete(void) { return 1; }
const printer_state_t *backend_zmq_get_state(void) { return &state; }
void api_http_set_body_str(http_response_t *resp, const char *str)
{
    (void)resp;
    assert(strlen(str) < sizeof(data));
    strcpy(data, str);
}

int backend_zmq_send_command(const char *verb, const char *payload)
{
    assert(!strcmp(verb, "MACRO") && strlen(payload) < sizeof(frame));
    strcpy(frame, payload);
    calls++;
    return lost ? -1 : 0;
}

static int send_action(int prepare, const char *body)
{
    http_request_t req = {.image_https = 1, .content_type = "text/plain"};
    http_response_t resp = {.status_code = 200};
    strcpy(req.method, prepare ? "POST" : "PUT");
    strcpy(req.body, body);
    req.body_len = (int)strlen(body);
    if (prepare) api_jog_prepare(&req, &resp);
    else api_jog_submit(&req, &resp);
    return resp.status_code;
}

int main(void)
{
    char id[24], expected[160];
    state.connected = true;
    state.nozzle_temp_cur = state.nozzle_temp_set = 210;
    assert(send_action(1, "feed") == 200);
    assert(sscanf(data, "{\"request\":\"%20[0-9]", id) == 1);
    state.nozzle_temp_cur = 169;
    assert(send_action(0, id) == 409 && !calls);
    state.nozzle_temp_cur = 210;
    assert(send_action(0, id) == 409 && !calls);
    state.is_printing = true;
    assert(send_action(1, "feed") == 409);
    state.is_printing = false;
    for (int i = 0; i < 2; ++i) {
        const char *action = i ? "feed" : "retract";
        assert(send_action(1, action) == 200);
        assert(sscanf(data, "{\"request\":\"%20[0-9]", id) == 1);
        snprintf(expected, sizeof(expected), "{\"macro\":\"deneb_material\",\"action\":\"%s\","
                 "\"target\":210,\"previous\":210,\"request\":\"%s\"}", action, id);
        lost = i;
        assert(send_action(0, id) == (lost ? 503 : 200));
        assert(!strcmp(frame, expected) && calls == i + 1);
        assert(send_action(0, id) == 409 && calls == i + 1);
    }
    return 0;
}
