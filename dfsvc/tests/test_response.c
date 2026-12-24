/* SPDX-License-Identifier: MPL-2.0 */
#include <mbedtls/ssl.h>
#include <psa/crypto.h>
#include <unistd.h>

static int fixture_ssl_write(mbedtls_ssl_context *ssl, const unsigned char *buf, size_t len);
static psa_status_t fixture_generate_random(uint8_t *out, size_t len);

#define mbedtls_ssl_write fixture_ssl_write
#define psa_generate_random fixture_generate_random
#define API_SOCKET_PATH "api.sock"
#define main deneb_connector_main
#include "../src/main.c"
#undef main
#undef psa_generate_random
#undef mbedtls_ssl_write
#include <assert.h>
#include "digital_factory_transfer.h"

#ifdef DENEB_IMAGE_STORAGE
#include "sd_card.h"
#include <fcntl.h>
static bool approved = true;
int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    if (!approved)
        return -1;
    lease->volume = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    return lease->volume < 0 ? -1 : 0;
}
bool deneb_sd_lease_current(const deneb_sd_lease_t *lease)
{
    return approved && lease->volume >= 0;
}
void deneb_sd_release(deneb_sd_lease_t *lease)
{
    assert(!close(lease->volume));
    lease->volume = -1;
}
#endif

#define PRINTERS "/cluster-api/v1/printers"
#define JOBS "/cluster-api/v1/print_jobs"
#define STATUS "/api/v1/printer/status"
#define JOB_UUID "11111111-2222-4333-8aaa-bbbbbbbbbbbb"
#define ACTION "/cluster-api/v1/print_jobs/" JOB_UUID "/action"

typedef struct {
    const char *method;
    const char *path;
    int status;
    const char *body;
    int length_delta;
    bool close_delimited;
} local_reply_t;

static pid_t serve_replies(const local_reply_t *replies, size_t count)
{
    int server = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = API_SOCKET_PATH};
    assert(server >= 0 && bind(server, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    assert(listen(server, 1) == 0);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid != 0) {
        close(server);
        return pid;
    }
    alarm(6);
    for (size_t i = 0; i < count; i++) {
        const local_reply_t *reply = &replies[i];
        int fd = accept(server, NULL, NULL);
        assert(fd >= 0);
        char request[1024] = "";
        size_t used = 0;
        while (!strstr(request, "\r\n\r\n")) {
            ssize_t n = read(fd, request + used, sizeof(request) - 1 - used);
            assert(n > 0);
            used += (size_t)n;
            request[used] = '\0';
        }
        char start[128];
        snprintf(start, sizeof(start), "%s %s HTTP/1.1\r\n", reply->method, reply->path);
        assert(strncmp(request, start, strlen(start)) == 0);
        if (!strcmp(reply->method, "POST")) {
#ifdef DENEB_IMAGE_STORAGE
            assert(deneb_df_transfer_read() == DENEB_DF_TRANSFER_RECEIVING);
#endif
            const char *length = strstr(request, "Content-Length: ");
            assert(length);
            size_t end = (strstr(request, "\r\n\r\n") + 4 - request) +
                         strtoul(length + strlen("Content-Length: "), NULL, 10);
            assert(end < sizeof(request));
            while (used < end) {
                ssize_t n = read(fd, request + used, end - used);
                assert(n > 0);
                used += (size_t)n;
            }
            assert(strstr(request, ";TIME:1"));
        }
        if (strcmp(reply->method, "PUT") == 0) {
            char *body = strstr(request, "\r\n\r\n") + 4;
            size_t got = strlen(body);
            assert(got <= 6);
            while (got < 6) {
                ssize_t n = read(fd, body + got, 6 - got);
                assert(n > 0);
                got += (size_t)n;
            }
            assert(memcmp(body, "resume", 6) == 0);
        }

        char header[1024];
        int n = snprintf(header, sizeof(header), "HTTP/1.1 %d Fixture\r\n"
                         "Connection: close\r\nContent-Type: application/json\r\n",
                         reply->status);
        size_t body_size = strlen(reply->body);
        if (!reply->close_delimited)
            n += snprintf(header + n, sizeof(header) - (size_t)n, "cOnTeNt-LeNgTh: %zu\r\n",
                          body_size + (size_t)reply->length_delta);
        assert(n > 0 && (size_t)n < sizeof(header));
        assert(socket_write_all(fd, header, (size_t)n) == 0);
        usleep(1000);
        assert(socket_write_all(fd, "\r\n", 2) == 0);
        /* A declared oversize can be rejected before the peer sends its body. */
        (void)socket_write_all(fd, reply->body, body_size);
        close(fd);
    }
    close(server);
    _exit(0);
}

