/* SPDX-License-Identifier: MPL-2.0 */
#include <mbedtls/ssl.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/x509_crt.h>
#include <assert.h>
#include <time.h>
#include <unistd.h>
#include <zmq.h>
#include "digital_factory_service.h"
#include "../src/ws_upgrade_header.h"

/* Redirect only transport and trust store. Hostname verification still
 * uses the production name. No test connection leaves loopback. */
static const char *release_port;
static const char *release_ca;

static int fixture_connect(mbedtls_net_context *net, const char *host,
                           const char *port, int proto)
{
    if (release_port) {
        assert(!strcmp(host, "deneb3d.dev") && !strcmp(port, "443"));
        const char *release_port_value = release_port;
        release_port = NULL;
        return mbedtls_net_connect(net, "127.0.0.1", release_port_value, proto);
    }
    assert(!strcmp(host, "localhost") || !strcmp(host, "127.0.0.1"));
    return mbedtls_net_connect(net, host, port, proto);
}

static int fixture_ca_file(mbedtls_x509_crt *chain, const char *path)
{
    assert(release_ca && !strcmp(path, "/etc/ssl/certs/ca-certificates.crt"));
    return mbedtls_x509_crt_parse_file(chain, release_ca);
}

static int fixture_ssl_read(mbedtls_ssl_context *ssl, unsigned char *buf, size_t len);
static int fixture_ssl_check_pending(const mbedtls_ssl_context *ssl);
static bool fixture_upgrade_header_is_text(const char *header, size_t length);

/* Advance the connector's monotonic clock only during application traffic.
 * The TLS peer and the outer wall-clock guard keep real time. */
enum { PONGS = 1024, READ_MS = 25 };
static int64_t session_ms;
static int fixture_clock_gettime(clockid_t id, struct timespec *ts)
{
    if (!session_ms || id != CLOCK_MONOTONIC)
        return clock_gettime(id, ts);
    ts->tv_sec = session_ms / 1000;
    ts->tv_nsec = session_ms % 1000 * 1000000;
    return 0;
}

/* The full connector loop uses only the fixture directory and in-process
 * sockets. Never invoke an installed init script or change the host name. */
static int session_poll(zmq_pollitem_t *items, int count, long timeout);
#undef DENEB_DF_INIT
#define DENEB_DF_INIT "./service"
#define DF_PAIR_REQUEST_FILE "pair"
#define API_SOCKET_PATH "api.sock"
#define zmq_poll session_poll
#define zmq_bind(socket, url) zmq_bind(socket, "inproc://df-test")
#define zmq_connect(socket, url) zmq_connect(socket, "inproc://df-test")
#define mbedtls_x509_crt_parse_path(chain, path) mbedtls_x509_crt_parse_path(chain, \
    strcmp(path, "/etc/ssl/certs") ? (path) : "../trusted")
#define clock_gettime fixture_clock_gettime
int __wrap_sethostname(const char *name, size_t len)
{
    (void)name;
    (void)len;
    return 0;
}
static char status_path[4096];
/* Keep the connector's publisher so the fixture can act as a bridge. */
static void *connector_pub;
static void *fixture_socket(void *ctx, int type)
{
    void *socket = zmq_socket(ctx, type);
    if (type == ZMQ_PUB)
        connector_pub = socket;
    return socket;
}
#define zmq_socket fixture_socket
#define DF_STATUS_FILE status_path
#define mbedtls_net_connect fixture_connect
#define mbedtls_x509_crt_parse_file fixture_ca_file
#define mbedtls_ssl_read fixture_ssl_read
#define mbedtls_ssl_check_pending fixture_ssl_check_pending
#define ws_upgrade_header_is_text fixture_upgrade_header_is_text
#define main deneb_connector_main
#include "../src/main.c"
#undef main
#undef clock_gettime
#undef mbedtls_x509_crt_parse_path
#undef zmq_connect
#undef zmq_bind
#undef zmq_poll
#undef zmq_socket
#undef mbedtls_net_connect
#undef mbedtls_x509_crt_parse_file
#undef ws_upgrade_header_is_text
#undef mbedtls_ssl_check_pending
#undef mbedtls_ssl_read
#include <arpa/inet.h>
#include <assert.h>
#include <sys/wait.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl_ticket.h>
#include <psa/crypto_extra.h>
#include "open_descriptors.h"
#include "bridge_fixture.h"

