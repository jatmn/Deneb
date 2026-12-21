/* SPDX-License-Identifier: MPL-2.0 */
/* The Web reformat route against a stub of the sd_card.c owner. No card
 * or block device is touched; the maintenance lock is a real file in a
 * private temporary directory. Session authentication runs in the router
 * before these handlers and is covered by test_image_https.cjs. */
#include "../src/api_admin.c"
#include "background_action.h"
#include <assert.h>
#include <stdlib.h>
#include <sys/file.h>

#define LOCK "format.lock"

static printer_state_t state;
static char data[256];
static bool setup_complete = true, supported = true, printing, aborting, print_at_lock;
static int offers, formats, held, idle_reply;
static uint64_t next_offer = 7;
static deneb_sd_state_t result = DENEB_SD_READY;

int api_auth_is_setup_complete(void) { return setup_complete; }
const printer_state_t *backend_zmq_get_state(void) { return &state; }
int backend_zmq_print_start_allowed(void) { return state.connected && !printing; }
int backend_zmq_has_active_job(void) { return printing; }
int backend_zmq_send_command(const char *cmd, const char *args)
{
    assert(!strcmp(cmd, DENEB_COMMAND_VERB_CHECK_IDLE) && !strcmp(args, "{\"format\":true}"));
    assert(format.lock >= 0 && deneb_background_action_share(LOCK) < 0);
    return idle_reply;
}
int deneb_status_state_has_abort_context(const deneb_backend_status_state_t *s, int inflight)
{
    (void)s;
    (void)inflight;
    return aborting;
}
void api_http_set_body_str(http_response_t *resp, const char *str)
{
    (void)resp;
    assert(strlen(str) < sizeof(data));
    strcpy(data, str);
}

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
    assert(token == next_offer);
    ++formats;
    /* The caller's descriptor holds the lock: no job or upload starts. */
    int probe = deneb_background_action_share(LOCK);
    if (probe < 0 && lock >= 0 && !flock(lock, LOCK_EX | LOCK_NB))
        ++held;
    if (probe >= 0)
        close(probe);
    return result;
}

/* One request through the handler and, as main.c does, its worker. */
static int send(bool https, const char *method, const char *body)
{
    http_request_t req = {.image_https = https, .content_type = "text/plain"};
    http_response_t resp = {.status_code = 200};
    strcpy(req.method, method);
    strcpy(req.body, body);
    req.body_len = (int)strlen(body);
    data[0] = 0;
    if (!strcmp(method, "POST"))
        api_admin_format_post(&req, &resp);
    else
        api_admin_format_put(&req, &resp);
    if (resp.admin_action == ADMIN_FORMAT) {
        /* The event loop already holds the lock before the worker runs. */
        int upload = deneb_background_action_share(LOCK);
        assert(upload < 0 && format.lock >= 0);
    }
    if (resp.admin_action == ADMIN_FORMAT_OFFER)
        offer_format_card(&resp);
    else if (resp.admin_action == ADMIN_FORMAT)
        format_card(&resp);
    else
        assert(resp.admin_action == ADMIN_NONE);
    return resp.status_code;
}

static bool outcome(const char *expected)
{
    char want[48];
    snprintf(want, sizeof(want), "\"outcome\":\"%s\"", expected);
    return strstr(data, want) != NULL;
}

static void prepare(char confirm[33])
{
    assert(send(true, "POST", "prepare") == 200);
    unsigned long long mib, logs;
    int expires;
    assert(sscanf(data, "{\"confirm\":\"%32[0-9a-f]\",\"data_mib\":%llu,\"logs_mib\":%llu,"
                  "\"expires\":%d}", confirm, &mib, &logs, &expires) == 4);
    assert(strlen(confirm) == 32 && mib == 2789 && logs == 1024 && expires == 60);
}