static void finish_replies(pid_t pid)
{
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    assert(unlink(API_SOCKET_PATH) == 0);
}

static void test_local_http(void)
{
    const local_reply_t replies[] = {
        {"GET", STATUS, 200, "\"idle\"", 0, false},
        {"PUT", ACTION, 409, "conflict", 0, false},
        {"GET", STATUS, 204, "", 0, false},
        {"GET", STATUS, 200, "1234567", 0, true},
        {"GET", STATUS, 200, "12345678", 0, true},
        {"GET", STATUS, 200, "idle", 8, false}
    };
    pid_t pid = serve_replies(replies, sizeof(replies) / sizeof(replies[0]));
    char out[64];
    assert(local_api_request("GET", STATUS, NULL, out, sizeof(out)) == 200);
    assert(strcmp(out, "\"idle\"") == 0);
    assert(local_api_request("PUT", ACTION, "resume", out, sizeof(out)) == 409);
    assert(strcmp(out, "conflict") == 0);
    assert(local_api_request("GET", STATUS, NULL, out, 1) == 204 && !out[0]);
    assert(local_api_request("GET", STATUS, NULL, out, 8) == 200);
    assert(strcmp(out, "1234567") == 0);
    assert(local_api_request("GET", STATUS, NULL, out, 8) == -1 && !out[0]);
    assert(local_api_request("GET", STATUS, NULL, out, sizeof(out)) == -1 && !out[0]);
    finish_replies(pid);
}

static void test_coalesced_reply(bool close_writer)
{
    int pair[2];
    const char response[] = "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\n\"idle\"";
    char headers[128];
    char out[64];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    assert(fcntl(pair[1], F_SETFL, O_NONBLOCK) == 0);
    assert(socket_write_all(pair[0], response, sizeof(response) - 1) == 0);
    /* With the writer open, the EOF check must see EAGAIN. */
    if (close_writer)
        assert(shutdown(pair[0], SHUT_WR) == 0);
    int status = local_api_read_response(pair[1], headers, sizeof(headers), out, sizeof(out));
    assert(status == (close_writer ? 200 : -1));
    if (close_writer)
        assert(strcmp(out, "\"idle\"") == 0);
    close(pair[0]);
    close(pair[1]);
}

static void make_array(char *out, size_t length, char fill)
{
    out[0] = '[';
    out[1] = '"';
    memset(out + 2, fill, length - 4);
    memcpy(out + length - 2, "\"]", 3);
}

