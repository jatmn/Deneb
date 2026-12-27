/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
/* Exercise the actual transport adapters against a local in-process REP peer. */
#ifdef TEST_WEB_BACKEND
#include "api_deneb.h"
#include "api_printer.h"
#include "print_profile.h"
#include "print_backend_route.h"
/* Exercise startup without ever connecting to the system print service. */
#define deneb_print_backend_route_detect() ((deneb_print_backend_route_t){ \
    DENEB_PRINT_BACKEND_NATIVE, "inproc://startup-status", "inproc://startup-commands"})
#include "../src/backend_zmq.c"
#undef deneb_print_backend_route_detect
#else
#include "../../ui/src/backend_comm.c"
#endif
#include <assert.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

#ifndef TEST_WEB_BACKEND
#include <sys/socket.h>

/* The panel's slow-command warning goes to the log socket, not syslog():
 * priority, the 16-byte timestamp logd drops, then the deneb-ui tag. */
static unsigned slow_commands;
ssize_t __wrap_sendto(int fd, const void *buf, size_t len, int flags,
                      const struct sockaddr *to, socklen_t size)
{
    (void)fd;
    (void)to;
    (void)size;
    char tag[32], line[80];
    int end = -1, header = 20 + snprintf(tag, sizeof(tag), "deneb-ui[%d]: ", (int)getpid());
    unsigned elapsed;
    assert(!flags && len > (size_t)header && len - (size_t)header < sizeof(line));
    assert(!memcmp(buf, "<28>", 4) && ((const char *)buf)[19] == ' ');
    assert(!memcmp((const char *)buf + 20, tag, strlen(tag)));
    memcpy(line, (const char *)buf + header, len - (size_t)header);
    line[len - (size_t)header] = '\0';
    assert(sscanf(line, "slow command %u ms%n", &elapsed, &end) == 1 && elapsed >= 250);
    assert(end > 0 && !line[end]);
    slow_commands++;
    return (ssize_t)len;
}
#endif

/* Only an accepted start confirms a material. No start here has a reply. */
void deneb_settings_confirm_material(const char *guid)
{
    fprintf(stderr, "unexpected confirmation of %s\n", guid);
    abort();
}

static const struct {
    const char *reply;
    int expected;
} cases[] = {
    {"{\"status\":\"error\",\"message\":\"busy\"}", -1},
    {"{\"status\":\"stale\",\"message\":\"Print job changed\"}", DENEB_COMMAND_STALE},
    {"{\"status\":\"preparing\",\"message\":\"no pause yet\"}", DENEB_COMMAND_PREPARING},
    {"{\"status\":\"material\",\"message\":\"loaded material not confirmed\"}", DENEB_COMMAND_MATERIAL},
    {"{\"status\":\"changing\",\"message\":\"no material loaded\"}", DENEB_COMMAND_CHANGING},
    {"{\"status\":\"prepared\"}", DENEB_COMMAND_UNCONFIRMED},
    {"{\"status\":\"ok\",\"message\":\"accepted\"}", 0},
    {"{\"status\":\"ok\"", DENEB_COMMAND_UNCONFIRMED},
    {"{\"status\":\"error\"", DENEB_COMMAND_UNCONFIRMED},
    {"", DENEB_COMMAND_UNCONFIRMED},
    {"garbage", DENEB_COMMAND_UNCONFIRMED},
    {"{\"status\":\"ok\",\"operation\":\"18446744073709551615\"}", 0},
    {"{\"status\":\"ok\",\"homesFirst\":\"yes\"}", DENEB_COMMAND_HOMES_FIRST},
    {"{\"shortened\":\"yes\",\"status\":\"ok\"}", DENEB_COMMAND_SHORTENED},
    {"{\"status\":\"error\",\"shortened\":\"yes\"}", -1},
    {"{\"status\":\"ok\",\"nothingStopped\":\"yes\"}", DENEB_COMMAND_NOTHING_STOPPED}
};
#ifdef TEST_WEB_BACKEND
#include "../src/api_print_job.c"

/* Borrow the published pixels only for the synchronous getter assertion. */
void api_http_set_body(http_response_t *resp, const char *data, size_t len)
{
    assert(published_preview && data == (const char *)published_preview->bmp);
    assert(len == sizeof(published_preview->bmp));
    resp->body = (char *)published_preview->bmp;
    resp->body_len = len;
}

static void expect_preview(const char *uuid, bool available)
{
    http_response_t response = {0};
    assert(api_print_job_cura_preview(uuid, &response) == available);
    assert(response.body_len == (available ? BMP_HEADER + PIXEL_BYTES : 0));
}

static void test_preview_lifetime(void *pub)
{
    const char uuid[] = "11111111-2222-4333-8aaa-bbbbbbbbbbbb";
    const char job[] = "10001<{\"denebActive\":true,\"source\":\"Cura\",\"file\":\"model.gcode\","
                       "\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"}";
    const char usb[] = "10001<{\"denebActive\":true,\"source\":\"USB\",\"file\":\"model.gcode\","
                       "\"uuid\":\"22222222-2222-4333-8aaa-bbbbbbbbbbbb\"}";
    const char idle[] = "10001<{\"denebActive\":false}";
    struct cura_preview *image = calloc(1, sizeof(*image));
    assert(image);
    strcpy(image->uuid, uuid);
    strcpy(image->path, "spool/model.gcode");
    strcpy(image->source, "Cura");
    image->tracker = 7;
    publish_preview(image);
    FILE *file = fopen(DENEB_PENDING_JOB_PATH, "w");
    assert(file && fprintf(file, "[{\"deneb_tracker\":7,\"uuid\":\"%s\",\"path\":\"%s\"}]",
                           uuid, image->path) > 0 && !fclose(file));
    expect_preview(uuid, true);
    assert(zmq_send(pub, usb, sizeof(usb) - 1, 0) > 0);
    assert(!backend_zmq_poll());
    expect_preview(uuid, false);
    assert(zmq_send(pub, idle, sizeof(idle) - 1, 0) > 0);
    assert(!backend_zmq_poll());
    expect_preview(uuid, true);

    state.last_update_ms -= DENEB_STATUS_STALE_MS;
    assert(!backend_zmq_poll());
    expect_preview(uuid, false);
    assert(zmq_send(pub, idle, sizeof(idle) - 1, 0) > 0);
    assert(!backend_zmq_poll());
    expect_preview(uuid, true);
    assert(unlink(DENEB_PENDING_JOB_PATH) == 0);
    expect_preview(uuid, false);

    assert(zmq_send(pub, job, sizeof(job) - 1, 0) > 0);
    assert(!backend_zmq_poll());
    expect_preview(uuid, true);
    state.last_update_ms -= DENEB_STATUS_STALE_MS;
    assert(!backend_zmq_poll());
    expect_preview(uuid, false);
    assert(zmq_send(pub, job, sizeof(job) - 1, 0) > 0);
    assert(!backend_zmq_poll());
    expect_preview(uuid, true);

    /* Even an end and a replay of the same identity in one batch must expire it. */
    assert(zmq_send(pub, idle, sizeof(idle) - 1, 0) > 0);
    assert(zmq_send(pub, job, sizeof(job) - 1, 0) > 0);
    assert(!backend_zmq_poll() && state.native_active);
    expect_preview(uuid, false);
    assert(unlink("fixture-history.json") == 0);
}

static void test_status_continues_after_batch(void)
{
    const char *endpoint = "inproc://deneb-status-batch";
    void *pub = zmq_socket(zmq_ctx, ZMQ_XPUB);
    int timeout = 2000;
    assert(pub && zmq_setsockopt(pub, ZMQ_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    assert(zmq_bind(pub, endpoint) == 0);

    status_sock = zmq_socket(zmq_ctx, ZMQ_SUB);
    assert(status_sock);
    assert(zmq_setsockopt(status_sock, ZMQ_SUBSCRIBE, STATUS_TOPIC, strlen(STATUS_TOPIC)) == 0);
    assert(zmq_connect(status_sock, endpoint) == 0);
    char frame[128];
    assert(zmq_recv(pub, frame, sizeof(frame), 0) == (int)sizeof(STATUS_TOPIC));

    for (int i = 1; i <= MAX_STATUS_MSGS + 1; i++) {
        int n = snprintf(frame, sizeof(frame), "10001<{\"X\":%d}", i);
        assert(n > 0 && (size_t)n < sizeof(frame) && zmq_send(pub, frame, (size_t)n, 0) == n);
    }
    assert(backend_zmq_poll());
    assert(state.pos_x == MAX_STATUS_MSGS);
    assert(!backend_zmq_poll());
    assert(state.pos_x == MAX_STATUS_MSGS + 1);

    test_preview_lifetime(pub);
    zmq_close(status_sock);
    status_sock = NULL;
    zmq_close(pub);
}

static void publish_until(void *pub, const char *frame, deneb_manual_state_t manual_state)
{
    int n = (int)strlen(frame);
    uint32_t previous_update = state.last_update_ms;
    for (int i = 0; i < 400; ++i) {
        assert(zmq_send(pub, frame, (size_t)n, 0) == n);
        backend_zmq_poll();
        if (state.connected && state.last_update_ms != previous_update &&
            state.manual_id == 9 && state.manual_state == manual_state)
            return;
        struct timespec pause = {0, 5000000};
        nanosleep(&pause, NULL);
    }
    assert(!"status publication was not observed");
}

static uint64_t test_frame_light(void *pub, uint64_t previous)
{
    static const struct {
        const char *fields;
        int target;
    } samples[] = {
        {",\"frameLightPct\":0", 0},
        {",\"frameLightPct\":50", 50},
        {",\"frameLightPct\":50,\"received_faults\":[1]", 50},
        {NULL, -1}, /* Expire the last publication. */
        {"", -1},   /* Reconnected without a light target. */
        {",\"frameLightPct\":75", 75}
    };
    for (size_t i = 0; i < sizeof(samples) / sizeof(*samples); ++i) {
        int expected = samples[i].target;
        if (samples[i].fields) {
            char frame[128];
            snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"manualState\":%d%s}",
                     (int)DENEB_MANUAL_COMPLETE, samples[i].fields);
            publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        } else {
            state.last_update_ms -= DENEB_STATUS_STALE_MS;
            backend_zmq_poll();
        }
        deneb_printer_status_response_t status;
        backend_zmq_get_printer_status_response(&status);
        char rest[DENEB_PRINTER_ROOT_CAP];
        assert(deneb_printer_status_response_format_um_root(&status, rest, sizeof(rest)) > 0);
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && revision > previous);
        previous = revision;
        const char *views[] = {rest, event + strlen("data: ")};
        for (size_t j = 0; j < 2; ++j) {
            int connected, target;
            assert(!deneb_json_get_bool_value(views[j], "connected", &connected));
            assert(connected == (samples[i].fields != NULL));
            assert(!deneb_json_get_int_value(views[j], "frame_light_pct", &target));
            assert(target == expected);
        }
        http_response_t led = {.status_code = 200}, level = {.status_code = 200};
        api_printer_led_get(NULL, &led);
        api_printer_led_brightness_get(NULL, &level);
        assert(led.status_code == (expected < 0 ? 503 : 200));
        assert(level.status_code == led.status_code);
        if (expected >= 0) {
            char value[8];
            snprintf(value, sizeof(value), "%d", expected);
            assert(!strcmp(level.body, value));
            assert(deneb_json_get_float(led.body, "brightness", -1) == expected);
        }
        free(led.body);
        free(level.body);
    }
    return previous;
}