enum { PEER_DISCONNECT_CYCLES = 32, LOCAL_DISCONNECT_CYCLES = 16 };

typedef struct {
    mbedtls_net_context listener;
    const char *cert_file;
    const char *key_file;
    mbedtls_ssl_protocol_version version;
    bool expect_success;
    bool reject_upgrade;
    bool unavailable;
    unsigned sessions;
    unsigned confirmation_ms;
    unsigned cycle;
    const char *release_reply;
    const char *release_output;
    const char *release_trust;
} test_tls_server_t;

static bool count_upgrade_reads;
static unsigned upgrade_reads;
static int first_retry;
static unsigned retry_reads;
static ws_client_t *retry_client;
static bool reject_upgrade;

static bool fixture_upgrade_header_is_text(const char *header, size_t length)
{
    return !reject_upgrade && ws_upgrade_header_is_text(header, length);
}

static int fixture_ssl_read(mbedtls_ssl_context *ssl, unsigned char *buf, size_t len)
{
    if (count_upgrade_reads)
        ++upgrade_reads;
    if (!first_retry) {
        int n = mbedtls_ssl_read(ssl, buf, len);
        if (session_ms && n > 0)
            session_ms += READ_MS;
        return n;
    }
    switch (++retry_reads) {
    case 1:
        return first_retry;
    case 2: {
        // TLS can ask the transport again as it processes control records.
        int rc = ws_tls_receive(retry_client, buf, len, 100);
        assert(rc == MBEDTLS_ERR_SSL_WANT_READ);
        return rc;
    }
    default:
        return MBEDTLS_ERR_SSL_TIMEOUT;
    }
}

static int fixture_ssl_check_pending(const mbedtls_ssl_context *ssl)
{
    if (first_retry)
        return retry_reads == 1;
    return mbedtls_ssl_check_pending(ssl);
}

static void expect_client_control(mbedtls_ssl_context *ssl, uint8_t opcode)
{
    uint8_t frame[6];
    assert(mbedtls_ssl_read(ssl, frame, sizeof(frame)) == (int)sizeof(frame));
    assert(frame[0] == (0x80 | opcode) && frame[1] == 0x80);
}

#include "session_fixture.h"