static void test_status_json(void)
{
    const char format[] = "{\"payload\":{\"print_jobs\":%s,\"printers\":%s,"
                          "\"recently_completed\":[]},\"type\":\"status_response\"}";
    const local_reply_t shape[] = {
        {"GET", PRINTERS, 200, " \t[1]", 0, false},
        {"GET", JOBS, 200, "null", 0, false},
    };
    char out[8192], expected[8192], printers[4097], jobs[8192];
    pid_t pid = serve_replies(shape, sizeof(shape) / sizeof(shape[0]));
    assert(build_status_response(out, sizeof(out)));
    assert(snprintf(expected, sizeof(expected), format, "[]", "[1]") > 0);
    assert(strcmp(out, expected) == 0);
    finish_replies(pid);

    size_t exact_jobs = sizeof(out) - 1 - 4095 -
                        (size_t)snprintf(expected, sizeof(expected), format, "", "");
    make_array(printers, 4095, 'p');
    make_array(jobs, exact_jobs, 'j');
    const local_reply_t large[] = {
        {"GET", PRINTERS, 200, printers, 0, false},
        {"GET", JOBS, 200, jobs, 0, false},
        {"GET", STATUS, 200, "paused", 0, false},
    };
    pid = serve_replies(large, 2);
    assert(build_status_response(out, sizeof(out)));
    assert(snprintf(expected, sizeof(expected), format, jobs, printers) == sizeof(out) - 1);
    assert(strcmp(out, expected) == 0);
    finish_replies(pid);

    make_array(jobs, exact_jobs + 1, 'j');
    pid = serve_replies(large, 3);
    assert(build_status_response(out, sizeof(out)));
    assert(strstr(out, "\"status\":\"printing\""));
    assert(strstr(out, "\"print_jobs\":[]"));
    finish_replies(pid);

    make_array(printers, 4096, 'p');
    const local_reply_t oversized_printers[] = {
        {"GET", PRINTERS, 200, printers, 0, false},
        {"GET", STATUS, 503, "unavailable", 0, false},
    };
    pid = serve_replies(oversized_printers, 2);
    assert(build_status_response(out, sizeof(out)));
    assert(strstr(out, "\"status\":\"unreachable\""));
    finish_replies(pid);
}

static void test_plate_removal(void)
{
    const local_reply_t replies[] = {
        {"GET", PRINTERS, 200, "[{\"status\":\"printing\"}]", 0, false},
        {"GET", JOBS, 200, "[{\"status\":\"wait_cleanup\",\"uuid\":\"" JOB_UUID "\"}]", 0, false},
        {"GET", PRINTERS, 503, "", 0, false},
        {"GET", STATUS, 200, "\"printing\"", 0, false},
        {"GET", STATUS, 200, "\"printing\"", 0, false},
        {"GET", STATUS, 200, "\"idle\" junk", 0, false},
        {"GET", STATUS, 200, "\"idle\"\r\n", 0, false},
        {"GET", STATUS, 200, "idle", 0, false},
    };
    pid_t pid = serve_replies(replies, sizeof(replies) / sizeof(replies[0]));
    char out[4096];
    assert(build_status_response(out, sizeof(out)));
    assert(strstr(out, replies[0].body) && strstr(out, replies[1].body));
    assert(build_status_response(out, sizeof(out)));
    assert(strstr(out, "\"status\":\"printing\"") && strstr(out, "\"print_jobs\":[]"));
    assert(!df_printer_is_idle());
    assert(!df_printer_is_idle());
    assert(df_printer_is_idle());
    assert(df_printer_is_idle());
    finish_replies(pid);
}

static void test_profile_fallback(void)
{
    /* No API socket. Conflicting namespaces make any wrong reader visible. */
    const char path[] = "profiles/11111111-2222-4333-8aaa-bbbbbbbbbbbb.json";
    assert(!mkdir("profiles", 0700));
    FILE *profile = fopen(path, "w");
    assert(profile);
    fputs("{\"guid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\",\"version\":7,"
          "\"brand\":\"Fixture\",\"type\":\"PETG\",\"color\":\"Amber\"}", profile);
    assert(!fclose(profile));
    FILE *uci = fopen("uci", "w");
    assert(uci);
    fputs("#!/bin/sh\ncase \"$3\" in\n"
          "deneb.system.material_guid) echo 11111111-2222-4333-8aaa-bbbbbbbbbbbb;;\n"
          "deneb.system.nozzle_size) echo 0.6;;\n"
          "ultimaker.option.material_guid) echo 60636bb4-518f-42e7-8237-fe77b194ebe0;;\n"
          "ultimaker.option.nozzle_size) echo 0.25;;\n"
          "*) exit 1;;\nesac\n", uci);
    assert(!fclose(uci) && !chmod("uci", 0700));
    assert(!setenv("PATH", ".", 1));
    char out[4096];
    assert(build_status_response(out, sizeof(out)));
#ifdef DENEB_IMAGE_STORAGE
    assert(strstr(out, "\"guid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\""));
    assert(strstr(out, "\"material\":\"PETG\"") && strstr(out, "\"brand\":\"Fixture\""));
    assert(strstr(out, "\"color\":\"Amber\"") && strstr(out, "\"print_core_id\":\"0.6 mm\""));
    approved = false;
    assert(build_status_response(out, sizeof(out)));
    assert(!strstr(out, "Fixture") && !strstr(out, "Amber"));
    approved = true;
#else
    assert(strstr(out, "\"guid\":\"60636bb4-518f-42e7-8237-fe77b194ebe0\""));
    assert(strstr(out, "\"material\":\"ABS\"") && strstr(out, "\"print_core_id\":\"0.25 mm\""));
#endif
    assert(!setenv("PATH", "/nonexistent", 1));
    assert(!unlink("uci") && !unlink(path) && !rmdir("profiles"));
}

