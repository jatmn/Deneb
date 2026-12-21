/* SPDX-License-Identifier: MPL-2.0 */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/stat.h>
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
#ifdef DENEB_IMAGE_STORAGE
    struct stat closing, report;
    bool status_report = g_test_status_file[0] && !fstat(fileno(fp), &closing) &&
                         !stat(g_test_status_file, &report) &&
                         closing.st_dev == report.st_dev && closing.st_ino == report.st_ino;
#endif
    int rc = fclose(fp);
#ifdef DENEB_IMAGE_STORAGE
    /* A reader that sees a connected report from a running connector must
     * also find it locked. The report is flushed by this close. */
    char text[32] = "";
    int fd = status_report && !rc ? open(g_test_status_file, O_RDONLY) : -1;
    if (fd >= 0) {
        assert(read(fd, text, sizeof(text) - 1) >= 0);
        if (!strcmp(text, "state=connected\n"))
            assert(flock(fd, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK);
        assert(!close(fd));
    }
#endif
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
#include "open_descriptors.h"
#include "bridge_fixture.h"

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

static void reconnect_cycles(void *input, void *output)
{
    unsigned baseline = open_descriptors();
    bool want = false, requested = false;
    char status[128];
    for (int i = 0; i < 256; ++i) {
        char bridge[48];
        snprintf(bridge, sizeof(bridge), "deneb/df-bridge/%d", 1000 + i);
        publish_request(output, bridge, CONNECT_SERVICE "@execute|D1");
        wait_for_retry(input, input, 1, &want, &requested);
        assert(want && requested);
        expect_reply(output, bridge);

        write_status_file(DF_STATE_RECONNECTING, "");
        read_status_contents(status, sizeof(status));
        assert(!strcmp(status, "state=reconnecting\n"));
        if (!(i % 16)) {
            g_fail_next_status_close = true;
            write_status_file(DF_STATE_CONNECTED, "");
            read_status_contents(status, sizeof(status));
            assert(!status[0]);
        }
        write_status_file(DF_STATE_CONNECTED, "");
        read_status_contents(status, sizeof(status));
        assert(!strcmp(status, "state=connected\n"));

        publish_request(output, bridge, DISCONNECT_SERVICE "@execute|D1");
        wait_for_retry(input, input, 1, &want, &requested);
        assert(!want && !requested);
        expect_reply(output, bridge);
        write_status_file(DF_STATE_DISCONNECTED, "");
        read_status_contents(status, sizeof(status));
        assert(!strcmp(status, "state=disconnected\n"));
        assert(open_descriptors() == baseline);
    }
}

int main(void)
{
    /* The disconnect handler calls UCI by name. Never run the host's UCI. */
    assert(!setenv("PATH", "/dev/null", 1));
    alarm(30);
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
    expect_reply(output, bridge);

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
    connect_requested = false;
    assert(ws_wait_readable_or_command(&idle_ws, input, input, 150,
                                       &want_connect, &connect_requested) == 0);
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
        assert(ws_wait_readable_or_command(&idle_ws, input, input, 5000,
                                           &want_connect, &connect_requested) == 0);
        int64_t elapsed = monotonic_ms() - start;
        assert(pthread_join(pub_tid, NULL) == 0);
        assert(elapsed >= 50 && elapsed < 1000);
    }
    assert(!want_connect && !connect_requested);
    expect_reply(output, bridge);

    /* A replacement session wins when the socket and a command are both ready.
     * Unrelated traffic must not starve the readable socket. */
    want_connect = true;
    assert(write(sv[1], "x", 1) == 1);
    publish_request(output, bridge, CONNECT_SERVICE "@execute|D1");
    assert(ws_wait_readable_or_command(&idle_ws, input, input, 500,
                                       &want_connect, &connect_requested) == 0);
    assert(want_connect && connect_requested);
    expect_reply(output, bridge);
    connect_requested = false;
    publish_request(output, bridge, "other::service");
    assert(ws_wait_readable_or_command(&idle_ws, input, input, 500,
                                       &want_connect, &connect_requested) == 1);
    assert(want_connect && !connect_requested);
    assert(read(sv[0], data, 1) == 1);

    /* The HTTP upgrade can also leave the first frame in the client buffer. */
    idle_ws.upgrade_tail_len = 2;
    assert(ws_wait_readable_or_command(&idle_ws, input, input, 500,
                                       &want_connect, &connect_requested) == 1);
    publish_request(output, bridge, DISCONNECT_SERVICE "@execute|D1");
    assert(ws_wait_readable_or_command(&idle_ws, input, input, 500,
                                       &want_connect, &connect_requested) == 0);
    assert(!want_connect && !connect_requested);
    expect_reply(output, bridge);

    mbedtls_ssl_free(&idle_ws.ssl);
    close(sv[0]);
    close(sv[1]);

    /* Failed status-file write must not be cached; subsequent publish must retry. */
    {
        char status_buf[128];
        char directory[] = "./df-status-XXXXXX";
        assert(mkdtemp(directory));
        snprintf(g_test_status_file, sizeof(g_test_status_file), "%s/status", directory);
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

#ifdef DENEB_IMAGE_STORAGE
        /* The live link survives cached publications but drops at the
         * transition even when a reader still has the old inode open. */
        int report = open(DF_STATUS_FILE, O_RDONLY);
        assert(report >= 0 && flock(report, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK);
        write_status_file(DF_STATE_RECONNECTING, "");
        assert(!flock(report, LOCK_SH | LOCK_NB) && !close(report));
#endif
        reconnect_cycles(input, output);
        assert(!unlink(g_test_status_file) && !rmdir(directory));
        g_test_status_file[0] = '\0';
    }

    zmq_close(output);
    zmq_close(input);
    zmq_ctx_term(ctx);
    alarm(0);
    return 0;
}