static void serve_websocket(test_tls_server_t *server)
{
    mbedtls_net_context peer;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
    mbedtls_ssl_ticket_context tickets;
    mbedtls_net_init(&peer);
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_x509_crt_init(&cert);
    mbedtls_pk_init(&key);
    mbedtls_ssl_ticket_init(&tickets);

    assert(mbedtls_x509_crt_parse_file(&cert, server->cert_file) == 0);
    assert(mbedtls_pk_parse_keyfile(&key, server->key_file, NULL) == 0);
    assert(mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_SERVER,
                                       MBEDTLS_SSL_TRANSPORT_STREAM,
                                       MBEDTLS_SSL_PRESET_DEFAULT) == 0);
    mbedtls_ssl_conf_min_tls_version(&conf, server->version);
    mbedtls_ssl_conf_max_tls_version(&conf, server->version);
    if (server->version == MBEDTLS_SSL_VERSION_TLS1_3) {
        assert(mbedtls_ssl_ticket_setup(&tickets, PSA_ALG_GCM, PSA_KEY_TYPE_AES, 128, 60) == 0);
        mbedtls_ssl_conf_session_tickets_cb(&conf, mbedtls_ssl_ticket_write,
                                            mbedtls_ssl_ticket_parse, &tickets);
    }
    assert(mbedtls_ssl_conf_own_cert(&conf, &cert, &key) == 0);
    assert(mbedtls_ssl_setup(&ssl, &conf) == 0);
    assert(mbedtls_net_accept(&server->listener, &peer, NULL, 0, NULL) == 0);
    mbedtls_ssl_set_bio(&ssl, &peer, mbedtls_net_send, mbedtls_net_recv, NULL);

    int rc = mbedtls_ssl_handshake(&ssl);
    if (server->expect_success) {
        assert(rc == 0);
        char request[768] = "";
        size_t used = 0;
        while (!strstr(request, "\r\n\r\n")) {
            assert(used < sizeof(request) - 1);
            assert(mbedtls_ssl_read(&ssl, (uint8_t *)request + used, 1) == 1);
            request[++used] = '\0';
        }
        if (server->release_reply) {
            assert(!strcmp(request,
                "GET /firmware/stable.txt HTTP/1.0\r\nHost: deneb3d.dev\r\n"
                "Accept-Encoding: identity\r\nConnection: close\r\n\r\n"));
            const uint8_t *data = (const uint8_t *)server->release_reply;
            int size = (int)strlen(server->release_reply);
            assert(mbedtls_ssl_write(&ssl, data, 10) == 10);
            assert(mbedtls_ssl_write(&ssl, data + 10, size - 10) == size - 10);
            assert(!mbedtls_ssl_close_notify(&ssl));
            goto done;
        }
        const char key_header[] = "Sec-WebSocket-Key: ";
        char *nonce = strstr(request, key_header);
        assert(nonce);
        nonce += strlen(key_header);
        char *end = strstr(nonce, "\r\n");
        assert(end && end - nonce == 24);
        *end = '\0';
        char accept[32];
        assert(ws_expected_accept(nonce, accept) == 0);
        char response[256];
        int len = snprintf(response, sizeof(response),
                           "HTTP/1.1 101 Switching Protocols\r\n"
                           "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                           "Sec-WebSocket-Accept: %s\r\n\r\n", accept);
        assert(len > 0 && (size_t)len < sizeof(response));
        if (server->sessions) {
            assert(mbedtls_ssl_write(&ssl, (const uint8_t *)response, (size_t)len) == len);
            serve_session(&ssl, server->sessions);
        } else if (server->unavailable) {
            const uint8_t busy[] = "HTTP/1.1 503 Unavailable\r\nContent-Length: 0\r\n\r\n";
            assert(mbedtls_ssl_write(&ssl, busy, sizeof(busy) - 1) == (int)sizeof(busy) - 1);
        } else if (server->confirmation_ms) {
            assert(mbedtls_ssl_write(&ssl, (const uint8_t *)response, (size_t)len) == len);
            /* Application confirmation can lag behind a responsive socket.
             * Fragment it around a control frame, then send two more pongs. */
            static const uint8_t confirm[] =
                "\x01\x08{\"type\":" "\x8a\x00" "\x80\x16\"connection_response\"}" "\x8a\x00\x8a\x00";
            uint8_t traffic[2 * PONGS + sizeof(confirm) - 1];
            for (size_t i = 0; i < 2 * PONGS; i += 2) {
                traffic[i] = 0x8a;
                traffic[i + 1] = 0;
            }
            memcpy(traffic + 2 * PONGS, confirm, sizeof(confirm) - 1);
            assert(mbedtls_ssl_write(&ssl, traffic, sizeof(traffic)) == (int)sizeof(traffic));
        } else if (server->cycle) {
            assert(mbedtls_ssl_write(&ssl, (const uint8_t *)response, (size_t)len) == len);
            expect_client_control(&ssl, 0x9);
            if (server->cycle > PEER_DISCONNECT_CYCLES) {
                /* One TLS record with a late response still buffered when the
                 * operator disconnects. Keep the socket quiet until close. */
                uint8_t frames[] = "\x81\x02" "00" "\x81\x00" "{\"type\":\"connection_response\"}";
                frames[2] = '0' + server->cycle / 10;
                frames[3] = '0' + server->cycle % 10;
                frames[5] = sizeof(frames) - 1 - 6;
                assert(mbedtls_ssl_write(&ssl, frames, sizeof(frames) - 1) == (int)sizeof(frames) - 1);
                expect_client_control(&ssl, 0x8);
                goto done;
            }
            /* A distinct text frame per session followed by either a clean
             * WebSocket close or a transport loss during the next frame. */
            const uint8_t frames[] = {
                0x81, 2, '0' + server->cycle / 10, '0' + server->cycle % 10,
                (server->cycle & 2) ? 0x81 : 0x88, 2, 0x03, 0xe8
            };
            size_t n = sizeof(frames) - ((server->cycle & 2) ? 1 : 0);
            assert(mbedtls_ssl_write(&ssl, frames, n) == (int)n);
        } else if (server->reject_upgrade) {
            assert(mbedtls_ssl_write(&ssl, (const uint8_t *)response, (size_t)len) == len);
        } else if (server->version == MBEDTLS_SSL_VERSION_TLS1_3) {
            assert(mbedtls_ssl_write(&ssl, (const uint8_t *)response, (size_t)len) == len);
            expect_client_control(&ssl, 0x9);
            const uint8_t frame[] = {0x81, 2, 'o', 'k'};
            assert(mbedtls_ssl_write(&ssl, frame, sizeof(frame)) == (int)sizeof(frame));
        } else {
            /* Split the final CRLF and append a pong and a text frame. */
            assert(mbedtls_ssl_write(&ssl, (const uint8_t *)response, (size_t)len - 1) == len - 1);
            const uint8_t end_and_frame[] = {'\n', 0x8a, 0, 0x81, 2, 'o', 'k'};
            assert(mbedtls_ssl_write(&ssl, end_and_frame, sizeof(end_and_frame)) ==
                   (int)sizeof(end_and_frame));
            expect_client_control(&ssl, 0x9);

            /* One TLS application record. Keep the socket quiet until the client is done. */
            const uint8_t pong_and_frames[] = {
                0x8a, 0, 0x81, 3, 'o', 'n', 'e', 0x81, 3, 't', 'w', 'o',
            };
            assert(mbedtls_ssl_write(&ssl, pong_and_frames, sizeof(pong_and_frames)) ==
                   (int)sizeof(pong_and_frames));
            expect_client_control(&ssl, 0x9);
            const uint8_t pong[] = {0x8a, 0};
            assert(mbedtls_ssl_write(&ssl, pong, sizeof(pong)) == (int)sizeof(pong));
        }
    } else {
        assert(rc != 0);
    }
done:
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_net_free(&peer);
    mbedtls_pk_free(&key);
    mbedtls_x509_crt_free(&cert);
    mbedtls_ssl_ticket_free(&tickets);
}

