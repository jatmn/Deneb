/* SPDX-License-Identifier: MPL-2.0 */
#include <mbedtls/ssl.h>
#include "../src/ws_upgrade_header.h"

static int fixture_ssl_read(mbedtls_ssl_context *ssl, unsigned char *buf, size_t len);
static int fixture_ssl_check_pending(const mbedtls_ssl_context *ssl);
static bool fixture_upgrade_header_is_text(const char *header, size_t length);

#define mbedtls_ssl_read fixture_ssl_read
#define mbedtls_ssl_check_pending fixture_ssl_check_pending
#define ws_upgrade_header_is_text fixture_upgrade_header_is_text
#define main deneb_connector_main
#include "../src/main.c"
#undef main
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

typedef struct {
    mbedtls_net_context listener;
    const char *cert_file;
    const char *key_file;
    mbedtls_ssl_protocol_version version;
    bool expect_success;
    bool reject_upgrade;
    bool unavailable;
    unsigned cycle;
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
    if (!first_retry)
        return mbedtls_ssl_read(ssl, buf, len);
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

static void expect_client_ping(mbedtls_ssl_context *ssl)
{
    uint8_t ping[6];
    assert(mbedtls_ssl_read(ssl, ping, sizeof(ping)) == (int)sizeof(ping));
    assert(ping[0] == 0x89 && ping[1] == 0x80);
}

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
        if (server->unavailable) {
            const uint8_t busy[] = "HTTP/1.1 503 Unavailable\r\nContent-Length: 0\r\n\r\n";
            assert(mbedtls_ssl_write(&ssl, busy, sizeof(busy) - 1) == (int)sizeof(busy) - 1);
        } else if (server->cycle) {
            assert(mbedtls_ssl_write(&ssl, (const uint8_t *)response, (size_t)len) == len);
            expect_client_ping(&ssl);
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
            expect_client_ping(&ssl);
            const uint8_t frame[] = {0x81, 2, 'o', 'k'};
            assert(mbedtls_ssl_write(&ssl, frame, sizeof(frame)) == (int)sizeof(frame));
        } else {
            /* Split the final CRLF and append a pong and a text frame. */
            assert(mbedtls_ssl_write(&ssl, (const uint8_t *)response, (size_t)len - 1) == len - 1);
            const uint8_t end_and_frame[] = {'\n', 0x8a, 0, 0x81, 2, 'o', 'k'};
            assert(mbedtls_ssl_write(&ssl, end_and_frame, sizeof(end_and_frame)) ==
                   (int)sizeof(end_and_frame));
            expect_client_ping(&ssl);

            /* One TLS application record. Keep the socket quiet until the client is done. */
            const uint8_t pong_and_frames[] = {
                0x8a, 0, 0x81, 3, 'o', 'n', 'e', 0x81, 3, 't', 'w', 'o',
            };
            assert(mbedtls_ssl_write(&ssl, pong_and_frames, sizeof(pong_and_frames)) ==
                   (int)sizeof(pong_and_frames));
            expect_client_ping(&ssl);
            const uint8_t pong[] = {0x8a, 0};
            assert(mbedtls_ssl_write(&ssl, pong, sizeof(pong)) == (int)sizeof(pong));
        }
    } else {
        assert(rc != 0);
    }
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
    assert(ws_wait_readable(client, 1000) == 1);
    assert(ws_read_text(client, message, sizeof(message)) < 0);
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
        serve_websocket(server);
        _exit(0);
    }
    // mbedtls_net_free would shut down the child's copy of the listener.
    close(server->listener.fd);
    df_url_t url = {.scheme = "wss", .path = "/"};
    assert(snprintf(url.host, sizeof(url.host), "%s", host) > 0);
    assert(snprintf(url.port, sizeof(url.port), "%u", (unsigned)ntohs(address.sin_port)) > 0);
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
    if (connected && server->cycle) {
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
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(int argc, char **argv)
{
    assert(argc == 5);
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
    /* The connector process stays alive across 32 refusals and the next
     * successful upgrade on each retry. Only the loopback peer restarts. */
    unsigned baseline = open_descriptors();
    for (unsigned i = 1; i <= 32; ++i) {
        server.cycle = i;
        server.version = (i & 1) ? MBEDTLS_SSL_VERSION_TLS1_2 : MBEDTLS_SSL_VERSION_TLS1_3;
        server.unavailable = true;
        assert_connection(&server, "localhost", argv[3]);
        assert(open_descriptors() == baseline);
        server.unavailable = false;
        assert_connection(&server, "localhost", argv[3]);
        assert(open_descriptors() == baseline);
    }
    mbedtls_psa_crypto_free();
    return 0;
}