static uint8_t captured[65535 + 8];
static size_t capture_size, largest_write, fail_after;
static unsigned masks;

static int fixture_ssl_write(mbedtls_ssl_context *ssl, const unsigned char *buf, size_t len)
{
    (void)ssl;
    if (len > largest_write)
        largest_write = len;
    if (capture_size == fail_after)
        return MBEDTLS_ERR_NET_SEND_FAILED;
    size_t count = len < 13 ? len : 13;
    if (count > fail_after - capture_size)
        count = fail_after - capture_size;
    assert(count <= sizeof(captured) - capture_size);
    memcpy(captured + capture_size, buf, count);
    capture_size += count;
    return (int)count;
}

static psa_status_t fixture_generate_random(uint8_t *out, size_t len)
{
    assert(len == 4);
    ++masks;
    for (size_t i = 0; i < len; i++)
        out[i] = (uint8_t)(17 * masks + 41 * i);
    return PSA_SUCCESS;
}

#ifdef DENEB_IMAGE_STORAGE
static void test_transfer_lifetime(void)
{
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        report_transfer(DENEB_DF_TRANSFER_RECEIVING);
        assert(deneb_df_transfer_read() == DENEB_DF_TRANSFER_RECEIVING);
        _exit(0); /* No normal shutdown. */
    }
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    assert(deneb_df_transfer_read() == DENEB_DF_TRANSFER_NONE);
    int fd = open(DENEB_DF_TRANSFER_FILE, O_WRONLY | O_CLOEXEC);
    struct stat st;
    assert(fd >= 0 && !fstat(fd, &st) && (st.st_mode & 0777) == 0600 && st.st_size == 8);
    assert(!flock(fd, LOCK_EX | LOCK_NB));
    struct timespec now;
    assert(!clock_gettime(CLOCK_MONOTONIC, &now));
    deneb_df_transfer_record_t stale = {DENEB_DF_TRANSFER_FAILED, (uint32_t)now.tv_sec - 60};
    assert(write(fd, &stale, sizeof(stale)) == sizeof(stale));
    assert(deneb_df_transfer_read() == DENEB_DF_TRANSFER_NONE);
    assert(!close(fd) && !unlink(DENEB_DF_TRANSFER_FILE));
    assert(!mkfifo(DENEB_DF_TRANSFER_FILE, 0600));
    assert(deneb_df_transfer_read() == DENEB_DF_TRANSFER_NONE);
    assert(!unlink(DENEB_DF_TRANSFER_FILE));
}
#endif

