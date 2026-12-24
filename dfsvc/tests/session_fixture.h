/* SPDX-License-Identifier: MPL-2.0 */
/* Exercise the native connector's outer retry loop against the TLS peer. */
#ifndef DF_TEST_SESSIONS
#define DF_TEST_SESSIONS 4
#endif
static unsigned sessions_left, retry_fds;
static int connect_phase;

/* The touchscreen can send Connect just as a dropped link recovers: it
 * removes the report, then the bridge asks for a pairing. The connected
 * session must survive, and its live report must come back. Disconnect
 * then Connect in one command batch ends the pairing, so that Connect
 * must start a new session with a pairing request. */
static void connect_while_connected(void)
{
    char state[80] = "";
    FILE *fp = fopen(DF_STATUS_FILE, "r");
    bool reported = fp != NULL;
    if (reported) {
        if (!fgets(state, sizeof(state), fp))
            state[0] = '\0';
        assert(!fclose(fp));
    }
    if (!connect_phase && !strcmp(state, "state=connected\n")) {
        create_pair_request();
        assert(!unlink(DF_STATUS_FILE));
        publish_request(connector_pub, "deneb/df-bridge/1", CONNECT_SERVICE "@execute|D1");
        connect_phase = 1;
    } else if (connect_phase == 1 && reported) {
        assert(!strcmp(state, "state=connected\n"));
        assert(access(DF_PAIR_REQUEST_FILE, F_OK) && errno == ENOENT);
#ifdef DENEB_IMAGE_STORAGE
        int report = open(DF_STATUS_FILE, O_RDONLY);
        assert(report >= 0 && flock(report, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK);
        assert(!close(report));
#endif
        connect_phase = 2;
    } else if (connect_phase == 2 && sessions_left == DF_TEST_SESSIONS - 1 &&
               !strcmp(state, "state=connected\n")) {
        create_pair_request();
        publish_request(connector_pub, "deneb/df-bridge/2", DISCONNECT_SERVICE "@execute|D1");
        publish_request(connector_pub, "deneb/df-bridge/3", CONNECT_SERVICE "@execute|D1");
        --sessions_left; /* This session ends without a retry wait. */
        connect_phase = 3;
    } else if (connect_phase == 3) {
        /* The pairing request lasts until the new session is confirmed. */
        assert(!access(DF_PAIR_REQUEST_FILE, F_OK));
        if (!strcmp(state, "state=reconnecting\n"))
            connect_phase = 4;
    }
}

static int session_poll(zmq_pollitem_t *items, int count, long timeout)
{
    if (sessions_left && count == 2)
        connect_while_connected();
    /* Advance only the retry sleep. The connected loop and peer use real I/O. */
    if (!sessions_left || count != 1 || timeout <= 0)
        return zmq_poll(items, count, timeout);
    session_ms += timeout;
    if (!retry_fds) retry_fds = open_descriptors();
    assert(open_descriptors() == retry_fds);
    char state[80];
    FILE *fp = fopen(DF_STATUS_FILE, "r");
    assert(fp && fgets(state, sizeof(state), fp) && !fclose(fp));
    assert(access(DF_PAIR_REQUEST_FILE, F_OK) && errno == ENOENT);
    assert(!strcmp(state, sessions_left == 1 ? "state=disconnected\n" : "state=reconnecting\n"));
    if (!--sessions_left) g_stop = 1;
    return 0;
}

static void send_message(mbedtls_ssl_context *ssl, const char *text)
{
    uint8_t frame[127] = {0x81};
    size_t n = strlen(text);
    assert(n <= 125);
    frame[1] = n;
    memcpy(frame + 2, text, n);
    assert(mbedtls_ssl_write(ssl, frame, n + 2) == (int)n + 2);
}

static void expect_message(mbedtls_ssl_context *ssl, const char *type, const char *field)
{
    uint8_t header[4], mask[4];
    assert(mbedtls_ssl_read(ssl, header, 2) == 2);
    assert(header[0] == 0x81 && (header[1] & 0x80));
    size_t n = header[1] & 0x7f;
    if (n == 126) {
        assert(mbedtls_ssl_read(ssl, header, 2) == 2);
        n = 256 * header[0] + header[1];
    }
    assert(mbedtls_ssl_read(ssl, mask, 4) == 4);
    uint8_t text[1024];
    assert(n < sizeof(text) && mbedtls_ssl_read(ssl, text, n) == (int)n);
    for (size_t i = 0; i < n; ++i) text[i] ^= mask[i % 4];
    text[n] = 0;
    assert(strstr((char *)text, type) && strstr((char *)text, field));
}

static void printer_reply(int listener, const char *path, const char *body)
{
    int fd = accept(listener, NULL, NULL);
    assert(fd >= 0);
    FILE *stream = fdopen(fd, "r+");
    char line[256];
    assert(stream && fgets(line, sizeof(line), stream) && strstr(line, path));
    do {
        assert(fgets(line, sizeof(line), stream));
    } while (strcmp(line, "\r\n"));
    assert(dprintf(fd, "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n%s",
                   strlen(body), body) > 0);
    assert(!fclose(stream));
}

static void serve_session(mbedtls_ssl_context *ssl, unsigned left)
{
    expect_message(ssl, "connection_request", left == DF_TEST_SESSIONS ?
                   "\"cluster_id\":\"saved\"" : "\"host_name\":\"Lab\"");
    if (left == DF_TEST_SESSIONS - 1) {
        /* The client receives Disconnect and Connect together and must
         * leave this session for a new one. */
        send_message(ssl, "{\"type\":\"connection_response\"}");
        uint8_t byte;
        while (mbedtls_ssl_read(ssl, &byte, 1) > 0)
            ;
        return;
    }
    if (left == 1) {
        /* After connection was confirmed, an automatic retry cannot use
         * the earlier Connect request to accept a different pairing. */
        send_message(ssl, "{\"type\":\"connection_response\",\"payload\":"
                          "{\"pin_code\":\"123456\",\"cluster_id\":\"other\"}}");
    } else {
        int listener = socket(AF_UNIX, SOCK_STREAM, 0);
        struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = API_SOCKET_PATH};
        assert(listener >= 0 && !bind(listener, (struct sockaddr *)&addr, sizeof(addr)));
        assert(!listen(listener, 1));
        send_message(ssl, "{\"type\":\"connection_response\"}");
        send_message(ssl, "{\"type\":\"printer_action_request\",\"payload\":"
                          "{\"action\":\"rename\",\"action_details\":{\"name\":\"Lab\"}}}");
        expect_message(ssl, "printer_action_response", "\"status\":\"success\"");
        send_message(ssl, "{\"type\":\"status_request\"}");
        printer_reply(listener, "GET /cluster-api/v1/printers ", "[{\"status\":\"idle\"}]");
        printer_reply(listener, "GET /cluster-api/v1/print_jobs ", "[]");
        expect_message(ssl, "status_response", "\"status\":\"idle\"");
        send_message(ssl, "{\"type\":\"print_request\",\"payload\":{\"job_id\":\"busy\"}}");
        printer_reply(listener, "GET /api/v1/printer/status ", "\"printing\"");
        expect_message(ssl, "print_response", "\"status\":\"failed\"");
        assert(!close(listener) && !unlink(API_SOCKET_PATH));
    }
    const uint8_t close_frame[] = {0x88, 0};
    assert(mbedtls_ssl_write(ssl, close_frame, sizeof(close_frame)) == 2);
}