static void expect_buffered_frame(ws_client_t *client, const char *expected)
{
    assert(mbedtls_net_poll(&client->net, MBEDTLS_NET_POLL_READ, 0) == 0);
    assert(ws_wait_readable(client, 250) == 1);
    char message[16];
    assert(ws_read_text(client, message, sizeof(message)) == 0);
    assert(strcmp(message, expected) == 0);
}

static void assert_buffered_frames(ws_client_t *client)
{
    assert(upgrade_reads <= 4);
    char message[16];
    assert(mbedtls_net_poll(&client->net, MBEDTLS_NET_POLL_READ, 0) == 0);
    assert(ws_wait_readable(client, 250) == 1);
    assert(ws_read_text(client, message, sizeof(message)) == 1);
    expect_buffered_frame(client, "ok");
    assert(ws_send_control(client, 0x9, NULL, 0) == 0);
    assert(ws_wait_readable(client, 1000) == 1);
    assert(ws_read_text(client, message, sizeof(message)) == 1);
    expect_buffered_frame(client, "one");
    expect_buffered_frame(client, "two");
    assert(ws_send_control(client, 0x9, NULL, 0) == 0);
    assert(ws_wait_readable(client, 1000) == 1);
    assert(ws_read_text(client, message, sizeof(message)) == 1);
}

static void check_confirmation(ws_client_t *client, unsigned budget_ms)
{
    int64_t deadline = client->read_deadline_ms;
    void *ctx = zmq_ctx_new();
    void *pub = zmq_socket(ctx, ZMQ_PUB);
    assert(pub);
    int state = DF_STATE_RECONNECTING;
    bool want = true;
    char pin[64] = "";
    int64_t status = 0, last_rx = 1000;
    session_ms = last_rx;
    while (session_ms < 1000 + PONGS * READ_MS) {
        /* A TLS 1.3 ticket can wake the poll without a WebSocket frame. */
        assert(ws_wait_readable(client, 1000) == 1);
        assert(!read_and_handle_ws_message(pub, client, &state, pin, sizeof(pin),
                                           &status, &last_rx, &want, false));
        assert(state == DF_STATE_RECONNECTING && last_rx == 1000 && !status);
    }
    if (budget_ms < DF_WS_PING_TIMEOUT_MS)
        session_ms = last_rx + DF_WS_PING_TIMEOUT_MS - budget_ms;
    int rc = read_and_handle_ws_message(pub, client, &state, pin, sizeof(pin),
                                        &status, &last_rx, &want, false);
    if (budget_ms < DF_WS_PING_TIMEOUT_MS) {
        assert(rc < 0 && state == DF_STATE_RECONNECTING && !status);
        /* Expiry during the message or when its fifth and final read returns. */
        size_t left = mbedtls_ssl_get_bytes_avail(&client->ssl);
        assert(budget_ms < 5 * READ_MS ? left > 4 : left == 4);
    } else {
        assert(!rc && state == DF_STATE_CONNECTED && status == session_ms && last_rx == session_ms);
        assert(!read_and_handle_ws_message(pub, client, &state, pin, sizeof(pin),
                                           &status, &last_rx, &want, false));
        assert(last_rx > status && last_rx == session_ms);
        state = DF_STATE_ENTER_PIN;
        assert(!read_and_handle_ws_message(pub, client, &state, pin, sizeof(pin),
                                           &status, &last_rx, &want, true));
        assert(state == DF_STATE_ENTER_PIN && last_rx == session_ms);
        /* A connected report belongs to the session until disconnect. */
        write_status_file(DF_STATE_DISCONNECTED, "");
        assert(!unlink(DF_STATUS_FILE));
    }
    session_ms = 0;
    client->read_deadline_ms = deadline;
    assert(!zmq_close(pub) && !zmq_ctx_term(ctx));
}