static uint64_t test_job_material(void *pub, uint64_t previous)
{
    static const struct {
        const char *fields, *expected;
    } samples[] = {
        {"\"denebActive\":true,\"jobMaterial\":\"PLA\"", "PLA"},
        {"\"denebActive\":true,\"jobMaterial\":\"A\\\"B\\\\C\"", "A\"B\\C"},
        {"\"denebActive\":true", NULL},
        {"\"denebActive\":true,\"jobMaterial\":null", NULL},
        {"\"denebActive\":true,\"jobMaterial\":42", NULL},
        {"\"denebActive\":true,\"jobMaterial\":\"0123456789012345678901234567890123456789\"", NULL},
        {"\"denebActive\":false,\"jobMaterial\":\"PLA\"", NULL},
        {"\"req\":\"Printing\",\"jobMaterial\":\"PLA\"", NULL},
        {"\"denebActive\":true,\"jobMaterial\":\"PLA\",\"received_faults\":[1]", NULL},
        {"\"denebActive\":true,\"jobMaterial\":\"PLA\",\"req\":\"Aborting\"", NULL},
        {"\"denebActive\":true,\"jobMaterial\":\"PETG\",\"req\":\"Paused\"", "PETG"},
        {NULL, NULL}, /* Expire the paused status with the material still cached. */
    };
    for (size_t i = 0; i < sizeof(samples) / sizeof(*samples); ++i) {
        const char *expected = samples[i].expected;
        if (samples[i].fields) {
            char frame[256];
            snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"manualState\":%d,"
                     "\"Ttot\":244,\"Tleft\":111,%s}", (int)DENEB_MANUAL_COMPLETE, samples[i].fields);
            publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        } else {
            state.last_update_ms -= DENEB_STATUS_STALE_MS;
            backend_zmq_poll();
            assert(!state.connected);
        }
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && len == strlen(event) && !strcmp(event + len - 3, "}\n\n"));
        if (i < 3 || !state.connected)
            assert(revision > previous); /* A material-only change must invalidate the cached event. */
        previous = revision;

        deneb_printer_status_response_t response;
        backend_zmq_get_printer_status_response(&response);
        char rest[DENEB_PRINTER_ROOT_CAP];
        int n = deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest));
        assert(n > 0);
        size_t full = backend_zmq_add_job_material(rest, sizeof(rest), (size_t)n);
        assert(full == strlen(rest) && rest[full - 1] == '}');
        const char *views[] = {rest, event + strlen("data: ")};
        for (size_t j = 0; j < 2; ++j) {
            char value[40];
            int found = !deneb_json_get_value(views[j], "job_material", value, sizeof(value));
            assert(found == (expected != NULL));
            if (expected) {
                assert(!strcmp(value, expected));
                assert(strstr(views[j], "\"time_total\":244,\"time_left\":111"));
            }
        }
    }
    return previous;
}

static void publish_manual_until(void *pub, deneb_manual_state_t manual_state)
{
    char frame[128];
    snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"manualState\":%d}",
             (int)manual_state);
    publish_until(pub, frame, manual_state);
}

/* Print job summaries read the configured nozzle diameter. */
void deneb_print_profile_read_loaded_nozzle_id(char *out, size_t out_sz)
{
    snprintf(out, out_sz, "0.4");
}

void deneb_print_profile_read_loaded_cluster_material_guid(char *out, size_t size)
{
    assert(size);
    out[0] = '\0';
}

void deneb_print_profile_material_details(const char *guid, deneb_material_record_t *out)
{
    (void)guid;
    memset(out, 0, sizeof(*out));
}

/* The Jobs handler uses this only for HTTP errors. */
void api_http_set_body_str(http_response_t *resp, const char *str)
{
    resp->body = strdup(str);
    resp->body_len = strlen(str);
}

static char *get_jobs_body(void)
{
    http_response_t response = {.status_code = 200};
    api_deneb_print_jobs_get(&(http_request_t){0}, &response);
    assert(response.status_code == 200 && response.body);
    return response.body;
}

static void test_jobs_after_error(void *pub)
{
    /* A failed check releases the reservation and leaves the error on Idle. */
    publish_until(pub, "10001<{\"manualId\":\"9\",\"req\":\"PREPARE\",\"denebActive\":true,"
                  "\"file\":\"bench.gcode\",\"source\":\"Cura\","
                  "\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"}", DENEB_MANUAL_NONE);
    publish_until(pub, "10001<{\"manualId\":\"9\",\"req\":\"Idle\",\"denebActive\":false,"
                  "\"denebStopAllowed\":false,\"file\":\"none\",\"denebState\":\"idle\","
                  "\"denebErrorKey\":\"command_fault\"}", DENEB_MANUAL_NONE);
    char *body = get_jobs_body();
    assert(strstr(body, "\"current\":null"));
    assert(strstr(body, "\"pending\":[]"));
    assert(strstr(body, "\"history\":[{\"name\":\"bench.gcode\""));
    assert(strstr(body, "\"state\":\"error\""));
    free(body);
    assert(!unlink(DENEB_PRINT_HISTORY_PATH));
    assert(state.has_error && !strcmp(state.error_key, "command_fault"));
    assert(!backend_zmq_print_start_allowed() && !backend_zmq_manual_action_allowed());
    assert(backend_zmq_has_active_job()); /* Shared client/command semantics. */

    static const struct {
        const char *fields;
        bool current;
    } faults[] = {
        {"\"denebActive\":false,\"denebErrorKey\":\"controller_unavailable\"", false},
        {"\"denebActive\":false,\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"", true},
        {"\"denebActive\":false,\"source\":\"USB\"", true},
        {"\"denebActive\":false,\"cloud_job_id\":\"cloud-a\"", true},
        {"\"denebActive\":false,\"file\":\"fixture.gcode\"", true},
        {"\"req\":\"Error\"", true}, /* Legacy status lacks denebActive. */
        {"\"denebActive\":false,\"req\":\"Paused\"", true},
        {"\"denebActive\":true,\"denebStopAllowed\":true", true}
    };
    for (size_t i = 0; i < sizeof(faults) / sizeof(faults[0]); ++i) {
        char frame[256];
        snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"denebState\":\"error\",%s}",
                 faults[i].fields);
        publish_until(pub, frame, DENEB_MANUAL_NONE);
        body = get_jobs_body();
        assert(state.has_error);
        assert(strstr(body, faults[i].current ? "\"current\":{" : "\"current\":null"));
        if (faults[i].current)
            assert(strstr(body, "\"state\":\"error\""));
        free(body);
    }
    publish_manual_until(pub, DENEB_MANUAL_NONE);
    assert(!unlink(DENEB_PRINT_HISTORY_PATH));
}

/* Stop can wait for the controller. The job keeps its name until it ends,
 * and nothing later inherits it. */
static void test_stopped_job_name(void *pub)
{
    /* The job, the file that is reported during Stop, and the name after it.
     * An upload names its owner as the source. */
    static const struct { const char *job, *file, *name, *source; } cases[] = {
        {"bench.gcode", "bench.gcode", "bench.gcode", "Cura"},
        {"Macro Lens.gcode", "Macro Lens.gcode", "Macro Lens.gcode", "operator@workstation"},
        {"sample-home_and_center_head.gcode", "sample-home_and_center_head.gcode",
         "sample-home_and_center_head.gcode", "Cura"},
        {"bench.gcode", "none", "", "Cura"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char frame[320];
        snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"req\":\"PREPARE\","
                 "\"denebActive\":true,\"file\":\"%s\",\"source\":\"%s\","
                 "\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"}", cases[i].job, cases[i].source);
        publish_until(pub, frame, DENEB_MANUAL_NONE);
        assert(!strcmp(state.filename, cases[i].job));
        for (int repeat = 0; repeat < 2; ++repeat) {
            snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"req\":\"ABORT\","
                     "\"denebActive\":true,\"file\":\"%s\",\"source\":\"%s\","
                     "\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"}", cases[i].file, cases[i].source);
            publish_until(pub, frame, DENEB_MANUAL_NONE);
            assert(!strcmp(state.filename, cases[i].name));
        }
        publish_until(pub, "10001<{\"manualId\":\"9\",\"req\":\"Idle\",\"denebActive\":false,"
                      "\"denebStopAllowed\":false,\"file\":\"none\",\"denebState\":\"idle\"}",
                      DENEB_MANUAL_NONE);
        assert(!state.filename[0]);
        char *body = get_jobs_body(), expected[64];
        snprintf(expected, sizeof(expected), "\"history\":[{\"name\":\"%s\"", cases[i].name);
        assert(strstr(body, "\"current\":null") && strstr(body, expected));
        assert(strstr(body, "\"state\":\"stopped\""));
        free(body);
        assert(!unlink(DENEB_PRINT_HISTORY_PATH));
    }
}

