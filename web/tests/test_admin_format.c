/* SPDX-License-Identifier: MPL-2.0 */
/* The Web reformat route against a stub of the sd_card.c owner. No card
 * or block device is touched; the maintenance lock is a real file in a
 * private temporary directory. Session authentication runs in the router
 * before these handlers and is covered by test_image_https.cjs. */
#define ADMIN_REPLY_CAP 256
#include "admin_action_fixture.h"
#include "background_action.h"

#define LOCK "format.lock"

static bool supported = true, printing, aborting, print_at_lock;
static int offers, formats, held, idle_reply;
static uint64_t next_offer = 7;
static deneb_sd_state_t result = DENEB_SD_READY;

int backend_zmq_print_start_allowed(void) { return state.connected && !printing; }
int backend_zmq_has_active_job(void) { return printing; }
int backend_zmq_send_command(const char *cmd, const char *args)
{
    assert(!strcmp(cmd, DENEB_COMMAND_VERB_CHECK_IDLE) && !strcmp(args, "{\"format\":true}"));
    return FIXTURE_REPLY(format.lock >= 0 && deneb_background_action_share(LOCK) < 0, idle_reply);
}
STUB_RESPONSE(int, deneb_status_state_has_abort_context,
    (const deneb_backend_status_state_t *s STUB_UNUSED, int inflight STUB_UNUSED),
    aborting)

bool deneb_sd_format_supported(void) { return supported; }

uint64_t deneb_sd_format_offer(deneb_sd_layout_t *layout)
{
    ++offers;
    *layout = (deneb_sd_layout_t){.log_start = 2048, .log_sectors = 2097152,
                                  .data_start = 2099200, .data_sectors = 5713300};
    return next_offer;
}

int deneb_sd_format_lock(void)
{
    /* A print admitted just before the lock: the check under it sees it. */
    if (print_at_lock) printing = true;
    return deneb_background_action_exclusive(LOCK);
}

deneb_sd_state_t deneb_sd_format(uint64_t token, int lock)
{
    CHECK_THEN(token == next_offer, ++formats);
    /* The caller's descriptor holds the lock: no job or upload starts. */
    int probe = deneb_background_action_share(LOCK);
    ADVANCE_WHEN(probe < 0 && lock >= 0 && !flock(lock, LOCK_EX | LOCK_NB), held, 1);
    if (probe >= 0)
        close(probe);
    return result;
}

/* One request through the handler and, as main.c does, its worker. */
static int send(bool https, const char *method, const char *body)
{
    data[0] = 0;
    route_handler_t handle = !strcmp(method, "POST") ? api_admin_format_post : api_admin_format_put;
    http_response_t resp = admin_action(handle, https, ADMIN_NONE, method, body);
    if (resp.admin_action == ADMIN_FORMAT_OFFER) {
        offer_format_card(&resp);
    } else if (resp.admin_action == ADMIN_FORMAT) {
        /* The event loop already holds the lock before the worker runs. */
        assert(deneb_background_action_share(LOCK) < 0 && format.lock >= 0);
        format_card(&resp);
    } else {
        assert(resp.admin_action == ADMIN_NONE);
    }
    return resp.status_code;
}

FIXTURE_PROBE(bool refused_format(const char *confirm, const char *expected),
    send(true, "PUT", confirm) == 409 &&
    strstr(data, fixture_text(48, "\"outcome\":\"%s\"", expected)) != NULL)

static void prepare(char confirm[33])
{
    assert(send(true, "POST", "prepare") == 200);
    unsigned long long mib, logs;
    FIXTURE_OUTPUT(int expires, sscanf(data, "{\"confirm\":\"%32[0-9a-f]\",\"data_mib\":%llu,\"logs_mib\":%llu,"
                  "\"expires\":%d}", confirm, &mib, &logs, &expires) == 4);
    assert(strlen(confirm) == 32 && mib == 2789 && logs == 1024 && expires == 60);
}

