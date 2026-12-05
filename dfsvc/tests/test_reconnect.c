/* SPDX-License-Identifier: MPL-2.0 */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>
#include <zmq.h>

static char g_test_status_file[256];
static bool g_fail_next_status_close = false;
static int g_status_close_count = 0;
static bool g_stop_on_long_poll = false;
static int g_long_poll_calls = 0;
static long g_last_poll_timeout = -1;
static volatile sig_atomic_t *g_stop_ptr = NULL;

static int test_fclose(FILE *fp)
{
    int rc = fclose(fp);
    if (g_test_status_file[0]) {
        g_status_close_count++;
        if (g_fail_next_status_close) {
            g_fail_next_status_close = false;
            (void)truncate(g_test_status_file, 0);
            errno = ENOSPC;
            return EOF;
        }
    }
    return rc;
}

static int test_zmq_poll(zmq_pollitem_t *items, int nitems, long timeout)
{
    if (g_stop_on_long_poll) {
        g_long_poll_calls++;
        g_last_poll_timeout = timeout;
        if (g_stop_ptr)
            *g_stop_ptr = 1;
        return 0;
    }
    return zmq_poll(items, nitems, timeout);
}

#define DF_STATUS_FILE g_test_status_file
#define fclose test_fclose
#define zmq_poll test_zmq_poll
#define main deneb_connector_main
#include "../src/main.c"
#undef main
#undef zmq_poll
#undef fclose
#include <assert.h>

static void publish_request(void *socket, const char *source, const char *target)
{
    mp_buf_t key = {0};
    assert(mp_put_u8(&key, 0x83) == 0);
    assert(mp_put_str(&key, "action") == 0);
    assert(mp_put_str(&key, "rpc-request") == 0);
    assert(mp_put_str(&key, "source") == 0);
    assert(mp_put_str(&key, source) == 0);
    assert(mp_put_str(&key, "target") == 0);
    /* The Web bridge uses a str8 header for connector service names. */
    size_t target_len = strlen(target);
    assert(target_len <= UINT8_MAX);
    assert(mp_put_u8(&key, 0xd9) == 0);
    assert(mp_put_u8(&key, (uint8_t)target_len) == 0);
    assert(mp_write(&key, target, target_len) == 0);
    assert(zmq_send(socket, key.buf, key.len, ZMQ_SNDMORE) == (int)key.len);
    assert(zmq_send(socket, "", 0, 0) == 0);
    free(key.buf);
}

typedef struct {
    void *socket;
    const char *source;
    const char *target;
    int delay_ms;
} delayed_publish_t;