static void test_plate_removal(void *pub)
{
    const char active[] = "10001<{\"manualId\":\"9\",\"req\":\"Printing\",\"denebActive\":true,"
        "\"file\":\"fixture.gcode\",\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\","
        "\"cloud_job_id\":\"cloud-a\",\"Ttot\":120,\"Tleft\":15}";
    const char complete[] = "10001<{\"manualId\":\"9\",\"manualState\":2,\"req\":\"Complete\","
        "\"denebActive\":false,\"plateId\":\"987654321\","
        "\"plateJobUuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"}";
    const char restored[] = "10001<{\"manualId\":\"9\",\"req\":\"Idle\",\"plateId\":\"123456789\"}";
    deneb_print_job_summary_t job;
    publish_manual_until(pub, DENEB_MANUAL_COMPLETE);
    publish_until(pub, active, DENEB_MANUAL_NONE);
    backend_zmq_get_job_summary(&job);
    assert(job.active && job.created_at > 0);
    long long started = job.created_at;
    publish_until(pub, complete, DENEB_MANUAL_COMPLETE);
    publish_until(pub, complete, DENEB_MANUAL_COMPLETE);
    assert(!backend_zmq_has_active_job());
    assert(!strcmp(backend_zmq_get_client_status_label(), "printing"));
    assert(backend_zmq_get_cleanup_job(&job));
    assert(job.created_at == started && job.time_elapsed == 120 && job.started);
    char json[2048];
    assert(deneb_print_job_summary_format_cluster_active_response(
        &job, "printer", "2026-01-01T00:00:00Z", json, sizeof(json)) > 0);
    assert(strstr(json, "\"status\":\"wait_cleanup\"") && strstr(json, "fixture.gcode"));
    assert(strstr(json, "11111111-2222-4333-8aaa-bbbbbbbbbbbb") && strstr(json, "cloud-a"));
    assert(!strstr(json, "plateId") && !strstr(json, "987654321"));
    state.last_update_ms -= DENEB_STATUS_STALE_MS;
    backend_zmq_poll();
    assert(!backend_zmq_get_cleanup_job(&job));
    assert(!strcmp(backend_zmq_get_client_status_label(), "offline"));
    publish_until(pub, complete, DENEB_MANUAL_COMPLETE);
    assert(backend_zmq_get_cleanup_job(&job));
    publish_until(pub, restored, DENEB_MANUAL_NONE);
    assert(!backend_zmq_get_cleanup_job(&job));
    assert(!strcmp(backend_zmq_get_client_status_label(), "printing"));
    /* The print service has started again and still ends the last moves. */
    publish_until(pub, "10001<{\"manualId\":\"9\",\"manualState\":2,\"req\":\"STARTING\","
        "\"denebActive\":false,\"plateId\":\"123456789\"}", DENEB_MANUAL_COMPLETE);
    assert(!strcmp(backend_zmq_get_status_label(), "pre_print"));
    assert(!strcmp(backend_zmq_get_client_status_label(), "pre_print"));
    assert(!backend_zmq_has_active_job() && !backend_zmq_get_cleanup_job(&job));
    assert(!backend_zmq_print_start_allowed() && !backend_zmq_manual_action_allowed());
    publish_until(pub, restored, DENEB_MANUAL_NONE);
    publish_manual_until(pub, DENEB_MANUAL_COMPLETE);
    assert(!strcmp(backend_zmq_get_client_status_label(), "idle"));
    assert(!backend_zmq_get_cleanup_job(&job));
    /* Cura 5.13 shows Finished whenever elapsed reaches total, including
     * 0/0. Keep the removal prompt but show Aborted on a stopped print. */
    const char stopped[] = "10001<{\"manualId\":\"9\",\"manualState\":2,\"req\":\"Idle\","
        "\"denebActive\":false,\"plateId\":\"987654321\","
        "\"plateJobUuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"}";
    const int totals[] = {0, 120};
    for (size_t i = 0; i < sizeof(totals) / sizeof(totals[0]); ++i) {
        char frame[256];
        publish_until(pub, active, DENEB_MANUAL_NONE);
        snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"req\":\"ABORT\","
                 "\"denebActive\":true,\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\","
                 "\"Ttot\":%d,\"Tleft\":0}", totals[i]);
        publish_until(pub, frame, DENEB_MANUAL_NONE);
        assert(state.time_total == totals[i] && state.time_left == 0);
        publish_until(pub, stopped, DENEB_MANUAL_COMPLETE);
        assert(!backend_zmq_has_active_job());
        assert(backend_zmq_get_cleanup_job(&job));
        assert(!strcmp(job.state, "wait_cleanup"));
        assert(job.time_elapsed >= 0 && job.time_elapsed < job.time_total);
        publish_manual_until(pub, DENEB_MANUAL_NONE);
        assert(!backend_zmq_get_cleanup_job(&job));
    }
    /* The service can end a print like Stop does. The reason stays for our own
     * pages, and stock clients still get the removal prompt. A controller
     * fault never looks like a print that waits for its removal. */
    const struct { const char *key, *category; bool prompt; } ends[] = {
        {"bed_timeout", "heating", true}, {"nozzle_timeout", "heating", true},
        {"job_unreadable", "storage", true}, {"serial_fault", "transport", false},
    };
    for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); ++i) {
        char reason[128], frame[512];
        snprintf(reason, sizeof(reason), "\"denebErrorKey\":\"%s\",\"denebErrorCategory\":\"%s\","
                 "\"denebErrorDetail\":\"too slow\"", ends[i].key, ends[i].category);
        publish_until(pub, active, DENEB_MANUAL_NONE);
        snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"req\":\"ABORT\",\"denebActive\":true,"
                 "\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\",\"Ttot\":120,\"Tleft\":0,%s}", reason);
        publish_until(pub, frame, DENEB_MANUAL_NONE);
        snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"manualState\":2,\"req\":\"Idle\","
                 "\"denebActive\":false,\"plateId\":\"987654321\","
                 "\"plateJobUuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\",%s}", reason);
        publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        assert(state.has_error && !strcmp(state.error_key, ends[i].key));
        assert(!strcmp(backend_zmq_get_status_label(), "error"));
        assert(!strcmp(backend_zmq_get_client_status_label(), ends[i].prompt ? "printing" : "error"));
        assert(backend_zmq_get_cleanup_job(&job) == ends[i].prompt);
        if (ends[i].prompt) {
            assert(!strcmp(job.state, "wait_cleanup") && !strcmp(job.name, "fixture.gcode"));
            assert(job.time_elapsed >= 0 && job.time_elapsed < job.time_total);
        }
        state.last_update_ms -= DENEB_STATUS_STALE_MS;
        backend_zmq_poll();
        assert(!backend_zmq_get_cleanup_job(&job));
        assert(strcmp(backend_zmq_get_client_status_label(), "printing"));
        publish_manual_until(pub, DENEB_MANUAL_NONE);
        assert(!backend_zmq_get_cleanup_job(&job));
    }
    /* A completed job after a gap may belong to another request. */
    publish_until(pub, active, DENEB_MANUAL_NONE);
    publish_until(pub, "10001<{\"manualId\":\"9\",\"manualState\":2,\"req\":\"Complete\","
        "\"denebActive\":false,\"plateId\":\"123456789\","
        "\"plateJobUuid\":\"22222222-2222-4333-8aaa-bbbbbbbbbbbb\"}", DENEB_MANUAL_COMPLETE);
    assert(!backend_zmq_get_cleanup_job(&job));
    assert(!strcmp(backend_zmq_get_client_status_label(), "printing"));
    publish_manual_until(pub, DENEB_MANUAL_NONE);
    assert(!unlink(DENEB_PRINT_HISTORY_PATH));
}

static void expect_missing_flags(const char *json, bool nozzle, bool bed)
{
    assert((strstr(json, "\"nozzle_temp_missing\":true") != NULL) == nozzle);
    assert((strstr(json, "\"bed_temp_missing\":true") != NULL) == bed);
}

/* The routes for one part of the printer have no connected field, so a lost
 * print service is a missing reading there. */
static void expect_part_routes(bool nozzle, bool bed)
{
    static void (*const routes[])(const http_request_t *, http_response_t *) = {
        api_printer_bed_get, api_printer_bed_temp_get, api_printer_hotend_temp_get
    };
    for (size_t i = 0; i < 3; ++i) {
        http_response_t part = {.status_code = 200};
        routes[i](NULL, &part);
        assert(part.status_code == 200 && strstr(part.body, "\"current\":0.0,\"target\":0.0"));
        expect_missing_flags(part.body, i == 2 && nozzle, i < 2 && bed);
        free(part.body);
    }
    static int (*const formats[])(const deneb_printer_status_response_t *, char *, size_t) = {
        deneb_printer_status_response_format_um_extruder,
        deneb_printer_status_response_format_um_extruders
    };
    deneb_printer_status_response_t response;
    char part[640];
    backend_zmq_get_printer_status_response(&response);
    for (size_t i = 0; i < 2; ++i) {
        assert(formats[i](&response, part, sizeof(part)) > 0);
        expect_missing_flags(part, nozzle, false);
        assert(deneb_printer_status_response_format_um_hotend(&response, (int)i, part,
                                                              sizeof(part)) > 0);
        expect_missing_flags(part, nozzle, false);
    }
}

static uint64_t test_missing_readings(void *pub, uint64_t previous)
{
    /* Only availability changes. The numeric placeholders stay zero. */
    static const struct {
        const char *fields;
        bool nozzle, bed;
    } samples[] = {
        {"", false, false},
        {",\"headMissing\":true", true, false},
        {",\"headMissing\":true,\"bedMissing\":true", true, true},
        {",\"bedMissing\":true", false, true},
        {"", false, false},
        {",\"denebErrorKey\":\"controller_unavailable\"", true, true},
        {"", false, false}
    };
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); ++i) {
        char frame[256], rest[DENEB_PRINTER_ROOT_CAP];
        bool nozzle = samples[i].nozzle, bed = samples[i].bed;
        snprintf(frame, sizeof(frame),
                 "10001<{\"manualId\":\"9\",\"manualState\":%d,\"received_faults\":[1],"
                 "\"headTcur\":0,\"bedTcur\":0%s}", (int)DENEB_MANUAL_COMPLETE, samples[i].fields);
        publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        deneb_printer_status_response_t response;
        backend_zmq_get_printer_status_response(&response);
        response.profile.nozzle_id = "0.4";
        assert(deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest)) > 0);
        assert(strstr(rest, "\"bed\":{\"temperature\":{\"current\":0.0,"));
        assert(strstr(rest, "\"hotend\":{\"id\":\"0.4\",\"serial\":\"\",\"temperature\":{\"current\":0.0,"));
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && revision > previous && len == strlen(event));
        previous = revision;
        expect_missing_flags(event, nozzle, bed);
        expect_missing_flags(rest, nozzle, bed);
        expect_part_routes(nozzle, bed);
    }
    state.last_update_ms -= DENEB_STATUS_STALE_MS;
    backend_zmq_poll();
    assert(!state.connected);
    expect_part_routes(true, true);
    /* The interrupted-print notice reaches SSE only while it is published. */
    for (int shown = 1; shown >= 0; --shown) {
        char frame[256];
        snprintf(frame, sizeof(frame),
                 "10001<{\"manualId\":\"9\",\"manualState\":%d,\"received_faults\":[1],"
                 "\"headTcur\":0,\"bedTcur\":0%s}", (int)DENEB_MANUAL_COMPLETE,
                 shown ? ",\"printInterrupted\":true" : "");
        publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && revision > previous && len == strlen(event));
        previous = revision;
        assert(state.print_interrupted == (shown != 0));
        assert((strstr(event, "\"print_interrupted\":true,") != NULL) == (shown != 0));
    }
    return previous;
}