static void assert_idle_retries(ws_client_t *client, char *message, size_t cap)
{
    static const int retries[] = {MBEDTLS_ERR_SSL_WANT_READ, MBEDTLS_ERR_SSL_WANT_WRITE,
                                  MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET};
    retry_client = client;
    for (size_t i = 0; i < sizeof(retries) / sizeof(retries[0]); i++) {
        retry_reads = 0;
        first_retry = retries[i];
        assert(ws_read_text(client, message, cap) == WS_READ_IDLE);
        assert(retry_reads == 2);
    }
    first_retry = 0;
}

static void disconnect_with_buffered_response(ws_client_t *client)
{
    assert(mbedtls_ssl_check_pending(&client->ssl));
    void *ctx = zmq_ctx_new();
    assert(ctx);
    void *service = zmq_socket(ctx, ZMQ_PAIR);
    void *bridge = zmq_socket(ctx, ZMQ_PAIR);
    assert(service && bridge);
    assert(!zmq_bind(service, "inproc://df-bridge"));
    assert(!zmq_connect(bridge, "inproc://df-bridge"));
    int timeout = 1000;
    assert(!zmq_setsockopt(bridge, ZMQ_RCVTIMEO, &timeout, sizeof(timeout)));
    const char *source = "deneb/df-bridge/123";
    bool want = true, requested = false;
    publish_request(bridge, source, DISCONNECT_SERVICE "@execute|D1");
    assert(ws_wait_readable_or_command(client, service, service, 5000, &want, &requested) == 0);
    assert(!want && !requested);
    expect_reply(bridge, source);
    assert(mbedtls_ssl_check_pending(&client->ssl));
    ws_send_close(client);

    publish_request(bridge, source, CONNECT_SERVICE "@execute|D1");
    wait_for_retry(service, service, 1, &want, &requested);
    assert(want && requested);
    expect_reply(bridge, source);
    assert(!zmq_close(bridge) && !zmq_close(service) && !zmq_ctx_term(ctx));
}

static void assert_session_end(ws_client_t *client, unsigned cycle)
{
    assert(ws_send_control(client, 0x9, NULL, 0) == 0);
    char message[16], expected[16];
    snprintf(expected, sizeof(expected), "%02u", cycle);
    int64_t deadline = monotonic_ms() + 2000;
    int rc;
    do {
        assert(monotonic_ms() < deadline);
        assert(ws_wait_readable(client, 1000) == 1);
        rc = ws_read_text(client, message, sizeof(message));
    } while (rc == WS_READ_IDLE);
    assert(rc == 0 && !strcmp(message, expected));
    if (cycle > PEER_DISCONNECT_CYCLES) {
        disconnect_with_buffered_response(client);
        return;
    }
    assert(ws_wait_readable(client, 1000) == 1);
    assert(ws_read_text(client, message, sizeof(message)) < 0);
}

static void assert_release_command(const test_tls_server_t *server, const char *port)
{
    release_port = port;
    release_ca = server->release_trust ? server->release_trust : server->cert_file;
    int channel[2], saved = dup(STDOUT_FILENO);
    assert(saved >= 0 && !pipe(channel));
    assert(dup2(channel[1], STDOUT_FILENO) == STDOUT_FILENO);
    close(channel[1]);
    char *args[] = {"deneb-dfsvc", "--check-release", NULL};
    int result = release_command(2, args);
    assert(!release_port);
    release_ca = NULL;
    assert(dup2(saved, STDOUT_FILENO) == STDOUT_FILENO);
    close(saved);
    char output[64];
    ssize_t count = read(channel[0], output, sizeof(output));
    close(channel[0]);
    if (server->release_output) {
        assert(!result && count == (ssize_t)strlen(server->release_output));
        assert(!memcmp(output, server->release_output, count));
    } else {
        assert(result && !count);
    }
}