static void run_sessions(const char *port, unsigned count)
{
    assert(!setenv("PATH", ".", 1));
    FILE *uci = fopen("uci", "w");
    assert(uci);
    fprintf(uci, "#!/bin/sh\ncase \"$3\" in\n"
            "ultimaker.option.digitalfactory_url) echo wss://localhost:%s/ ;;\n"
            "ultimaker.option.cluster_id) if [ \"$2\" = delete ]; then : > unpaired;\n"
            "    elif [ ! -e unpaired ]; then echo saved; fi ;;\n"
            "ultimaker.option.cluster_id=other) echo changed > replaced ;;\n"
            "system.*.hostname=Lab) echo Lab > name ;;\n"
            "system.*.hostname) read -r name < name && echo \"$name\" ;;\n"
            "esac\n", port);
    assert(!fclose(uci) && !chmod("uci", 0700));
    /* A rename opens the saved files that it replaces. */
    static const char *const saved[] = {"config/ultimaker", "config/system", "config/network"};
    assert(!mkdir("config", 0700));
    for (size_t i = 0; i < 3; ++i) {
        FILE *config = fopen(saved[i], "w");
        assert(config && !fclose(config));
    }
    assert(!symlink("uci", "hostname") && !symlink("uci", "ip") && !symlink("uci", "awk"));
    strcpy(status_path, "status");
    create_pair_request();
    assert(pair_request_is_fresh());
    session_ms = 1000;
    sessions_left = count;
    char *args[] = {"deneb-dfsvc", NULL};
    assert(!deneb_connector_main(1, args));
    assert(!sessions_left && access("replaced", F_OK) && !pair_request_is_fresh());
    assert(connect_phase == 4);
}