/* A delayed check can finish while every other field stays unchanged. */
static uint64_t test_job_warning(void *pub, uint64_t previous)
{
    static const struct {
        const char *fields;
        int visible;
    } samples[] = {
        {"\"denebActive\":true", 0},
        {"\"denebActive\":true,\"jobWarning\":\"T1 on line 2\"", 1},
        {"\"denebActive\":true,\"jobWarning\":\"T1 on line 3\"", 1},
        {"\"denebActive\":true", 0},
        {"\"denebActive\":true,\"jobWarning\":\"T1\"", 1},
        {"\"denebActive\":true,\"jobWarning\":\"T1\",\"received_faults\":[1]", 0},
        {"\"denebActive\":false,\"jobWarning\":\"T1\"", 0}
    };
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); ++i) {
        char frame[256], rest[DENEB_PRINTER_ROOT_CAP];
        snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"manualState\":%d,"
                 "\"req\":\"PREPARE\",%s}", (int)DENEB_MANUAL_COMPLETE, samples[i].fields);
        publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && revision > previous && len == strlen(event));
        assert(!strcmp(event + len - 3, "}\n\n"));
        previous = revision;
        deneb_printer_status_response_t response;
        backend_zmq_get_printer_status_response(&response);
        int n = deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest));
        assert(n > 0 && (size_t)n == strlen(rest));
        const char *views[] = {event + strlen("data: "), rest};
        for (size_t j = 0; j < 2; ++j) {
            char value[128];
            int found = !deneb_json_get_value(views[j], "job_warning", value, sizeof(value));
            assert(found == samples[i].visible);
            if (found)
                assert(!strcmp(value, state.job_warning));
        }
        /* A tight response loses only the optional warning. */
        if (samples[i].visible) {
            int tight = deneb_printer_status_response_format_um_root(&response, rest, (size_t)n);
            assert(tight > 0 && rest[tight - 1] == '}' && !strstr(rest, "job_warning"));
        }
    }
    return previous;
}

static uint64_t test_long_status_event(void *pub, uint64_t previous_revision)
{
    char filename[128], firmware[64], machine[16];
    char file_json[256], firmware_json[128], machine_json[32];
    memset(filename, '"', sizeof(filename) - sizeof(".gcode"));
    memcpy(filename + sizeof(filename) - sizeof(".gcode"), ".gcode", sizeof(".gcode"));
    memset(firmware, '"', sizeof(firmware) - 1);
    firmware[sizeof(firmware) - 1] = '\0';
    memset(machine, '"', sizeof(machine) - 1);
    machine[sizeof(machine) - 1] = '\0';
    deneb_json_escape_string(filename, file_json, sizeof(file_json));
    deneb_json_escape_string(firmware, firmware_json, sizeof(firmware_json));
    deneb_json_escape_string(machine, machine_json, sizeof(machine_json));

    char frame[1536];
    int n = snprintf(frame, sizeof(frame),
        "10001<{\"file\":\"%s\",\"firmware\":\"%s\",\"machineType\":\"%s\","
        "\"denebErrorKey\":\"controller_unavailable\",\"denebErrorDetail\":\"%s\","
        "\"denebErrorCategory\":\"serial\",\"flowLastResponse\":\"%s\","
        "\"headTcur\":197.5,\"headTset\":198,\"bedTcur\":63,\"bedTset\":65,"
        "\"topcapTemperature\":45,\"topcapIsPresent\":true,"
        "\"X\":182.5,\"Y\":183.5,\"Z\":184.5,\"Ttot\":2147483647,\"Tleft\":1987654321,"
        "\"pcbId\":1234567890,\"pcbIdValid\":true,\"denebActive\":true,\"denebStopAllowed\":true,"
        "\"manualId\":\"9\",\"manualState\":%d}",
        file_json, firmware_json, machine_json, file_json, file_json, (int)DENEB_MANUAL_RUNNING);
    assert(n > 0 && (size_t)n < sizeof(frame));
    publish_until(pub, frame, DENEB_MANUAL_RUNNING);

    size_t len;
    uint64_t revision;
    const char *event = backend_zmq_get_status_event(&len, &revision);
    assert(event && revision > previous_revision && len > 1056 && len == strlen(event));
    const char *json = event + strlen("data: ");
    char value[128];
    assert(deneb_json_get_value(json, "filename", value, sizeof(value)) == 0);
    assert(strcmp(value, filename) == 0);
    assert(deneb_json_get_value(json, "firmware", value, sizeof(value)) == 0);
    assert(strcmp(value, firmware) == 0);
    assert(deneb_json_get_value(json, "machine_type", value, sizeof(value)) == 0);
    assert(strcmp(value, machine) == 0);
    assert(strstr(json, "\"controller_identity\":\"complete\","));

    /* Escaped diagnostics and both missing flags must fit the REST fallback. */
    assert(strstr(json, "\"diagnostics\":{\"error_key\":\"controller_unavailable\""));
    assert(strstr(json, "\"error_category\":\"serial\""));
    assert(deneb_json_get_value(json, "error_detail", value, sizeof(value)) == 0);
    assert(!strcmp(value, filename));
    deneb_printer_status_response_t response;
    backend_zmq_get_printer_status_response(&response);
    response.profile.material_guid = DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID;
    char rest[DENEB_PRINTER_ROOT_CAP];
    int bytes = deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest));
    assert(bytes >= 2048 && (size_t)bytes == strlen(rest));
    assert(strstr(rest, "\"nozzle_temp_missing\":true,") && strstr(rest, "\"bed_temp_missing\":true,"));
    assert(deneb_json_get_value(rest, "error_detail", value, sizeof(value)) == 0);
    assert(!strcmp(value, filename));
    assert(deneb_json_get_value(rest, "flow_last_response", value, sizeof(value)) == 0);
    assert(!strcmp(value, filename));
    assert(strstr(rest, "\"controller_identity\":\"complete\","));
    return revision;
}

static uint64_t test_resume_notice(void *pub, uint64_t previous)
{
    /* A hint-only change must invalidate the cached event in both directions.
     * Neither interface may infer the hint from the zero live nozzle target. */
    for (unsigned i = 0; i < 4; ++i) {
        char frame[256], rest[DENEB_PRINTER_ROOT_CAP];
        snprintf(frame, sizeof(frame),
                 "10001<{\"manualId\":\"9\",\"manualState\":%d,\"req\":\"%s\","
                 "\"headTset\":0%s}", (int)DENEB_MANUAL_COMPLETE,
                 i == 3 ? "Idle" : DENEB_PRINT_REQ_PAUSED,
                 i & 1 ? ",\"resumeNeedsStop\":true" : "");
        publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && revision > previous && len == strlen(event));
        previous = revision;
        deneb_printer_status_response_t response;
        backend_zmq_get_printer_status_response(&response);
        assert(deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest)) > 0);
        const char *hint = "\"resume_needs_stop\":true,";
        assert((strstr(event, hint) != NULL) == (i == 1));
        assert((strstr(rest, hint) != NULL) == (i == 1));
    }
    return previous;
}

/* The same for Pause while a print prepares. Without a print it means nothing. */
static uint64_t test_pause_notice(void *pub, uint64_t previous)
{
    for (unsigned i = 0; i < 4; ++i) {
        char frame[256], rest[DENEB_PRINTER_ROOT_CAP];
        snprintf(frame, sizeof(frame),
                 "10001<{\"manualId\":\"9\",\"manualState\":%d,\"req\":\"%s\"%s}",
                 (int)DENEB_MANUAL_COMPLETE, i == 3 ? DENEB_PRINT_REQ_IDLE : DENEB_PRINT_REQ_PREPARE,
                 i == 3 ? ",\"pauseUnavailable\":true" :
                 i == 1 ? ",\"denebActive\":true,\"pauseUnavailable\":true" : ",\"denebActive\":true");
        publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && revision > previous && len == strlen(event));
        previous = revision;
        deneb_printer_status_response_t response;
        backend_zmq_get_printer_status_response(&response);
        assert(deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest)) > 0);
        const char *hint = "\"pause_unavailable\":true,";
        assert((strstr(event, hint) != NULL) == (i == 1));
        assert((strstr(rest, hint) != NULL) == (i == 1));
    }
    return previous;
}

/* Cura takes Pause away for "pre_print" and "pausing". The other job routes
 * keep "printing". */
static void check_cluster_job(const char *expected)
{
    deneb_print_job_summary_t job, plain;
    char json[1024], field[32];
    backend_zmq_get_job_summary(&plain);
    backend_zmq_get_cluster_job_summary(&job);
    assert(job.active == plain.active && job.active == (expected != NULL));
    if (!expected)
        return;
    assert(!strcmp(plain.state, strcmp(expected, "paused") ? "printing" : "paused"));
    assert(deneb_print_job_summary_format_cluster_active_response(&job, "11111111-2222-4333-8aaa-bbbbbbbbbbbb",
                                                                  "2026-01-01T00:00:00.000Z", json, sizeof(json)) > 0);
    snprintf(field, sizeof(field), "\"status\":\"%s\"", expected);
    assert(strstr(json, field));
}

static void test_cluster_job_states(void *pub)
{
    const struct {
        const char *req, *extra, *expected;
    } cases[] = {
        {DENEB_PRINT_REQ_PREPARE, ",\"pauseUnavailable\":true", "pre_print"},
        {DENEB_PRINT_REQ_PREPARE, "", "printing"},
        {DENEB_PRINT_REQ_PAUSING, "", "pausing"},
        {DENEB_PRINT_REQ_PAUSED, "", "paused"},
        {DENEB_PRINT_REQ_ABORTING, ",\"pauseUnavailable\":true", "printing"},
        {DENEB_PRINT_REQ_IDLE, "", NULL},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char frame[256];
        snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"manualState\":%d,\"req\":\"%s\","
                 "\"denebActive\":%s,\"file\":\"same.gcode\"%s}", (int)DENEB_MANUAL_COMPLETE,
                 cases[i].req, cases[i].expected ? "true" : "false", cases[i].extra);
        publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        check_cluster_job(cases[i].expected);
    }
}

static uint64_t test_job_run(void *pub, uint64_t previous)
{
    /* A reprint of the same paused file differs only by its run ID. Both
     * interfaces carry it exactly, and a run change alone is an update. */
    const char *runs[] = {"18446744073709551615", "18446744073709551614", NULL};
    for (size_t i = 0; i < 3; ++i) {
        char frame[256], rest[DENEB_PRINTER_ROOT_CAP], expected[48];
        snprintf(frame, sizeof(frame),
                 "10001<{\"manualId\":\"9\",\"manualState\":%d,\"req\":\"%s\","
                 "\"file\":\"same.gcode\"%s%s%s}", (int)DENEB_MANUAL_COMPLETE,
                 DENEB_PRINT_REQ_PAUSED, runs[i] ? ",\"jobRun\":\"" : "",
                 runs[i] ? runs[i] : "", runs[i] ? "\"" : "");
        publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && revision > previous && len == strlen(event));
        previous = revision;
        deneb_printer_status_response_t response;
        backend_zmq_get_printer_status_response(&response);
        assert(deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest)) > 0);
        if (runs[i]) {
            snprintf(expected, sizeof(expected), "\"job_run\":\"%s\",", runs[i]);
            assert(strstr(event, expected) && strstr(rest, expected));
        } else {
            assert(!strstr(event, "job_run") && !strstr(rest, "job_run"));
        }
    }
    return previous;
}

