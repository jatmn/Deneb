/* SPDX-License-Identifier: MPL-2.0 */
#include "../../common/tests/fixture_host.h"
#include "../src/api_admin.c"

static printer_state_t state;
static char data[192], frame[192];
static int calls, lost, refusal_reply;

int api_auth_is_setup_complete(void) { return 1; }
const printer_state_t *backend_zmq_get_state(void) { return &state; }
void api_http_set_body_str(http_response_t *resp STUB_UNUSED, const char *str)
{
    assert(strlen(str) < sizeof(data));
    strcpy(data, str);
}

int backend_zmq_send_command(const char *verb, const char *payload)
{
    if (!strcmp(verb, "ACK_FILE_REJECT")) {
        assert(strlen(payload) < sizeof(frame));
        strcpy(frame, payload);
        calls++;
        return refusal_reply;
    }
    assert(!strcmp(verb, "MACRO") && strlen(payload) < sizeof(frame));
    strcpy(frame, payload);
    calls++;
    return lost ? -1 : 0;
}

static int send_action(int prepare, const char *body)
{
    http_request_t req = {.image_https = 1, .content_type = "text/plain"};
    /* The settings worker may be busy. These requests do not need it. */
    http_response_t resp = {.status_code = 200, .admin_action = ADMIN_BUSY};
    strcpy(req.method, prepare ? "POST" : "PUT");
    strcpy(req.body, body);
    req.body_len = (int)strlen(body);
    if (prepare) api_jog_prepare(&req, &resp);
    else api_jog_submit(&req, &resp);
    return resp.status_code;
}

static int acknowledge(const char *body)
{
    http_request_t req = {.method = "POST", .image_https = 1, .content_type = "text/plain"};
    http_response_t resp = {.status_code = 200, .admin_action = ADMIN_BUSY};
    strcpy(req.body, body);
    INPUT_STEP(req.body_len, (int)strlen(body), api_admin_ack_file_refusal(&req, &resp));
    return resp.status_code;
}

static void test_file_refusal(void)
{
    const char *id = "18446744073709551615";
    state = (printer_state_t){.connected = true, .file_refusal_id = UINT64_MAX};
    assert(acknowledge(id) == 409);
    EXPECT_AFTER(state.has_error = true, acknowledge("18446744073709551616") == 400);
    assert(acknowledge("0") == 400 && acknowledge("01") == 400);
    assert(acknowledge(" 1") == 400 && acknowledge("9\n") == 400);
    assert(acknowledge("18446744073709551614") == 409);
    EXPECT_AFTER(state.connected = false, acknowledge(id) == 409);
    INPUT_STEP(state.connected, true, EXPECT_AFTER(state.native_active = true, acknowledge(id) == 409 && !calls));
    state.native_active = false;
    EXPECT_AFTER(refusal_reply = DENEB_COMMAND_STALE, acknowledge(id) == 409 && calls == 1 && strstr(data, "rejected"));
    refusal_reply = DENEB_COMMAND_UNCONFIRMED;
    assert(acknowledge(id) == 503 && calls == 2 && strstr(data, "unknown"));
    EXPECT_AFTER(refusal_reply = 0, acknowledge(id) == 200 && calls == 3 && strstr(data, "acknowledged"));
    assert(!strcmp(frame, id) && state.has_error && state.file_refusal_id == UINT64_MAX);
    state = (printer_state_t){0};
    calls = 0;
}

int main(void)
{
    char id[24], expected[160];
    test_file_refusal();
    state.connected = true;
    state.nozzle_temp_cur = state.nozzle_temp_set = 210;
    EXPECT_RESULT(send_action(1, "feed"), 200, sscanf(data, "{\"request\":\"%20[0-9]", id) == 1);
    EXPECT_AFTER(state.nozzle_temp_cur = 169, send_action(0, id) == 409 && !calls);
    EXPECT_AFTER(state.nozzle_temp_cur = 210, send_action(0, id) == 409 && !calls);
    EXPECT_AFTER(state.is_printing = true, send_action(1, "feed") == 409);
    state.is_printing = false;
    /* The head moves first, so a part on the plate blocks both steps. */
    EXPECT_RESULT(send_action(1, "feed"), 200, sscanf(data, "{\"request\":\"%20[0-9]", id) == 1);
    EXPECT_AFTER(state.plate_id = 7, send_action(0, id) == 409 && send_action(1, "feed") == 409 && !calls);
    state.plate_id = 0;
    for (int i = 0; i < 2; ++i) {
        const char *action = i ? "feed" : "retract";
        EXPECT_RESULT(send_action(1, action), 200, sscanf(data, "{\"request\":\"%20[0-9]", id) == 1);
        fixture_format(expected, "{\"macro\":\"deneb_material\",\"action\":\"%s\","
                                 "\"target\":210,\"previous\":210,\"request\":\"%s\"}", action, id);
        EXPECT_AFTER(lost = i, send_action(0, id) == (lost ? 503 : 200));
        assert(!strcmp(frame, expected) && calls == i + 1);
        assert(send_action(0, id) == 409 && calls == i + 1);
    }
    return 0;
}