static void test_transfer(void)
{
    const local_reply_t replies[] = {
        {"GET", STATUS, 200, "printing", 0, false},
        {"GET", STATUS, 200, "idle", 0, false},
        {"GET", STATUS, 200, "idle", 0, false},
        {"POST", JOBS, 503, "{\"outcome\":\"unknown\"}", 0, false},
        {"GET", STATUS, 200, "idle", 0, false},
        {"POST", JOBS, 201, "{}", 0, false},
        {"GET", STATUS, 200, "idle", 0, false}
    };
    const deneb_df_transfer_t expected[] = {
        DENEB_DF_TRANSFER_NONE, DENEB_DF_TRANSFER_FAILED,
        DENEB_DF_TRANSFER_UNCONFIRMED, DENEB_DF_TRANSFER_NONE
    };
    ws_client_t ws = {0};
    pid_t pid = serve_replies(replies, sizeof(replies) / sizeof(*replies));
    FILE *wget = fopen("wget", "w");
    assert(wget);
    fputs("#!/bin/sh\n>downloaded\ntest -z \"$FAIL_DOWNLOAD\" || exit 1\necho ';TIME:1'\n", wget);
    assert(!fclose(wget) && !chmod("wget", 0700) && !setenv("PATH", ".", 1));
    fail_after = sizeof(captured);
    for (size_t i = 0; i < sizeof(expected) / sizeof(*expected); ++i) {
        assert(!setenv("FAIL_DOWNLOAD", i == 1 ? "1" : "", 1));
        capture_size = 0;
        handle_print_request(&ws, "{\"job_id\":\"fixture\",\"job_name\":\"private.gcode\","
            "\"job_instance_uuid\":\"" JOB_UUID "\",\"download_url\":\"https://fixture.invalid/private\"}");
        char reply[128];
        int n = snprintf(reply, sizeof(reply), "{\"payload\":{\"job_id\":\"fixture\","
                         "\"status\":\"%s\"},\"type\":\"print_response\"}", i == 3 ? "queued" : "failed");
        assert(n > 0 && n < 126 && capture_size == (size_t)n + 6);
        for (int j = 0; j < n; ++j)
            assert((captured[j + 6] ^ captured[2 + j % 4]) == reply[j]);
#ifdef DENEB_IMAGE_STORAGE
        assert(deneb_df_transfer_read() == expected[i]);
#else
        assert(access(DENEB_DF_TRANSFER_FILE, F_OK) < 0 && errno == ENOENT);
#endif
    }
    /* A name that does not fit could have lost its .ufp, so nothing is downloaded. */
    char message[JOB_NAME_SIZE + 512];
    assert(!unlink("downloaded"));
    snprintf(message, sizeof(message), "{\"job_id\":\"fixture\",\"job_name\":\"%0*d.ufp\","
             "\"job_instance_uuid\":\"" JOB_UUID "\",\"download_url\":\"https://fixture.invalid/private\"}",
             JOB_NAME_SIZE - 4, 0);
    handle_print_request(&ws, message);
    assert(access("downloaded", F_OK) < 0 && errno == ENOENT);
    assert(!setenv("PATH", "/nonexistent", 1) && !unlink("wget"));
    finish_replies(pid);
}

static void test_masked_frames(void)
{
    ws_client_t ws = {0};
    static char text[65537];
    const size_t lengths[] = {0, 125, 126, 8191, 65535};
    fail_after = sizeof(captured);
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        size_t length = lengths[i];
        for (size_t j = 0; j < length; j++)
            text[j] = (char)('a' + j % 26);
        text[length] = '\0';
        capture_size = largest_write = 0;
        assert(ws_send_text(&ws, text) == 0);
        size_t mask_offset = length < 126 ? 2 : 4;
        assert(captured[0] == 0x81 && (captured[1] & 0x80));
        assert((captured[1] & 0x7f) == (length < 126 ? length : 126));
        if (length >= 126)
            assert(((size_t)captured[2] << 8 | captured[3]) == length);
        assert(capture_size == length + mask_offset + 4 && largest_write <= 1024);
        assert(masks == i + 1 && captured[mask_offset] == (uint8_t)(17 * masks));
        for (size_t j = 0; j < length; j++)
            assert((captured[mask_offset + 4 + j] ^ captured[mask_offset + j % 4]) ==
                   (uint8_t)text[j]);
    }

    text[65535] = 'x';
    capture_size = 0;
    assert(ws_send_text(&ws, text) == -1 && !capture_size && masks == 5);
    text[8191] = '\0';
    fail_after = 1555;
    assert(ws_send_text(&ws, text) == -1 && capture_size == fail_after && masks == 6);
}