/* The largest possible event must still be served: an event that does not
 * fit STATUS_EVENT_CAP is dropped together with every SSE client. */
static void test_worst_case_status_event(void)
{
    printer_state_t saved = state;
    deneb_print_backend_route_t saved_route = backend_route;
    char url[256] = "", route[256], event[STATUS_EVENT_CAP];

    memset(state.filename, '"', sizeof(state.filename) - 1);
    state.filename[sizeof(state.filename) - 1] = '\0';
    memset(state.firmware, '"', sizeof(state.firmware) - 1);
    state.firmware[sizeof(state.firmware) - 1] = '\0';
    memset(state.machine_type, '"', sizeof(state.machine_type) - 1);
    state.machine_type[sizeof(state.machine_type) - 1] = '\0';
    state.nozzle_temp_cur = state.nozzle_temp_set = -FLT_MAX;
    memset(state.job_material, '"', sizeof(state.job_material) - 1);
    state.job_material[sizeof(state.job_material) - 1] = '\0';
    state.bed_temp_cur = state.bed_temp_set = state.topcap_temp_cur = -FLT_MAX;
    state.pos_x = state.pos_y = state.pos_z = state.progress = -FLT_MAX;
    state.nozzle_temp_missing = state.bed_temp_missing = state.print_interrupted = true;
    state.job_run = UINT64_MAX;
    state.time_total = state.time_left = state.pcb_id = INT_MIN;
    state.connected = true;
    /* "pre_print" (9 bytes) is the longest label. It needs a native job in a
     * lifecycle request and leaves is_printing "false". A complete identity
     * ("complete" + "true") is as long as any other identity state. */
    state.is_printing = false;
    state.has_native_active = state.native_active = true;
    snprintf(state.current_req, sizeof(state.current_req), "%s", DENEB_PRINT_REQ_PREPARE);
    state.has_error = state.is_paused = state.topcap_present = false;
    /* One byte short must preserve the core object. An exact fit must
     * include all 39 escaped bytes, the closing brace and the terminator. */
    char json[128] = "{\"x\":1}";
    size_t core = strlen(json);
    size_t cap = sizeof("{\"x\":1,\"job_material\":\"\"}") + 2 * strlen(state.job_material);
    assert(backend_zmq_add_job_material(json, cap - 1, core) == core && !strcmp(json, "{\"x\":1}"));
    assert(backend_zmq_add_job_material(json, cap, core) == cap - 1);
    char value[sizeof(state.job_material)];
    assert(!deneb_json_get_value(json, "job_material", value, sizeof(value)));
    assert(!strcmp(value, state.job_material));
    state.pcb_id_valid = true;
    history_revision = UINT_MAX;
    /* Pad the route URL until the route fields fill their 255-byte buffer. */
    backend_route.status_url = url;
    backend_route.command_url = "";
    int base = deneb_print_backend_route_json_fields(&backend_route, route, sizeof(route));
    assert(base > 0 && base < 255);
    memset(url, 'u', (size_t)(255 - base));
    assert(deneb_print_backend_route_json_fields(&backend_route, route, sizeof(route)) == 255);

    ++status_revision;
    size_t full;
    uint64_t revision;
    const char *wire = backend_zmq_get_status_event(&full, &revision);
    assert(wire && full < STATUS_EVENT_CAP && full == strlen(wire));
    assert(!strcmp(wire + full - 3, "}\n\n"));
    if (strstr(wire, "\"job_material\"")) {
        assert(!deneb_json_get_value(wire + strlen("data: "), "job_material", value, sizeof(value)));
        assert(!strcmp(value, state.job_material));
    }

    assert(!strcmp(backend_zmq_get_status_label(), DENEB_PRINT_PHASE_NAME_PRE_PRINT));
    memset(state.job_warning, '"', sizeof(state.job_warning) - 1);
    state.job_warning[sizeof(state.job_warning) - 1] = '\0';
    size_t len = serialize_status_event(event);
    assert(len > 0 && len == strlen(event));
    assert(!strcmp(event + len - 3, "}\n\n"));
    if (strstr(event, "\"job_warning\"")) {
        char value[sizeof(state.job_warning)];
        assert(!deneb_json_get_value(event + strlen("data: "), "job_warning", value, sizeof(value)));
        assert(!strcmp(value, state.job_warning));
    }
    assert(strstr(event, "\"controller_identity\":\"complete\","));
    assert(strstr(event, "\"history_revision\":4294967295,"));
    assert(strstr(event, "\"job_run\":\"18446744073709551615\","));
    deneb_printer_status_response_t response;
    backend_zmq_get_printer_status_response(&response);
    assert(response.history_revision == UINT_MAX);
    history_revision = 0;
    assert(strstr(event, "\"print_interrupted\":true,"));
    assert(!strstr(event, "\"diagnostics\""));
    state.has_error = true;
    printer_state_t previous = state;
    memset(state.error_detail, '"', sizeof(state.error_detail) - 1);
    state.error_detail[sizeof(state.error_detail) - 1] = '\0';
    assert(status_fields_changed(&previous));
    previous = state;
    memset(state.error_key, '"', sizeof(state.error_key) - 1);
    state.error_key[sizeof(state.error_key) - 1] = '\0';
    assert(status_fields_changed(&previous));
    previous = state;
    memset(state.error_category, '"', sizeof(state.error_category) - 1);
    state.error_category[sizeof(state.error_category) - 1] = '\0';
    assert(status_fields_changed(&previous));
    assert(!status_fields_changed(&state));
    len = serialize_status_event(event);
    assert(len > 0 && len == strlen(event));
    char detail[sizeof(state.error_detail)];
    assert(deneb_json_get_value(event + strlen("data: "), "error_detail", detail, sizeof(detail)) == 0);
    assert(!strcmp(detail, state.error_detail));
    assert(strstr(event, "\"error_advice\":\"other\"},"));
    char rest[DENEB_PRINTER_ROOT_CAP];
    backend_zmq_get_printer_status_response(&response);
    response.profile.material_guid = DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID;
    assert(deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest)) > 0);
    assert(strstr(rest, "\"job_run\":\"18446744073709551615\","));
    state = saved;
    backend_route = saved_route;
}

static uint64_t test_file_refusal(void *pub, uint64_t previous)
{
    const char *ids[] = {"18446744073709551615", "18446744073709551614"};
    for (size_t i = 0; i < 2; ++i) {
        char frame[384], rest[DENEB_PRINTER_ROOT_CAP], expected[48];
        snprintf(frame, sizeof(frame),
                 "10001<{\"manualId\":\"9\",\"manualState\":0,\"denebState\":\"idle\","
                 "\"denebActive\":false,\"denebStopAllowed\":false,\"req\":\"Idle\","
                 "\"denebErrorKey\":\"command_fault\",\"denebErrorCategory\":\"command\","
                 "\"denebErrorDetail\":\"Line 5\",\"received_faults\":[],\"fileRefusalId\":\"%s\"}",
                 ids[i]);
        publish_until(pub, frame, DENEB_MANUAL_NONE);
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && len == strlen(event) && revision > previous);
        previous = revision;
        deneb_printer_status_response_t response;
        backend_zmq_get_printer_status_response(&response);
        assert(deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest)) > 0);
        snprintf(expected, sizeof(expected), "\"file_refusal_id\":\"%s\"", ids[i]);
        assert(strstr(event, expected) && strstr(rest, expected));
    }
    state.last_update_ms -= DENEB_STATUS_STALE_MS;
    backend_zmq_poll();
    size_t len;
    uint64_t revision;
    const char *event = backend_zmq_get_status_event(&len, &revision);
    assert(event && revision > previous && !strstr(event, "file_refusal_id"));
    return revision;
}

/* Identity reaches SSE and REST only as reported by M115: missing, partial,
 * populated, then empty again when a later status reports no identity. */
static uint64_t test_controller_identity(void *pub, uint64_t previous)
{
    static const struct {
        const char *fields, *firmware, *machine, *pcb, *state;
    } samples[] = {
        {"\"firmware\":\"\",\"machineType\":\"\",\"pcbId\":0,\"pcbIdValid\":false",
         "", "", "\"pcb_id\":0,\"pcb_id_valid\":false,", "unknown"},
        {"\"firmware\":\"Marlin\",\"machineType\":\"\",\"pcbId\":0,\"pcbIdValid\":false",
         "Marlin", "", "\"pcb_id\":0,\"pcb_id_valid\":false,", "partial"},
        {"\"firmware\":\"Jan 01 2000 00:00:00\",\"machineType\":\"E2\",\"pcbId\":4,"
         "\"pcbIdValid\":true",
         "Jan 01 2000 00:00:00", "E2", "\"pcb_id\":4,\"pcb_id_valid\":true,", "complete"},
        {"\"firmware\":\"\",\"machineType\":\"\",\"pcbId\":0,\"pcbIdValid\":false",
         "", "", "\"pcb_id\":0,\"pcb_id_valid\":false,", "unknown"},
    };
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); ++i) {
        char frame[256], rest[DENEB_PRINTER_ROOT_CAP], value[64], expected[64];
        snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"manualState\":%d,%s}",
                 (int)DENEB_MANUAL_COMPLETE, samples[i].fields);
        publish_until(pub, frame, DENEB_MANUAL_COMPLETE);
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && revision > previous && len == strlen(event));
        previous = revision;
        deneb_printer_status_response_t response;
        backend_zmq_get_printer_status_response(&response);
        assert(deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest)) > 0);
        snprintf(expected, sizeof(expected), "\"controller_identity\":\"%s\",", samples[i].state);
        const char *views[] = {event + strlen("data: "), rest};
        for (size_t v = 0; v < 2; ++v) {
            assert(deneb_json_get_value(views[v], "firmware", value, sizeof(value)) == 0);
            assert(!strcmp(value, samples[i].firmware));
            assert(deneb_json_get_value(views[v], "machine_type", value, sizeof(value)) == 0);
            assert(!strcmp(value, samples[i].machine));
            assert(strstr(views[v], samples[i].pcb) && strstr(views[v], expected));
        }
    }
    return previous;
}

/* A preflight refusal is still a diagnostic, but not an active print. Changing
 * only the retry decision must invalidate the cached event as well. */