static void *delayed_publish_thread(void *arg)
{
    delayed_publish_t *ctx = (delayed_publish_t *)arg;
    struct timespec ts = { ctx->delay_ms / 1000, (ctx->delay_ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
    publish_request(ctx->socket, ctx->source, ctx->target);
    return NULL;
}

static void read_status_contents(char *buf, size_t buf_sz)
{
    FILE *fp = fopen(g_test_status_file, "rb");
    assert(fp != NULL);
    size_t n = fread(buf, 1, buf_sz - 1, fp);
    buf[n] = '\0';
    assert(fclose(fp) == 0);
}

int main(void)
{
    void *ctx = zmq_ctx_new();
    void *input = zmq_socket(ctx, ZMQ_PAIR);
    void *output = zmq_socket(ctx, ZMQ_PAIR);
    assert(zmq_bind(input, "inproc://deneb-retry") == 0);
    assert(zmq_connect(output, "inproc://deneb-retry") == 0);
    int timeout = 1000;
    assert(zmq_setsockopt(output, ZMQ_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    bool want_connect = false;
    bool connect_requested = false;
    const char *bridge = "deneb/df-bridge/123";
    publish_request(output, bridge, "other::service");
    int64_t start = monotonic_ms();
    wait_for_retry(input, input, 1, &want_connect, &connect_requested);
    assert(monotonic_ms() - start >= 1000);
    assert(!want_connect && !connect_requested);
    char data[32];
    assert(zmq_recv(output, data, sizeof(data), ZMQ_DONTWAIT) < 0 && errno == EAGAIN);

    publish_request(output, bridge, CONNECT_SERVICE "@execute|D1");
    start = monotonic_ms();
    wait_for_retry(input, input, 3, &want_connect, &connect_requested);
    assert(monotonic_ms() - start < 2000);
    assert(want_connect && connect_requested);
    zmq_msg_t reply;
    assert(zmq_msg_init(&reply) == 0);
    assert(zmq_msg_recv(&reply, output, 0) > 0 && zmq_msg_more(&reply));
    char action[32] = "", source[128] = "", target[160] = "";
    assert(read_key_parts(&reply, action, sizeof(action), source, sizeof(source),
                          target, sizeof(target)) == 0);
    assert(strcmp(action, "rpc-reply") == 0);
    assert(strcmp(source, SOURCE) == 0);
    assert(strcmp(target, "deneb/df-bridge/123/rpc@reply|D1") == 0);
    zmq_msg_close(&reply);
    assert(zmq_recv(output, data, sizeof(data), 0) == 11);
    assert(memcmp(data, "\x81\xa8" "accepted\xc3", 11) == 0);

    start = monotonic_ms();
    wait_for_retry(input, input, 0, &want_connect, &connect_requested);
    assert(monotonic_ms() - start < 100);

    /* Bounded retry polling must cap each zmq_poll slice at <= 1000 ms and
     * observe g_stop on the test thread without waiting the full 30 s. */
    {
        g_stop = 0;
        g_stop_ptr = &g_stop;
        g_long_poll_calls = 0;
        g_last_poll_timeout = -1;
        g_stop_on_long_poll = true;
        start = monotonic_ms();
        wait_for_retry(input, input, 30, &want_connect, &connect_requested);
        int64_t elapsed = monotonic_ms() - start;
        g_stop_on_long_poll = false;
        g_stop_ptr = NULL;
        g_stop = 0;
        assert(g_long_poll_calls == 1);
        assert(g_last_poll_timeout > 0 && g_last_poll_timeout <= 1000);
        assert(elapsed < 500);
    }

    /* Connected loop deadline calculation, idle wait, and ZMQ command wakeup. */
    assert(next_connected_wait_ms(1000, 6000, 11000, 1000, DF_STATE_CONNECTED, 1000) == 5000);
    assert(next_connected_wait_ms(1000, 6000, 3500, 1000, DF_STATE_CONNECTED, 1000) == 2500);
    int sv[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    ws_client_t idle_ws;
    memset(&idle_ws, 0, sizeof(idle_ws));
    mbedtls_ssl_init(&idle_ws.ssl);
    idle_ws.net.fd = sv[0];

    /* With neither WS data nor ZMQ commands, wait must actually block until timeout. */
    start = monotonic_ms();
    assert(ws_wait_readable_or_command(&idle_ws, input, 150) == 0);
    assert(monotonic_ms() - start >= 100);

    /* Publish DISCONNECT_SERVICE while blocked to prove ZMQ wakes the poll. */
    {
        pthread_t pub_tid;
        delayed_publish_t pub_ctx = {
            .socket = output,
            .source = bridge,
            .target = DISCONNECT_SERVICE "@execute|D1",
            .delay_ms = 80,
        };
        assert(pthread_create(&pub_tid, NULL, delayed_publish_thread, &pub_ctx) == 0);
        start = monotonic_ms();
        assert(ws_wait_readable_or_command(&idle_ws, input, 5000) == 0);
        int64_t elapsed = monotonic_ms() - start;
        assert(pthread_join(pub_tid, NULL) == 0);
        assert(elapsed >= 50 && elapsed < 1000);
    }
    assert(poll_connector_commands(input, input, &want_connect, &connect_requested));
    assert(!want_connect);

    /* WebSocket readability must return 1. */
    assert(write(sv[1], "x", 1) == 1);
    assert(ws_wait_readable_or_command(&idle_ws, input, 500) == 1);
    assert(read(sv[0], data, 1) == 1);

    mbedtls_ssl_free(&idle_ws.ssl);
    close(sv[0]);
    close(sv[1]);

    /* Failed status-file write must not be cached; subsequent publish must retry. */
    {
        char status_buf[128];
        snprintf(g_test_status_file, sizeof(g_test_status_file),
                 "/tmp/deneb-df-status-test-%d", (int)getpid());
        unlink(g_test_status_file);
        g_status_close_count = 0;

        write_status_file(DF_STATE_DISCONNECTED, "");
        assert(g_status_close_count == 1);
        read_status_contents(status_buf, sizeof(status_buf));
        assert(strcmp(status_buf, "state=disconnected\n") == 0);

        g_fail_next_status_close = true;
        write_status_file(DF_STATE_CONNECTED, "");
        assert(g_status_close_count == 2);
        read_status_contents(status_buf, sizeof(status_buf));
        assert(status_buf[0] == '\0');

        /* Retry for the same state must actually rewrite after the failed close. */
        write_status_file(DF_STATE_CONNECTED, "");
        assert(g_status_close_count == 3);
        read_status_contents(status_buf, sizeof(status_buf));
        assert(strcmp(status_buf, "state=connected\n") == 0);

        /* Unchanged state after a successful write must skip rewriting. */
        write_status_file(DF_STATE_CONNECTED, "");
        assert(g_status_close_count == 3);

        unlink(g_test_status_file);
        g_test_status_file[0] = '\0';
    }

    zmq_close(output);
    zmq_close(input);
    zmq_ctx_term(ctx);
    return 0;
}