static const char *check_action_status(bool success)
{
    assert(capture_size > 6 && captured[0] == 0x81 && (captured[1] & 0x80));
    size_t len = captured[1] & 0x7f;
    size_t mask = 2;
    if (len == 126) {
        len = (size_t)captured[2] * 256 + captured[3];
        mask = 4;
    }
    static char response[256];
    assert(len < sizeof(response) && capture_size == len + mask + 4);
    for (size_t j = 0; j < len; ++j)
        response[j] = (char)(captured[mask + 4 + j] ^ captured[mask + j % 4]);
    response[len] = 0;
    assert(strstr(response, success ? "\"status\":\"success\"" : "\"status\":\"failed\""));
    return response;
}

static void check_update_rpc(void *peer)
{
    zmq_msg_t message;
    assert(!zmq_msg_init(&message));
    assert(zmq_msg_recv(&message, peer, 0) > 0 && zmq_msg_more(&message));
    char action[32] = "", source[32] = "", target[96] = "";
    assert(!read_key_parts(&message, action, sizeof(action), source, sizeof(source),
                           target, sizeof(target)));
    assert(!strcmp(action, "rpc-request") && !strcmp(source, "connector"));
    assert(strstr(target, "coordinator::digitalfactory::handling@execute|D") == target);
    assert(zmq_msg_recv(&message, peer, 0) > 0 && !zmq_msg_more(&message));
    mp_reader_t payload = {zmq_msg_data(&message), zmq_msg_size(&message), 0};
    assert(!mp_skip_value(&payload) && payload.pos == payload.len);
    assert(!zmq_msg_close(&message));
}

static void test_firmware_action(void)
{
#ifdef DENEB_IMAGE_STORAGE
    const bool stock = false;
#else
    const bool stock = true;
#endif
    char connection[2048];
    build_connection_request(connection, sizeof(connection));
    assert(strstr(connection, "\"rename\"") && strstr(connection, "\"print_job_action\""));
    const local_reply_t replies[] = {
        {"GET", STATUS, 200, "\"idle\"", 0, false},
        {"GET", STATUS, 200, "\"idle\"", 0, false},
        {"GET", STATUS, 200, "\"printing\"", 0, false}
    };
    pid_t pid = serve_replies(replies, 3);
    void *ctx = zmq_ctx_new();
    void *pub = zmq_socket(ctx, ZMQ_PAIR), *peer = zmq_socket(ctx, ZMQ_PAIR);
    assert(pub && peer && !zmq_bind(pub, "inproc://update"));
    assert(!zmq_connect(peer, "inproc://update"));
    ws_client_t ws = {0};
    fail_after = sizeof(captured);
    for (int i = 0; i < 3; ++i) {
        char request[512];
        snprintf(request, sizeof(request), "{\"type\":\"printer_action_request\","
                 "\"payload\":{\"cluster_printer_id\":\"fixture\",\"action_id\":\"" JOB_UUID "\","
                 "\"action\":\"update_firmware\",\"action_details\":{\"type\":\"update_firmware\","
                 "\"value\":{\"schedule_update\":%s}}}}", i ? "true" : "false");
        capture_size = 0;
        handle_printer_action_request(pub, &ws, request);
        bool forwarded = stock && i < 2;
        const char *response = check_action_status(forwarded);
        assert(strstr(response, "\"type\":\"printer_action_response\""));
        assert(strstr(response, "\"action_id\":\"" JOB_UUID "\""));
        assert(strstr(response, "\"cluster_printer_id\":\"fixture\""));
        /* A marker makes an unexpected publication observable without a timeout. */
        assert(zmq_send(pub, "!", 1, 0) == 1);
        if (forwarded)
            check_update_rpc(peer);
        char marker;
        assert(zmq_recv(peer, &marker, 1, 0) == 1 && marker == '!');
        /* The image must reject even with an idle API and a listening peer. */
        if (!stock)
            assert(df_printer_is_idle() == (i < 2));
    }
    assert(!zmq_close(peer) && !zmq_close(pub) && !zmq_ctx_term(ctx));
    finish_replies(pid);
    assert((strstr(connection, "\"update_firmware\"") != NULL) == stock);
}