static uint64_t test_policy_retry(void *pub, uint64_t previous)
{
    static const struct {
        const char *fields;
        int active, allowed;
        const char *category;
    } cases[] = {
        {"\"received_faults\":[]", 0, 0, "storage"},
        {"\"received_faults\":[],\"policyRefused\":true", 0, 1, "storage"},
        {"\"received_faults\":[1],\"policyRefused\":true", 0, 0, "storage"},
        {"\"received_faults\":[],\"policyRefused\":true", 0, 0, "thermal"},
        {"\"received_faults\":[]", 0, 0},
        {"\"received_faults\":[],\"policyRefused\":true", 0, 1},
        {"\"received_faults\":[1],\"policyRefused\":true", 0, 0},
        {"\"received_faults\":[],\"policyRefused\":true,\"plateId\":\"7\"", 0, 0},
        {"\"received_faults\":[],\"policyRefused\":true", 1, 0}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char frame[512], rest[DENEB_PRINTER_ROOT_CAP];
        const char *category = cases[i].category ? cases[i].category : "command";
        snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"req\":\"Idle\","
                 "\"denebState\":\"idle\",\"denebStopAllowed\":false,"
                 "\"denebErrorKey\":\"%s_fault\",\"denebErrorCategory\":\"%s\","
                 "\"denebErrorDetail\":\"job policy refused G28 on line 3\",%s,\"denebActive\":%s}",
                 category, category, cases[i].fields, cases[i].active ? "true" : "false");
        publish_until(pub, frame, DENEB_MANUAL_NONE);
        assert(backend_zmq_print_start_allowed() == cases[i].allowed);
        assert(!backend_zmq_manual_action_allowed());
        if (cases[i].allowed)
            assert(!backend_zmq_has_active_job());
        deneb_printer_status_response_t response;
        backend_zmq_get_printer_status_response(&response);
        assert(deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest)) > 0);
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && revision > previous);
        previous = revision;
        const char *views[] = {event, rest};
        for (size_t j = 0; j < 2; ++j) {
            assert(strstr(views[j], "\"has_error\":true"));
            assert(strstr(views[j], "\"error_detail\":\"job policy refused G28 on line 3\""));
            assert(strstr(views[j], cases[i].allowed ? "\"print_start_allowed\":true" :
                                                      "\"print_start_allowed\":false"));
        }
    }
    return previous;
}

static uint64_t test_plate_status(void *pub, uint64_t previous)
{
    const char *frames[] = {
        "10001<{\"manualId\":\"9\",\"plateId\":\"9845478210356722955\"}",
        "10001<{\"manualId\":\"9\"}"
    };
    for (unsigned i = 0; i < 2; i++) {
        publish_until(pub, frames[i], DENEB_MANUAL_NONE);
        assert(backend_zmq_print_start_allowed() == (int)i);
        deneb_printer_status_response_t response;
        backend_zmq_get_printer_status_response(&response);
        char rest[DENEB_PRINTER_ROOT_CAP];
        assert(deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest)) > 0);
        size_t len;
        uint64_t revision;
        const char *event = backend_zmq_get_status_event(&len, &revision);
        assert(event && revision > previous);
        const char *flag = i ? "\"plate_waiting\":false" : "\"plate_waiting\":true";
        assert(strstr(event, flag) && strstr(rest, flag));
        assert(!strstr(event, "9845478210356722955") && !strstr(rest, "9845478210356722955"));
        assert(!strstr(event, "plateId") && !strstr(rest, "plateId"));
        previous = revision;
    }
    return previous;
}

/* Live and polled status name the touchscreen's support code and advice, or
 * neither without a fault. The code is absent for a fault that has none. */
static void check_fault_help(const char *er, const char *advice)
{
    char event[STATUS_EVENT_CAP], rest[DENEB_PRINTER_ROOT_CAP], value[32];
    deneb_printer_status_response_t response;
    backend_zmq_get_printer_status_response(&response);
    assert(serialize_status_event(event));
    assert(deneb_printer_status_response_format_um_root(&response, rest, sizeof(rest)) > 0);
    const char *views[] = {event + strlen("data: "), rest};
    for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); ++i) {
        assert(!strstr(views[i], "\"error_advice\":") == !advice);
        assert(!strstr(views[i], "\"error_code\":") == !er);
        assert(!advice || (!deneb_json_get_value(views[i], "error_advice", value, sizeof(value)) &&
                           !strcmp(value, advice)));
        assert(!er || (!deneb_json_get_value(views[i], "error_code", value, sizeof(value)) &&
                       !strcmp(value, er)));
    }
}

static void test_fault_help(void *pub)
{
    static const struct {
        const char *key, *category, *detail, *er, *advice;
    } reports[] = {
        {"thermal_fault", "thermal", "Error:EXTRUDER_MAXTEMP_ERROR:0", "ER201", "nozzle"},
        {"serial_fault", "serial", "Error:SERIAL_INPUT_TIMEOUT", "ER207", "serial"},
        {"thermal_fault", "thermal", "Error:EXTRUDER_MAXTEMP_ERROR:1", NULL, "thermal"},
        {"controller_unverified", "firmware", "No matching controller firmware receipt", NULL, "unverified"},
        {"controller_stopped", "firmware", "controller has stopped itself and ignores moves", NULL, "stopped"},
        {"endstop_fault", "motion", "stuck", NULL, "motion"},
        {"serial_fault", "serial", "flow desync", NULL, "serial"},
        {"storage_fault", "storage", "failed to open job file", NULL, "storage"},
        {"command_fault", "command", "Error:BED_MAXTEMP_ERROR", NULL, "command"},
        {"bed_timeout", "heating", "build plate too slow", NULL, "slow_bed"},
        {"nozzle_timeout", "heating", "nozzle too slow", NULL, "slow_nozzle"},
        {"job_unreadable", "storage", "job stream read failed", NULL, "storage"},
        {"marlin_fault", "firmware", "Error:unknown stop", NULL, "firmware"},
        {"new_fault", "new", "", NULL, "other"},
    };
    char frame[384];
    for (size_t i = 0; i < sizeof(reports) / sizeof(reports[0]); ++i) {
        snprintf(frame, sizeof(frame), "10001<{\"manualId\":\"9\",\"manualState\":0,"
                 "\"denebErrorKey\":\"%s\",\"denebErrorCategory\":\"%s\",\"denebErrorDetail\":\"%s\"}",
                 reports[i].key, reports[i].category, reports[i].detail);
        publish_until(pub, frame, DENEB_MANUAL_NONE);
        check_fault_help(reports[i].er, reports[i].advice);
    }
    publish_manual_until(pub, DENEB_MANUAL_NONE);
    check_fault_help(NULL, NULL);
}

/* SSE and polled status must show the same manual ownership the motion gate
 * enforces, from the real status subscription path. */
static void test_cluster_faults(void *pub)
{
    static const struct {
        const char *key, *detail, *code, *er;
    } reports[] = {
        {"thermal_fault", "EXTRUDER_MINTEMP_ERROR:0", "UM2C_EXTRUDER_TEMP_ERROR", "ER201"},
        {"thermal_fault", "HEATER_ERROR:0", "UM2C_HEATER_ERROR", "ER202"},
        {"thermal_fault", "BED_MAXTEMP_ERROR", "UM2C_BED_MAXTEMP_ERROR", "ER203"},
        {"endstop_fault", "Z_ENDSTOP_ERROR", "UM2C_Z_ENDSTOP_ERROR", "ER204"},
        {"endstop_fault", "XY_ENDSTOP_ERROR", "UM2C_XY_ENDSTOP_ERROR", "ER205"},
        {"marlin_fault", "POSITION_ERROR", "UM2C_POSITION_ERROR", "ER206"},
        {"serial_fault", "SERIAL_INPUT_TIMEOUT", "UM2C_SERIAL_INPUT_TIMEOUT", "ER207"},
        {"marlin_fault", "I2C_COMM_ERROR", "UM2C_I2C_COMM_ERROR", "ER208"},
        {"marlin_fault", "PCB INIT: POWERFAIL", "UM2C_PCB_INIT", "ER209"},
        {"marlin_fault", "24V power check failed", "UM2C_POWER_CHECK_FAILED", "ER210"},
        {"marlin_fault", "I2C_BED_COMM_ERROR", "UM2C_I2C_BED_COMM_ERROR", "ER211"},
    };
    const char *pattern = "10001<{\"manualId\":\"9\",\"manualState\":0,"
                          "\"denebErrorKey\":\"%s\",\"denebErrorDetail\":\"Error: %s: private\"}";
    char frame[256], previous[37] = "";
    for (size_t i = 0; i < sizeof(reports) / sizeof(reports[0]); ++i) {
        snprintf(frame, sizeof(frame), pattern, reports[i].key, reports[i].detail);
        publish_until(pub, frame, DENEB_MANUAL_NONE);
        const backend_cluster_fault_t *fault = backend_zmq_get_cluster_fault();
        assert(fault && !strcmp(fault->code, reports[i].code));
        assert(!strncmp(fault->message, reports[i].er, 5) && !strstr(fault->message, "private"));
        assert(deneb_print_is_job_uuid(fault->uuid) && strcmp(fault->uuid, previous));
        assert(*fault->timestamp && !fault->timestamp[strspn(fault->timestamp, "0123456789")]);
        memcpy(previous, fault->uuid, sizeof(previous));
        publish_until(pub, frame, DENEB_MANUAL_NONE);
        assert(!strcmp(backend_zmq_get_cluster_fault()->uuid, previous));
    }
    /* No intervening cluster GET is needed to observe a recovery. */
    publish_manual_until(pub, DENEB_MANUAL_NONE);
    assert(!backend_zmq_get_cluster_fault());
    publish_until(pub, frame, DENEB_MANUAL_NONE);
    assert(strcmp(backend_zmq_get_cluster_fault()->uuid, previous));
    state.last_update_ms -= DENEB_STATUS_STALE_MS;
    backend_zmq_poll();
    assert(!backend_zmq_get_cluster_fault());
    snprintf(frame, sizeof(frame), pattern, "command_fault", "BED_MAXTEMP_ERROR");
    publish_until(pub, frame, DENEB_MANUAL_NONE);
    assert(!backend_zmq_get_cluster_fault());
    snprintf(frame, sizeof(frame), pattern, "thermal_fault", "BED_MAXTEMP_ERROR_EXTRA");
    publish_until(pub, frame, DENEB_MANUAL_NONE);
    assert(!backend_zmq_get_cluster_fault());
}