static void assert_connection(test_tls_server_t *server, const char *host,
                              const char *ca_directory)
{
    mbedtls_net_init(&server->listener);
    assert(mbedtls_net_bind(&server->listener, "127.0.0.1", "0", MBEDTLS_NET_PROTO_TCP) == 0);
    struct sockaddr_in address;
    socklen_t address_len = sizeof(address);
    assert(getsockname(server->listener.fd, (struct sockaddr *)&address, &address_len) == 0);

    // The default TF-PSA-Crypto build has no locks for its global state.
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        alarm(5);
        mbedtls_psa_crypto_free();
        assert(psa_crypto_init() == PSA_SUCCESS);
        do {
            alarm(5);
            serve_websocket(server);
        } while (server->sessions && --server->sessions);
        _exit(0);
    }
    // mbedtls_net_free would shut down the child's copy of the listener.
    close(server->listener.fd);
    df_url_t url = {.scheme = "wss", .path = "/"};
    assert(snprintf(url.host, sizeof(url.host), "%s", host) > 0);
    assert(snprintf(url.port, sizeof(url.port), "%u", (unsigned)ntohs(address.sin_port)) > 0);
    if (server->sessions) {
        run_sessions(url.port, server->sessions);
        goto finished;
    }
    if (server->release_reply) {
        assert_release_command(server, url.port);
        goto finished;
    }
    ws_client_t client;
    count_upgrade_reads = true;
    upgrade_reads = 0;
    reject_upgrade = server->reject_upgrade;
    int rc = ws_connect(&client, &url, ca_directory);
    reject_upgrade = false;
    count_upgrade_reads = false;
    bool connected = client.connected;
    bool expect_connected = server->expect_success && !server->reject_upgrade && !server->unavailable;
    assert((rc == 0) == expect_connected && connected == expect_connected);
    if (connected && server->confirmation_ms) {
        check_confirmation(&client, server->confirmation_ms);
    } else if (connected && server->cycle) {
        assert_session_end(&client, server->cycle);
    } else if (connected && server->version == MBEDTLS_SSL_VERSION_TLS1_2) {
        assert_buffered_frames(&client);
    } else if (connected) {
        char message[16];
        // The TLS 1.3 peer waits for our ping while these reads yield the loop.
        assert_idle_retries(&client, message, sizeof(message));
        assert(ws_send_control(&client, 0x9, NULL, 0) == 0);
        int received = ws_read_text(&client, message, sizeof(message));
        int64_t deadline = monotonic_ms() + 1000;
        while (received == WS_READ_IDLE) {
            assert(monotonic_ms() < deadline && ws_wait_readable(&client, 1000) == 1);
            received = ws_read_text(&client, message, sizeof(message));
        }
        assert(received == 0);
        assert(strcmp(message, "ok") == 0);
    }
    ws_free(&client);
    assert(!client.connected && !client.upgrade_tail_len && !client.read_deadline_ms);
finished: ;
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

/* Hostile and unusual framing for the Check for update reply. Each reply is
 * parsed in place in a buffer as large as the command's own. */
static int release_fixture(const char *reply, size_t size, char output[RELEASE_BODY_LIMIT + 4])
{
    static char response[RELEASE_HEADER_LIMIT + RELEASE_BODY_LIMIT + 1];
    assert(size < sizeof(response));
    memcpy(response, reply, size);
    return release_response(response, size, output);
}