static void test_action_confirmation(void)
{
    const local_reply_t replies[] = {
        {"PUT", ACTION, 200, "{\"message\":\"OK\"}", 0, false},
        {"PUT", ACTION, 200, "{\"message\":\"Command accepted. Check job status. Do not retry.\"}", 0, false},
        {"PUT", ACTION, 200, "{\"message\":\"Command unconfirmed. Check job status. Do not retry.\"}", 0, false},
        {"PUT", ACTION, 204, "", 0, false},
        {"PUT", ACTION, 409, "{\"message\":\"Confirm print removal on the touchscreen\"}", 0, false}
    };
    ws_client_t ws = {0};
    size_t count = sizeof(replies) / sizeof(replies[0]);
    pid_t pid = serve_replies(replies, count);
    fail_after = sizeof(captured);
    for (size_t i = 0; i < count; ++i) {
        capture_size = 0;
        handle_print_job_action_request(&ws, "{\"cluster_job_id\":\"" JOB_UUID "\",\"action\":\"resume\"}");
        check_action_status(i == 0);
    }
    finish_replies(pid);
}

#define NAME_SUFFIX "1234567890123456789012345678901234567890123456789012345"
#define EXPECTED_NAME "Longest-" NAME_SUFFIX
static char running_name[65] = "Before";
static bool fail_hostname;

int __wrap_gethostname(char *name, size_t len)
{
    return snprintf(name, len, "%s", running_name) < (int)len ? 0 : -1;
}

int __wrap_sethostname(const char *name, size_t len)
{
    assert(len == strlen(name) && len < sizeof(running_name));
    if (fail_hostname)
        return -1;
    memcpy(running_name, name, len + 1);
    return 0;
}

static void test_printer_rename(void)
{
    ws_client_t ws = {0};
    const char request[] = "{\"action\":\"rename\",\"action_details\":"
                           "{\"name\":\"Longest " NAME_SUFFIX "\"}}";
    /* A name that was not saved must not stay staged: uci get returns it. */
#define SAVE_CALLS \
        "-q set ultimaker.option.printer_name=" EXPECTED_NAME "\n" \
        "-q set system.@system[0].hostname=" EXPECTED_NAME "\n" \
        "-q set network.wwan.hostname=" EXPECTED_NAME "\n" \
        "-q commit ultimaker\n-q commit system\n"
#define REVERT_SYSTEM "-q revert system\n-q revert network\n"
    static const char *const expected[] = {
        SAVE_CALLS "-q commit network\n",
        SAVE_CALLS "-q revert ultimaker\n-q import ultimaker\n" REVERT_SYSTEM,
        "-q revert ultimaker\n" REVERT_SYSTEM
    };
    static const char *const packages[] = {"config/ultimaker", "config/system", "config/network"};
    FILE *uci = fopen("uci", "w");
    assert(uci && !mkdir("config", 0700));
    fputs("#!/bin/sh\n"
          "echo \"$*\" >> calls\n"
          "case $2 in\n"
          "commit) test \"$3\" != \"$FAIL_COMMIT\" && echo new > new && /bin/mv new config/$3;;\n"
          "import) /bin/cat > new && /bin/mv new config/$3;;\nesac\n", uci);
    assert(!fclose(uci) && !chmod("uci", 0700));
    assert(!setenv("PATH", ".", 1));
    fail_after = sizeof(captured);
    /* Success, a failure after the first package was saved, then a failed
     * live hostname change. */
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            FILE *config = fopen(packages[j], "w");
            assert(config && fputs("old\n", config) >= 0 && !fclose(config));
        }
        assert(!setenv("FAIL_COMMIT", i == 1 ? "system" : "", 1));
        fail_hostname = i == 2;
        strcpy(running_name, "Before");
        capture_size = 0;
        handle_printer_action_request(NULL, &ws, request);
        check_action_status(i == 0);
        assert(!strcmp(running_name, i == 0 ? EXPECTED_NAME : "Before"));
        for (int j = 0; j < 3; ++j) {
            char saved[8] = "";
            FILE *config = fopen(packages[j], "r");
            assert(config && fgets(saved, sizeof(saved), config) && !fclose(config));
            assert(!strcmp(saved, i == 0 ? "new\n" : "old\n") && !unlink(packages[j]));
        }
        char calls[512] = "";
        FILE *log = fopen("calls", "a+");
        assert(log && fread(calls, 1, sizeof(calls), log) == strlen(expected[i]));
        assert(!strcmp(calls, expected[i]));
        assert(!fclose(log) && !unlink("calls"));
    }
    assert(!setenv("PATH", "/nonexistent", 1) && !unlink("uci") && !rmdir("config"));
}