static void test_status_projects_manual_ownership(void)
{
    backend_route = deneb_print_backend_route_detect();
    void *pub = zmq_socket(zmq_ctx, ZMQ_PUB);
    assert(pub && zmq_bind(pub, "inproc://deneb-status-regression") == 0);
    status_sock = zmq_socket(zmq_ctx, ZMQ_SUB);
    assert(status_sock);
    configure_status_socket(status_sock);
    assert(zmq_connect(status_sock, "inproc://deneb-status-regression") == 0);
    assert(zmq_setsockopt(status_sock, ZMQ_SUBSCRIBE, STATUS_TOPIC, strlen(STATUS_TOPIC)) == 0);
    const deneb_manual_state_t states[] = {
        DENEB_MANUAL_RUNNING, DENEB_MANUAL_CANCELLING, DENEB_MANUAL_COMPLETE};
    uint64_t revision = 0;
    assert(!status_event);
    test_cluster_faults(pub);
    test_fault_help(pub);
    publish_manual_until(pub, states[0]);
    assert(!status_event); /* Receiving status without an SSE consumer is lazy. */
    revision = test_job_material(pub, revision);
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); ++i) {
        publish_manual_until(pub, states[i]);
        int allowed = states[i] == DENEB_MANUAL_COMPLETE;
        assert(backend_zmq_manual_action_allowed() == allowed);
        deneb_printer_status_response_t response;
        backend_zmq_get_printer_status_response(&response);
        assert(response.manual_action_allowed == allowed);
        size_t len;
        uint64_t current_revision;
        const char *event = backend_zmq_get_status_event(&len, &current_revision);
        assert(event && len == strlen(event) && current_revision > revision);
        assert(strstr(event, allowed ? "\"manual_action_allowed\":true" :
                                       "\"manual_action_allowed\":false"));
        revision = current_revision;
        publish_manual_until(pub, states[i]);
        assert(backend_zmq_get_status_event(&len, &current_revision) == event);
        assert(current_revision == revision);
    }
    revision = test_policy_retry(pub, revision);
    revision = test_plate_status(pub, revision);
    revision = test_frame_light(pub, revision);
    revision = test_missing_readings(pub, revision);
    revision = test_job_warning(pub, revision);
    revision = test_long_status_event(pub, revision);
    revision = test_file_refusal(pub, revision);
    test_worst_case_status_event();
    revision = test_resume_notice(pub, revision);
    revision = test_pause_notice(pub, revision);
    test_cluster_job_states(pub);
    revision = test_job_run(pub, revision);
    revision = test_controller_identity(pub, revision);
    test_plate_removal(pub);
    test_jobs_after_error(pub);
    test_stopped_job_name(pub);
    zmq_close(status_sock);
    status_sock = NULL;
    zmq_close(pub);
    state.last_update_ms -= DENEB_STATUS_STALE_MS;
    backend_zmq_poll();
    size_t len;
    uint64_t expired_revision;
    const char *event = backend_zmq_get_status_event(&len, &expired_revision);
    assert(event && strstr(event, "\"connected\":false") && expired_revision > revision);
    assert(unlink("fixture-history.json") == 0 || errno == ENOENT);
}
#endif

#ifndef TEST_WEB_BACKEND
static const struct {
    const char *reply;
    int expected;
} tracked[] = {
    {"{\"status\":\"ok\",\"operation\":\"18446744073709551615\"}", 0},
    {"{\"status\":\"error\"}", -1},
    {"{\"status\":\"ok\"}", DENEB_COMMAND_UNCONFIRMED},
    {"{\"status\":\"ok\",\"operation\":\"0\"}", DENEB_COMMAND_UNCONFIRMED},
    {"{\"operation\":\"3\",\"operation\":\"4\",\"status\":\"ok\"}", DENEB_COMMAND_UNCONFIRMED},
    {"{\"operation\":\"18446744073709551616\",\"status\":\"ok\"}", DENEB_COMMAND_UNCONFIRMED},
    {"{\"operation\":\"3\",\"status\":\"ok\"", DENEB_COMMAND_UNCONFIRMED}
};
#endif

static void *serve(void *socket)
{
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char request[512];
        int size = zmq_recv(socket, request, sizeof(request), 0);
        assert(size > 0);
#ifdef TEST_WEB_BACKEND
        if (cases[i].expected == DENEB_COMMAND_STALE) {
            const char frame[] = "ABORT<{\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"}";
            assert(size == (int)sizeof(frame) - 1 && !memcmp(request, frame, size));
        }
#endif
        assert(zmq_send(socket, cases[i].reply, strlen(cases[i].reply), 0) >= 0);
    }
#ifdef TEST_WEB_BACKEND
    const char *replies[] = {"{\"status\":\"ok\"}", "{\"status\":\"stale\"}",
        "{\"status\":\"ok\",\"nothingStopped\":\"yes\"}", "{\"status\":\"ok\"}"};
    for (size_t i = 0; i < 4; ++i) {
        char request[128];
        const char frame[] = "ABORT<{\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"}";
        int size = zmq_recv(socket, request, sizeof(request), 0);
        assert(size == (int)sizeof(frame) - 1 && !memcmp(request, frame, size));
        assert(zmq_send(socket, replies[i], strlen(replies[i]), 0) >= 0);
    }
#else
    for (size_t i = 0; i < sizeof(tracked) / sizeof(tracked[0]); ++i) {
        char request[128];
        assert(zmq_recv(socket, request, sizeof(request), 0) > 0);
        assert(zmq_send(socket, tracked[i].reply, strlen(tracked[i].reply), 0) >= 0);
    }
#endif
    zmq_close(socket);
    return NULL;
}

static int send_pending(const deneb_pending_job_file_t *shown, const char *instruction)
{
#ifdef TEST_WEB_BACKEND
    return backend_zmq_send_pending_instruction(shown->uuid, instruction);
#else
    return backend_send_pending_instruction(shown, instruction);
#endif
}

static void expect_frame(void *peer, const char *expected)
{
    char request[128];
    int n = zmq_recv(peer, request, sizeof(request), 0);
    assert(n == (int)strlen(expected) && !memcmp(request, expected, n));
}

static void *serve_cancel(void *peer)
{
    const char *replies[] = {
        "{\"status\":\"stale\",\"message\":\"Printer is busy\"}",
        "{\"status\":\"ok\",\"message\":\"idle\"}"
    };
    for (size_t i = 0; i < 2; ++i) {
        expect_frame(peer, "CHECK_IDLE<{}");
        assert(deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH) < 0);
        assert(zmq_send(peer, replies[i], strlen(replies[i]), 0) >= 0);
    }
#ifndef TEST_WEB_BACKEND
    /* Explicit Stop on the touchscreen names the print that it shows. */
    static const char *const stops[] = {
        "ABORT<{\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"}",
        "ABORT<{\"uuid\":\"" DENEB_PRINT_DEFAULT_JOB_UUID "\"}", "ABORT<{}", "ABORT<{}",
        "ABORT<{}", "ABORT<{}"};
    for (size_t i = 0; i < sizeof(stops) / sizeof(stops[0]); ++i) {
        const char *reply = i == 4 ? "{\"status\":\"ok\",\"nothingStopped\":\"yes\"}" :
                                     "{\"status\":\"ok\"}";
        expect_frame(peer, stops[i]);
        assert(zmq_send(peer, reply, strlen(reply), 0) >= 0);
    }
#endif
    return NULL;
}

#ifdef TEST_WEB_BACKEND
static const struct {
    const char *request, *frame, *reply, *body;
    int status;
} moves[] = {
    {"{\"axis\":\"X\",\"distance\":50}", "GCODE<[\"G91\",\"G1 X50 F3000\",\"G90\"]",
     "{\"status\":\"ok\"}", "{\"message\":\"OK\",\"homes_first\":false,\"shortened\":false}", 200},
    {"{\"z\":10}", "GCODE<[\"G90\",\"G1 Z10 F9000\"]", "{\"status\":\"ok\",\"homesFirst\":\"yes\"}",
     "{\"message\":\"OK\",\"homes_first\":true,\"shortened\":false}", 200},
    {"{\"action\":\"bed_down\"}", "MACRO<{\"macro\":\"move_buildplate_down.gcode\"}",
     "{\"status\":\"ok\",\"homesFirst\":\"yes\",\"shortened\":\"yes\"}",
     "{\"message\":\"OK\",\"homes_first\":true,\"shortened\":true}", 200},
    {"{\"action\":\"home\"}", "MACRO<{\"macro\":\"home_and_center_head.gcode\"}",
     "{\"status\":\"error\"}", "{\"message\":\"Failed to send motion command\"}", 503}
};

static void *serve_moves(void *peer)
{
    for (size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); ++i) {
        expect_frame(peer, moves[i].frame);
        assert(zmq_send(peer, moves[i].reply, strlen(moves[i].reply), 0) >= 0);
    }
    return NULL;
}

/* The API tells what the print service made of a move. */
static void test_move_replies(void)
{
    pthread_t thread;
    int timeout = 2000;
    memset(&state, 0, sizeof(state));
    state.connected = true;
    backend_route.command_url = "inproc://deneb-moves";
    void *peer = zmq_socket(zmq_ctx, ZMQ_REP);
    assert(peer && zmq_bind(peer, backend_route.command_url) == 0);
    assert(!zmq_setsockopt(peer, ZMQ_RCVTIMEO, &timeout, sizeof(timeout)));
    assert(create_rpc_socket() == 0);
    assert(!pthread_create(&thread, NULL, serve_moves, peer));
    for (size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); ++i) {
        http_request_t request = {0};
        http_response_t response = {.status_code = 200};
        request.body_len = snprintf(request.body, sizeof(request.body), "%s", moves[i].request);
        (strstr(request.body, "action") ? api_printer_position_post :
                                          api_printer_position_put)(&request, &response);
        assert(response.status_code == moves[i].status && !strcmp(response.body, moves[i].body));
        free(response.body);
    }
    assert(!pthread_join(thread, NULL));
    assert(rpc_sock && zmq_close(rpc_sock) == 0);
    rpc_sock = NULL;
    assert(zmq_close(peer) == 0);
}
#endif

static void queue_job(void)
{
    FILE *job = fopen(DENEB_PENDING_JOB_PATH, "wx");
    assert(job);
    fputs("[{\"deneb_tracker\":123,\"status\":\"wait_user_action\","
          "\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\","
          "\"path\":\"spool/sample.gcode\",\"configuration_changes_required\":["
          "{\"type_of_change\":\"material_change\",\"origin_name\":\"PLA\","
          "\"target_name\":\"PETG\"}]}]", job);
    assert(fclose(job) == 0);
}