static void test_release_framing(void)
{
    char output[RELEASE_BODY_LIMIT + 4];
    static const struct {
        const char *reply, *output;
    } accepted[] = {
        {"HTTP/1.1 200 OK\r\nContent-Length:5\r\n\r\n1.2.3", "1.2.3\n200"},
        {"HTTP/1.1 200 OK\r\nContent-Length: \t6 \t\r\n\r\n1.2.3\n", "1.2.3\n\n200"},
        {"HTTP/1.1 200 OK\r\nContent-Encoding: identity\r\nContent-Length: 4\r\n\r\nnone", "none\n200"},
        {"HTTP/1.0 200 Fine\r\nServer: x\r\nContent-Length: 05\r\n\r\n1.2.3", "1.2.3\n200"},
    };
    for (size_t i = 0; i < sizeof(accepted) / sizeof(*accepted); ++i) {
        size_t want = strlen(accepted[i].output);
        assert(release_fixture(accepted[i].reply, strlen(accepted[i].reply), output) == (int)want);
        assert(!memcmp(output, accepted[i].output, want));
    }

    static const char *const refused[] = {
        "",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n",
        /* Status lines other than HTTP/1.x 200 with a reason. */
        "HTTP/1.1 200\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 2000 OK\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 201 Created\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 304 Not Modified\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/2 200 OK\r\nContent-Length: 5\r\n\r\n1.2.3",
        "http/1.1 200 OK\r\nContent-Length: 5\r\n\r\n1.2.3",
        " HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\x1b\r\nContent-Length: 5\r\n\r\n1.2.3",
        /* Line endings other than CRLF, folding and malformed fields. */
        "HTTP/1.1 200 OK\nContent-Length: 5\n\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\n\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nX: a\r\n b\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length : 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\n: 5\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nno colon\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nX-Text: caf\xc3\xa9\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nX-Text: \x7f\r\nContent-Length: 5\r\n\r\n1.2.3",
        /* Content-Length that is missing, signed, listed, empty or wrong. */
        "HTTP/1.1 200 OK\r\nContent-Length: +5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: -5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 5, 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 5 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 0x5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length:\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551621\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\ncontent-length: 5\r\n\r\n1.2.3",
        /* Encodings the command does not decode. */
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: identity\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\ntransfer-encoding: chunked\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Encoding: br\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Encoding:\r\nContent-Length: 5\r\n\r\n1.2.3",
        /* Bodies other than digits and periods or "none". */
        "HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\n\n",
        "HTTP/1.1 200 OK\r\nContent-Length: 7\r\n\r\n1.2.3\r\n",
        "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\n-1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\nnone\n\n",
        "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nNONE",
        "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\n 1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\n1.2.3\n4.5.6",
        "HTTP/1.1 200 OK\r\nContent-Length: 15\r\n\r\n<html>1.2.3</a>",
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i) {
        if (release_fixture(refused[i], strlen(refused[i]), output) >= 0) {
            fprintf(stderr, "accepted release reply %zu\n", i);
            assert(0);
        }
    }

    /* A NUL in the headers, and headers at and over the 4 KiB limit. */
    static const char nul[] = "HTTP/1.1 200 OK\r\nX: a\0b\r\nContent-Length: 5\r\n\r\n1.2.3";
    assert(release_fixture(nul, sizeof(nul) - 1, output) < 0);
    static char big[RELEASE_HEADER_LIMIT + 64];
    const char *head = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nX: ";
    const char *tail = "\r\n\r\n1.2.3";
    size_t fill = RELEASE_HEADER_LIMIT - strlen(head) - 4;
    for (size_t extra = 0; extra < 2; ++extra) {
        size_t size = 0;
        memcpy(big, head, strlen(head));
        size += strlen(head);
        memset(big + size, 'a', fill + extra);
        size += fill + extra;
        memcpy(big + size, tail, strlen(tail));
        size += strlen(tail);
        int result = release_fixture(big, size, output);
        assert(extra ? result < 0 : result == 9);
    }
}

static void test_release(test_tls_server_t *server)
{
    char *args[] = {"deneb-dfsvc", "--check-release", "extra", NULL};
    assert(release_command(3, args));
    assert(release_command(2, args + 1));
    server->release_reply = "HTTP/1.0 200 OK\r\ncOnTeNt-LeNgTh: 5\r\n\r\nnone\n";
    server->release_output = "none\n\n200";
    assert_connection(server, "localhost", NULL);
    server->release_reply = "HTTP/1.1 200 OK\r\nContent-Length: 7\r\n\r\n1.10.0\n";
    server->release_output = "1.10.0\n\n200";
    assert_connection(server, "localhost", NULL);
    // Reject an untrusted peer, then a trusted peer for the wrong hostname.
    test_tls_server_t refused = *server;
    refused.expect_success = false;
    refused.release_output = NULL;
    refused.release_trust = "local.crt";
    assert_connection(&refused, "localhost", NULL);
    refused.cert_file = "local.crt";
    refused.key_file = "local.key";
    assert_connection(&refused, "localhost", NULL);
    server->release_reply = "HTTP/1.1 302 Found\r\nLocation: /other\r\nContent-Length: 5\r\n\r\n1.2.3";
    server->release_output = NULL;
    assert_connection(server, "localhost", NULL);
    server->release_reply = NULL;

    char output[RELEASE_BODY_LIMIT + 4];
    char full[] = "HTTP/1.1 200 OK\r\nContent-Length: 32\r\n\r\n12345678901234567890123456789012";
    assert(release_response(full, sizeof(full) - 1, output) == 36);
    assert(!memcmp(output, "12345678901234567890123456789012\n200", 36));
    static const char *invalid[] = {
        "HTTP/1.1 200 OK\r\nContent-Length: 33\r\n\r\n123456789012345678901234567890123",
        "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n1.2.34",
        "HTTP/1.1 404 Not Found\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: 5\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\n\r\n1.2.3",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n1.2.x"
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        char response[256];
        strcpy(response, invalid[i]);
        assert(release_response(response, strlen(response), output) < 0);
    }
    char binary[] = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n1.2.\0";
    assert(release_response(binary, sizeof(binary) - 1, output) < 0);
    test_release_framing();
}