static void test_job_filename(void)
{
    /* The API refuses a job that its saved file list would not show. */
    static const char *const names[][2] = {
        {"part.gcode", "part.gcode"}, {"My part.UFP", "My_part.UFP"},
        {"part.ufp!", "part.ufp"}, {"part.gco", "part.gco.gcode"},
        {"..hidden.gcode", "__hidden.gcode"},
        {"...", "___.gcode"}, {"", "digital_factory.gcode"},
        {".gcode", "digital_factory.gcode"},
        {"\xe6\xa8\xa1\xe5\x9e\x8b.ufp", "digital_factory.ufp"}
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char out[JOB_NAME_SIZE];
        sanitize_filename(names[i][0], out, sizeof(out));
        assert(!strcmp(out, names[i][1]));
    }
    /* It keeps 127 characters. */
    static const char *const endings[][2] = {
        {".gcode", ".gcode"}, {".gco", ".gcode"}, {".ufp", ".ufp"}, {"", ".gcode"}
    };
    for (size_t i = 0; i < sizeof(endings) / sizeof(endings[0]); i++) {
        for (int length = 116; length < 300; length++) {
            char in[JOB_NAME_SIZE], out[JOB_NAME_SIZE], kept[JOB_NAME_SIZE];
            snprintf(in, sizeof(in), "%0*d%s", length, 0, endings[i][0]);
            sanitize_filename(in, out, sizeof(out));
            replace_file_extension(out, ".gcode", kept, sizeof(kept));
            assert(strlen(kept) <= 127 && deneb_print_job_file_listed(kept));
            assert(filename_ends_with_ci(out, endings[i][1]));
            assert(strlen(out) - strlen(endings[i][1]) >= (length < 121 ? (size_t)length : 121));
        }
    }
}

int main(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256];
    int n = snprintf(dir, sizeof(dir), "%s/deneb-df-response.XXXXXX", tmp ? tmp : "/tmp");
    assert(n > 0 && (size_t)n < sizeof(dir));
    assert(mkdtemp(dir) && chdir(dir) == 0);
    assert(setenv("PATH", "/nonexistent", 1) == 0); /* Use built-in UCI/IP fallbacks. */
    test_job_filename();
    test_local_http();
    test_coalesced_reply(false);
    test_coalesced_reply(true);
    test_status_json();
    test_plate_removal();
#ifdef DENEB_IMAGE_STORAGE
    test_transfer_lifetime();
#endif
    test_profile_fallback();
    test_masked_frames();
    test_transfer();
    test_action_confirmation();
    test_printer_rename();
    test_firmware_action();
    assert(chdir("/") == 0 && rmdir(dir) == 0);
    return 0;
}