int main(void)
{
    char confirm[33], other[33];
    char *root = fixture_workdir("./admin-format");
    state.connected = true;

    /* Plain HTTP and an unpaired printer are refused before anything runs. */
    assert(send(false, "POST", "prepare") == 403 && !offers);
    EXPECT_AFTER(prepare(confirm), send(false, "PUT", confirm) == 403 && !formats);
    EXPECT_AFTER(setup_complete = false, send(true, "POST", "prepare") == 403);
    CHECK_THEN(send(true, "PUT", confirm) == 403 && !formats, setup_complete = true);

    /* No confirmation, a malformed or wrong one, or a reused one. */
    prepare(confirm);
    EXPECT_EACH_TEXT(invalid, send(true, "PUT", invalid) == 400, "", "yes", "0123456789ABCDEF0123456789abcdef");
    assert(send(true, "POST", "format") == 400 && !formats);
    prepare(confirm);
    memcpy(other, confirm, sizeof(other));
    EXPECT_AFTER(other[0] = other[0] == 'a' ? 'b' : 'a', refused_format(other, "expired"));
    assert(refused_format(confirm, "expired") && !formats); /* spent by the wrong one */
    prepare(other);
    EXPECT_AFTER(prepare(confirm), strcmp(other, confirm) && refused_format(other, "expired") && !formats);

    /* Expired after a minute. */
    prepare(confirm);
    format.issued -= FORMAT_CONFIRM_SECONDS;
    assert(refused_format(confirm, "expired") && !formats);

    /* Busy: print, pending Stop, lost link, unsupported build, upload. */
    EXPECT_OVERRIDE(printing, true, false, send(true, "POST", "prepare") == 409);
    prepare(confirm);
    EXPECT_OVERRIDE(printing, true, false, refused_format(confirm, "rejected") && !formats);
    prepare(confirm);
    EXPECT_AFTER(aborting = true, send(true, "PUT", confirm) == 409 && !formats);
    CHECK_THEN(send(true, "POST", "prepare") == 409, aborting = false);
    EXPECT_OVERRIDE(state.connected, false, true, send(true, "POST", "prepare") == 409);
    supported = false;
    FIXTURE_RESULT(int before, offers, send(true, "POST", "prepare") == 409 && offers == before);
    supported = true;
    EXPECT_AFTER(next_offer = 0, send(true, "POST", "prepare") == 409); /* no eligible card */
    DRIVE_VALUE(next_offer, 7, prepare(confirm));
    int upload = deneb_background_action_share(LOCK);
    assert(upload >= 0 && refused_format(confirm, "rejected") && !formats);
    EXPECT_RESULT(close(upload), 0, send(true, "PUT", confirm) == 409 && !formats);

    /* A print admitted just before the lock is seen under it; the lock is
     * released and nothing runs. */
    prepare(confirm);
    EXPECT_AFTER(print_at_lock = true, refused_format(confirm, "rejected") && !formats);
    assert(!deneb_background_action_running(LOCK));
    print_at_lock = printing = false;

    /* Manual work passed admission after the last idle publication. A
     * busy service or a lost reply must spend the token without erasing. */
    FOR_FIXTURE_ROWS(i, refused, (const int), DENEB_COMMAND_STALE, DENEB_COMMAND_UNCONFIRMED, -1) {
        prepare(confirm);
        EXPECT_AFTER(idle_reply = refused[i], refused_format(confirm, "rejected") && !formats);
        assert(!deneb_background_action_running(LOCK));
        EXPECT_AFTER(idle_reply = 0, refused_format(confirm, "expired") && !formats);
    }

    /* A worker that never starts gives the lock back. */
    prepare(confirm);
    http_response_t resp = admin_action(api_admin_format_put, true, ADMIN_NONE, "PUT", confirm);
    assert(resp.admin_action == ADMIN_FORMAT && deneb_background_action_running(LOCK));
    api_admin_abandon(&resp);
    assert(!deneb_background_action_running(LOCK) && format.lock < 0 && !format.confirmed);
    assert(send(true, "PUT", confirm) == 409 && !formats);

    /* Success: the owner runs exactly once, under the lock, then the lock
     * is released and the confirmation cannot be replayed. */
    EXPECT_AFTER(prepare(confirm), send(true, "PUT", confirm) == 200 && !strcmp(data, "{\"formatted\":true}"));
    assert(formats == 1 && held == 1 && !deneb_background_action_running(LOCK));
    assert(refused_format(confirm, "expired") && formats == 1);

    /* A failed format reports failure, not success. */
    result = DENEB_SD_NO_VOLUME;
    EXPECT_AFTER(prepare(confirm), send(true, "PUT", confirm) == 503 && formats == 2 && held == 2);
    return finish_workdir("..", root, LOCK);
}