static void test_pending_recovery(void)
{
    queue_job();
    memset(&state, 0, sizeof(state));
    state.connected = true;
#ifndef TEST_WEB_BACKEND
    assert(backend_print_start_allowed());
    state.plate_id = 17;
    assert(!backend_print_start_allowed());
    state.plate_id = 0;
    assert(backend_print_start_allowed());
#endif
    backend_route.command_url = "inproc://deneb-lost-continue";
    void *peer = zmq_socket(zmq_ctx, ZMQ_REP);
    assert(peer && zmq_bind(peer, backend_route.command_url) == 0);
    int timeout = 2000;
    assert(!zmq_setsockopt(peer, ZMQ_RCVTIMEO, &timeout, sizeof(timeout)));
#ifdef TEST_WEB_BACKEND
    assert(create_rpc_socket() == 0);
#endif
    deneb_pending_job_file_t shown;
    assert(deneb_pending_job_file_load_conflict_default(&shown) == 0);
    for (int attempt = 0; attempt < 2; ++attempt) {
        int rc = send_pending(&shown, DENEB_PRINT_REQ_PREPARE);
        assert(rc == DENEB_COMMAND_UNCONFIRMED);
        char request[1024];
        int len = zmq_recv(peer, request, sizeof(request), ZMQ_DONTWAIT);
        if (attempt == 0) {
            assert(len > 4 && (size_t)len < sizeof(request) && memcmp(request, "JOB<", 4) == 0);
            request[len] = '\0';
            const char *start = strstr(request, "\"deneb_start\":\"0000007b");
            assert(start);
            start += strlen("\"deneb_start\":\"0000007b");
            assert(strspn(start, "0123456789abcdef") == 32 && start[32] == '"');
            assert(strncmp(start, "0000000000000000", 16));
            /* Reply only after the client timed out. REP can now receive again. */
            const char ok[] = "{\"status\":\"ok\"}";
            assert(zmq_send(peer, ok, sizeof(ok) - 1, 0) == sizeof(ok) - 1);
        } else {
            assert(len == -1 && errno == EAGAIN);
        }
    }
#ifndef TEST_WEB_BACKEND
    assert(rpc_socket == NULL);
#endif
    assert(deneb_pending_job_file_load_conflict_default(&shown) == 0);
    deneb_pending_job_file_t old = shown;
#ifdef TEST_WEB_BACKEND
    old.uuid[0] = '2';
#else
    old.tracker++;
#endif
    assert(send_pending(&old, DENEB_COMMAND_VERB_ABORT) == DENEB_COMMAND_STALE);
    char extra;
    assert(zmq_recv(peer, &extra, 1, ZMQ_DONTWAIT) < 0 && errno == EAGAIN);

    /* The reply arrives after the idle check times out. A retry must
     * obtain a fresh answer and leave the uncertain JOB claim intact. */
    assert(send_pending(&shown, DENEB_COMMAND_VERB_ABORT) == -1);
    expect_frame(peer, "CHECK_IDLE<{}");
    const char idle[] = "{\"status\":\"ok\",\"message\":\"idle\"}";
    assert(zmq_send(peer, idle, sizeof(idle) - 1, 0) >= 0);
    assert(send_pending(&shown, DENEB_PRINT_REQ_PREPARE) == DENEB_COMMAND_UNCONFIRMED);
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, serve_cancel, peer));
    assert(send_pending(&shown, DENEB_COMMAND_VERB_ABORT) == DENEB_COMMAND_STALE);
    assert(send_pending(&shown, DENEB_PRINT_REQ_PREPARE) == DENEB_COMMAND_UNCONFIRMED);
    assert(send_pending(&shown, DENEB_COMMAND_VERB_ABORT) == 0);
    assert(access(DENEB_PENDING_JOB_PATH, F_OK) < 0 && errno == ENOENT);
#ifndef TEST_WEB_BACKEND
    /* An upload, a USB job, a fault during that job, then manual heating. */
    for (int i = 0; i < 4; ++i) {
        state.is_printing = i < 3;
        state.has_error = i == 2;
        strcpy(state.uuid, i ? DENEB_PRINT_DEFAULT_JOB_UUID : "11111111-2222-4333-8aaa-bbbbbbbbbbbb");
        deneb_print_stop_guard_init(&stop_guard, STOP_INFLIGHT_MS);
        assert(backend_stop_print() == 0);
    }
    /* A print service that has just started has nothing to stop. The job that
     * waits stays, and the next Stop asks again at once and removes it. */
    state.has_native_active = true;
    queue_job();
    deneb_print_stop_guard_init(&stop_guard, STOP_INFLIGHT_MS);
    assert(backend_stop_print() == DENEB_COMMAND_NOTHING_STOPPED);
    assert(!backend_is_stop_print_inflight() && !access(DENEB_PENDING_JOB_PATH, F_OK));
    assert(backend_stop_print() == 0 && backend_is_stop_print_inflight());
    assert(access(DENEB_PENDING_JOB_PATH, F_OK) < 0 && errno == ENOENT);
#endif
    assert(!pthread_join(thread, NULL));
#ifdef TEST_WEB_BACKEND
    assert(rpc_sock && zmq_close(rpc_sock) == 0);
    rpc_sock = NULL;
#else
    close_rpc_socket();
#endif
    assert(zmq_close(peer) == 0);
    assert(unlink(DENEB_PENDING_JOB_PATH ".lock") == 0);
}

int main(void)
{
#ifdef TEST_WEB_BACKEND
    assert(backend_zmq_init() == 0);
    /* Keep both peers silent. An unbound inproc connection can race
     * context teardown in libzmq. */
    void *publisher = zmq_socket(zmq_ctx, ZMQ_PUB);
    void *responder = zmq_socket(zmq_ctx, ZMQ_REP);
    assert(publisher && zmq_bind(publisher, backend_route.status_url) == 0);
    assert(responder && zmq_bind(responder, backend_route.command_url) == 0);
    deneb_printer_status_response_t startup;
    backend_zmq_get_printer_status_response(&startup);
    assert(!startup.connected && !startup.manual_action_allowed && !strcmp(startup.status_label, "offline"));
    size_t len;
    uint64_t revision;
    const char *event = backend_zmq_get_status_event(&len, &revision);
    assert(event && strstr(event, "\"connected\":false") && strstr(event, "\"status\":\"offline\""));
    assert(zmq_close(publisher) == 0);
    assert(zmq_close(responder) == 0);
    backend_zmq_deinit();
#endif
    char dir[] = "/tmp/deneb-rpc-XXXXXX";
    assert(mkdtemp(dir) && chdir(dir) == 0);
    zmq_ctx = zmq_ctx_new();
    assert(zmq_ctx);
    backend_route.command_url = "inproc://deneb-rpc-regression";
    void *server = zmq_socket(zmq_ctx, ZMQ_REP);
    int timeout = 2000;
    zmq_setsockopt(server, ZMQ_RCVTIMEO, &timeout, sizeof(timeout));
    assert(zmq_bind(server, backend_route.command_url) == 0);
    pthread_t thread;
    assert(pthread_create(&thread, NULL, serve, server) == 0);
#ifdef TEST_WEB_BACKEND
    reset_rpc_socket();
    assert(rpc_sock);
#endif
#ifndef TEST_WEB_BACKEND
    void *first_rpc_socket = NULL;
    uint64_t local_request = backend_new_manual_request();
    assert(local_request & DENEB_MANUAL_REQUEST_BIT);
#endif
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
#ifdef TEST_WEB_BACKEND
        int rc = cases[i].expected == DENEB_COMMAND_STALE ?
            backend_zmq_stop_print("11111111-2222-4333-8aaa-bbbbbbbbbbbb") :
            backend_zmq_send_frame("GCODE<[\"M105\"]", strlen("GCODE<[\"M105\"]"));
#else
        int rc = send_rpc("GCODE<[\"M105\"]", strlen("GCODE<[\"M105\"]"), NULL);
        if (i == 0)
            first_rpc_socket = rpc_socket;
        assert(rpc_socket != NULL && rpc_socket == first_rpc_socket);
#endif
        assert(rc == cases[i].expected);
    }
#ifndef TEST_WEB_BACKEND
    const char *off[] = {"M104 S0", "M140 S0", "M106 S0"};
    for (size_t i = 0; i < sizeof(tracked) / sizeof(tracked[0]); ++i) {
        uint64_t operation = 123;
        int result = backend_send_tracked_gcodes(off, 3, &operation);
        assert(result == tracked[i].expected);
        assert(operation == (result ? 0 : UINT64_MAX));
    }
    /* An unrelated reply ID cannot advance the local request clock. */
    assert(backend_new_manual_request() > local_request);
#else
    /* Keep reporting an active print throughout the cooldown. The immediate
     * repeat must not consume the second reply, but the later Stop must. */
    deneb_print_stop_guard_init(&stop_guard, STOP_INFLIGHT_MS);
    state.is_printing = true;
    snprintf(state.uuid, sizeof(state.uuid), "11111111-2222-4333-8aaa-bbbbbbbbbbbb");
    assert(deneb_status_state_has_print_context(&state));
    assert(backend_zmq_stop_print(state.uuid) == 0);
    assert(backend_zmq_stop_print(NULL) == 0);
    stop_guard.last_stop_ms -= STOP_INFLIGHT_MS;
    assert(backend_zmq_stop_print(state.uuid) == DENEB_COMMAND_STALE);
    assert(!stop_guard.in_flight);
    /* If nothing was stopped, the next Stop asks the service again. */
    assert(backend_zmq_stop_print(state.uuid) == DENEB_COMMAND_NOTHING_STOPPED);
    assert(backend_zmq_stop_print(state.uuid) == 0);
    memset(&state, 0, sizeof(state));
    zmq_close(rpc_sock);
    rpc_sock = NULL;
#endif
    assert(pthread_join(thread, NULL) == 0);
#ifdef TEST_WEB_BACKEND
    test_status_projects_manual_ownership();
    test_status_continues_after_batch();
#endif
    /* The peer receives the request but never confirms its outcome. */
    backend_route.command_url = "inproc://deneb-rpc-silent";
    server = zmq_socket(zmq_ctx, ZMQ_REP);
    assert(server && zmq_bind(server, backend_route.command_url) == 0);
    struct timespec start, end;
    assert(clock_gettime(CLOCK_MONOTONIC, &start) == 0);
#ifdef TEST_WEB_BACKEND
    assert(create_rpc_socket() == 0);
    assert(backend_zmq_send_macro("home") == DENEB_COMMAND_UNCONFIRMED);
    assert(rpc_sock && zmq_close(rpc_sock) == 0);
    rpc_sock = NULL;
#else
    assert(backend_send_macro("home") == DENEB_COMMAND_UNCONFIRMED);
    assert(rpc_socket == NULL);
    assert(slow_commands == 1);
#endif
    assert(clock_gettime(CLOCK_MONOTONIC, &end) == 0);
    long elapsed_ms = (end.tv_sec - start.tv_sec) * 1000 +
                      (end.tv_nsec - start.tv_nsec) / 1000000;
    assert(elapsed_ms < 3000);
    char request[512];
    assert(zmq_recv(server, request, sizeof(request), ZMQ_DONTWAIT) > 0);
    zmq_close(server);
#ifdef TEST_WEB_BACKEND
    test_move_replies();
#endif
    test_pending_recovery();
    zmq_ctx_term(zmq_ctx);
#ifndef TEST_WEB_BACKEND
    assert(slow_commands == 1); /* A second timeout inside the minute stays quiet. */
#endif
    assert(chdir("/") == 0 && rmdir(dir) == 0);
    return 0;
}