int main(int argc, char **argv)
{
    assert(argc == 5);
    int n = snprintf(status_path, sizeof(status_path), "%s.status", argv[2]);
    assert(n > 0 && (size_t)n < sizeof(status_path));
    const char text[] = {'o', 'k', '\r', '\n'};
    const char bytes[] = {'o', 'k', '\0', 'x'};
    assert(ws_upgrade_header_is_text(text, sizeof(text)));
    assert(ws_upgrade_header_is_text(bytes, 2));
    assert(!ws_upgrade_header_is_text(bytes, sizeof(bytes)));
    assert(psa_crypto_init() == PSA_SUCCESS);
    char accept[32];
    assert(ws_expected_accept("dGhlIHNhbXBsZSBub25jZQ==", accept) == 0);
    assert(strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);

    test_tls_server_t server = {
        .cert_file = argv[1],
        .key_file = argv[2],
        .version = MBEDTLS_SSL_VERSION_TLS1_2,
        .expect_success = true,
    };
    test_release(&server);
    const unsigned budgets[] = {3 * READ_MS, 5 * READ_MS, DF_WS_PING_TIMEOUT_MS};
    unsigned initial = open_descriptors();
    for (size_t i = 0; i < sizeof(budgets) / sizeof(*budgets); ++i) {
        server.confirmation_ms = budgets[i];
        server.version = MBEDTLS_SSL_VERSION_TLS1_3;
        assert_connection(&server, "localhost", argv[3]);
        assert(open_descriptors() == initial);
        server.version = MBEDTLS_SSL_VERSION_TLS1_2;
        assert_connection(&server, "localhost", argv[3]);
        assert(open_descriptors() == initial);
    }
    server.confirmation_ms = 0;
    assert_connection(&server, "localhost", argv[3]);
    server.reject_upgrade = true;
    assert_connection(&server, "localhost", argv[3]);
    server.reject_upgrade = false;
    server.expect_success = false;
    assert_connection(&server, "127.0.0.1", argv[3]);
    assert_connection(&server, "localhost", argv[4]);
    server.version = MBEDTLS_SSL_VERSION_TLS1_3;
    server.expect_success = true;
    assert_connection(&server, "localhost", argv[3]);
    /* Never run host UCI when the disconnect request clears a cluster ID. */
    assert(!setenv("PATH", "/dev/null", 1));
    /* Each retry follows a refusal. Exercise both TLS versions with peer
     * closes, transport loss and local cancellation in the same client. */
    unsigned baseline = open_descriptors();
    for (unsigned i = 1; i <= PEER_DISCONNECT_CYCLES + LOCAL_DISCONNECT_CYCLES; ++i) {
        server.cycle = i;
        server.version = (i & 1) ? MBEDTLS_SSL_VERSION_TLS1_2 : MBEDTLS_SSL_VERSION_TLS1_3;
        server.unavailable = true;
        assert_connection(&server, "localhost", argv[3]);
        assert(open_descriptors() == baseline);
        server.unavailable = false;
        assert_connection(&server, "localhost", argv[3]);
        assert(open_descriptors() == baseline);
    }
    assert(!chdir(argv[3]) && !chdir("..") && !mkdir("client", 0700) && !chdir("client"));
    server.cert_file = "../trusted/server.crt";
    server.key_file = "../server.key";
    server.sessions = DF_TEST_SESSIONS;
    assert_connection(&server, "localhost", "../trusted");
    assert(open_descriptors() == baseline);
    mbedtls_psa_crypto_free();
    return 0;
}