int main(void)
{
    char root[] = "./admin-format-XXXXXX", confirm[33], other[33];
    assert(mkdtemp(root) && !chdir(root));
    state.connected = true;

    /* Plain HTTP and an unpaired printer are refused before anything runs. */
    assert(send(false, "POST", "prepare") == 403 && !offers);
    prepare(confirm);
    assert(send(false, "PUT", confirm) == 403 && !formats);
    setup_complete = false;
    assert(send(true, "POST", "prepare") == 403);
    assert(send(true, "PUT", confirm) == 403 && !formats);
    setup_complete = true;

    /* No confirmation, a malformed or wrong one, or a reused one. */
    prepare(confirm);
    assert(send(true, "PUT", "") == 400 && send(true, "PUT", "yes") == 400);
    assert(send(true, "PUT", "0123456789ABCDEF0123456789abcdef") == 400);
    assert(send(true, "POST", "format") == 400 && !formats);
    prepare(confirm);
    memcpy(other, confirm, sizeof(other));
    other[0] = other[0] == 'a' ? 'b' : 'a';
    assert(send(true, "PUT", other) == 409 && outcome("expired"));
    assert(send(true, "PUT", confirm) == 409 && outcome("expired") && !formats); /* spent by the wrong one */
    prepare(other);
    prepare(confirm);
    assert(strcmp(other, confirm) && send(true, "PUT", other) == 409 && outcome("expired") && !formats);

    /* Expired after a minute. */
    prepare(confirm);
    format.issued -= FORMAT_CONFIRM_SECONDS;
    assert(send(true, "PUT", confirm) == 409 && outcome("expired") && !formats);

    /* Busy: print, pending Stop, lost link, unsupported build, upload. */
    printing = true;
    assert(send(true, "POST", "prepare") == 409);
    printing = false;
    prepare(confirm);
    printing = true;
    assert(send(true, "PUT", confirm) == 409 && outcome("rejected") && !formats);
    printing = false;
    prepare(confirm);
    aborting = true;
    assert(send(true, "PUT", confirm) == 409 && !formats);
    assert(send(true, "POST", "prepare") == 409);
    aborting = false;
    state.connected = false;
    assert(send(true, "POST", "prepare") == 409);
    state.connected = true;
    supported = false;
    int before = offers;
    assert(send(true, "POST", "prepare") == 409 && offers == before);
    supported = true;
    next_offer = 0;
    assert(send(true, "POST", "prepare") == 409); /* no eligible card */
    next_offer = 7;
    prepare(confirm);
    int upload = deneb_background_action_share(LOCK);
    assert(upload >= 0 && send(true, "PUT", confirm) == 409 && outcome("rejected") && !formats);
    assert(!close(upload));
    assert(send(true, "PUT", confirm) == 409 && !formats);

    /* A print admitted just before the lock is seen under it; the lock is
     * released and nothing runs. */
    prepare(confirm);
    print_at_lock = true;
    assert(send(true, "PUT", confirm) == 409 && outcome("rejected") && !formats);
    assert(!deneb_background_action_running(LOCK));
    print_at_lock = printing = false;

    /* Manual work passed admission after the last idle publication. A
     * busy service or a lost reply must spend the token without erasing. */
    const int refused[] = {DENEB_COMMAND_STALE, DENEB_COMMAND_UNCONFIRMED, -1};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) {
        prepare(confirm);
        idle_reply = refused[i];
        assert(send(true, "PUT", confirm) == 409 && outcome("rejected") && !formats);
        assert(!deneb_background_action_running(LOCK));
        idle_reply = 0;
        assert(send(true, "PUT", confirm) == 409 && outcome("expired") && !formats);
    }

    /* A worker that never starts gives the lock back. */
    prepare(confirm);
    {
        http_request_t req = {.image_https = true, .content_type = "text/plain", .method = "PUT"};
        http_response_t resp = {.status_code = 200};
        strcpy(req.body, confirm);
        req.body_len = 32;
        api_admin_format_put(&req, &resp);
        assert(resp.admin_action == ADMIN_FORMAT && deneb_background_action_running(LOCK));
        api_admin_abandon(&resp);
        assert(!deneb_background_action_running(LOCK) && format.lock < 0 && !format.confirmed);
    }
    assert(send(true, "PUT", confirm) == 409 && !formats);

    /* Success: the owner runs exactly once, under the lock, then the lock
     * is released and the confirmation cannot be replayed. */
    prepare(confirm);
    assert(send(true, "PUT", confirm) == 200 && !strcmp(data, "{\"formatted\":true}"));
    assert(formats == 1 && held == 1 && !deneb_background_action_running(LOCK));
    assert(send(true, "PUT", confirm) == 409 && outcome("expired") && formats == 1);

    /* A failed format reports failure, not success. */
    result = DENEB_SD_NO_VOLUME;
    prepare(confirm);
    assert(send(true, "PUT", confirm) == 503 && formats == 2 && held == 2);
    assert(!unlink(LOCK) && !chdir("..") && !rmdir(root));
    return 0;
}
