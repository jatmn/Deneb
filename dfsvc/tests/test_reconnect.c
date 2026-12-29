/* SPDX-License-Identifier: MPL-2.0 */
#include "../../common/tests/fixture_file.h"
#include <zmq.h>

static char g_test_status_file[256];
static bool g_fail_next_status_close = false;
static int g_status_close_count = 0;
static int g_long_poll_calls = 0;
static long g_last_poll_timeout = -1;
static volatile sig_atomic_t *g_stop_ptr = NULL;

static int test_fclose(FILE *fp)
{
#ifdef DENEB_IMAGE_STORAGE
    struct stat closing;
    bool status_report = g_test_status_file[0] && !fstat(fileno(fp), &closing) && fixture_at(&closing, g_test_status_file);
#endif
    int rc = fclose(fp);
#ifdef DENEB_IMAGE_STORAGE
    /* A reader that sees a connected report from a running connector must
     * also find it locked. The report is flushed by this close. */
    if (status_report && !rc) {
        int fd = checked_fd(open(g_test_status_file, O_RDONLY));
        FIXTURE_OUTPUT(char text[32] = "", read(fd, text, sizeof(text) - 1) >= 0);
        EXPECT_WHEN(!strcmp(text, "state=connected\n"), flock(fd, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK);
        assert(!close(fd));
    }
#endif
    if (!g_test_status_file[0])
        return rc;
    g_status_close_count++;
    if (!g_fail_next_status_close)
        return rc;
    DRIVE_VALUE(g_fail_next_status_close, false, AFTER_OK(truncate(g_test_status_file, 0), errno = ENOSPC));
    return EOF;
}

FIXTURE_READING(int test_zmq_poll(zmq_pollitem_t *items, int nitems, long timeout),
    if (g_stop_ptr) {
        COUNT_EVENT(g_long_poll_calls, DRIVE_PAIR(g_last_poll_timeout, timeout, *g_stop_ptr, 1, return 0));
    },
    zmq_poll(items, nitems, timeout))

#define DF_STATUS_FILE g_test_status_file
#define fclose test_fclose
#define zmq_poll test_zmq_poll
#define main deneb_connector_main
#include "../src/main.c"
#undef main
#undef zmq_poll
#undef fclose
#include "../../common/tests/fixture_fd.h"
#include "bridge_fixture.h"

static const char bridge[] = "deneb/df-bridge/123";

static void *delayed_disconnect(void *output)
{
    struct timespec delay = { .tv_nsec = 80000000L };
    nanosleep(&delay, NULL);
    publish_request(output, bridge, DISCONNECT_SERVICE "@execute|D1");
    return NULL;
}

/* Count writes independently from the file contents. A failed close
 * leaves an empty file and cannot satisfy a later cache hit. */
FIXTURE_SEQUENCE(void check_status_write(int state, const char *expected), expected,
    static int cached = -1,
    int before = g_status_close_count;
    EXPECT_AFTER(write_status_file(state, ""), g_status_close_count == before + (state != cached));
    EXPECT_FILE_TEXT(g_test_status_file, 128, expected);
    cached = *expected ? state : -1)

static void connect_report(bool fail_first)
{
    DRIVE_WHEN(fail_first, g_fail_next_status_close, true, check_status_write(DF_STATE_CONNECTED, ""));
    check_status_write(DF_STATE_CONNECTED, "state=connected\n");
}

FIXTURE_SEQUENCE(void reconnect_cycles(void *input, void *output), input && output,
    unsigned baseline = count_fd_entries(false),
    bool want = false, requested = false;
    for (int i = 0; i < 256; ++i) {
        char *cycle_bridge = fixture_text(48, "deneb/df-bridge/%d", 1000 + i);
        publish_request(output, cycle_bridge, CONNECT_SERVICE "@execute|D1");
        EXPECT_AFTER(wait_for_retry(input, input, 1, &want, &requested), want && requested);
        expect_reply(output, cycle_bridge);

        check_status_write(DF_STATE_RECONNECTING, "state=reconnecting\n");
        connect_report(i % 16 == 0);

        publish_request(output, cycle_bridge, DISCONNECT_SERVICE "@execute|D1");
        EXPECT_AFTER(wait_for_retry(input, input, 1, &want, &requested), !want && !requested);
        expect_reply(output, cycle_bridge);
        check_status_write(DF_STATE_DISCONNECTED, "state=disconnected\n");
        assert(count_fd_entries(false) == baseline);
    })

int main(void)
{
    /* The disconnect handler calls UCI by name. Never run the host's UCI. */
    AFTER_OK(setenv("PATH", "/dev/null", 1), alarm(30));
    void *ctx = zmq_ctx_new();
    void *input = zmq_socket(ctx, ZMQ_PAIR);
    void *output = zmq_socket(ctx, ZMQ_PAIR);
    EXPECT_RESULT(zmq_bind(input, "inproc://deneb-retry"), 0, zmq_connect(output, "inproc://deneb-retry") == 0);
    FIXTURE_RESULT(int timeout, 1000, zmq_setsockopt(output, ZMQ_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    bool want_connect = false;
    bool connect_requested = false;
    publish_request(output, bridge, "other::service");
    int64_t start = monotonic_ms();
    EXPECT_AFTER(wait_for_retry(input, input, 1, &want_connect, &connect_requested), monotonic_ms() - start >= 1000);
    assert(!want_connect && !connect_requested);
    FIXTURE_OUTPUT(char data[32], zmq_recv(output, data, sizeof(data), ZMQ_DONTWAIT) < 0 && errno == EAGAIN);

    publish_request(output, bridge, CONNECT_SERVICE "@execute|D1");
    start = monotonic_ms();
    EXPECT_AFTER(wait_for_retry(input, input, 3, &want_connect, &connect_requested), monotonic_ms() - start < 2000);
    CHECK_THEN(want_connect && connect_requested, expect_reply(output, bridge));

    start = monotonic_ms();
    EXPECT_AFTER(wait_for_retry(input, input, 0, &want_connect, &connect_requested), monotonic_ms() - start < 100);

    /* Bounded retry polling must cap each zmq_poll slice at <= 1000 ms and
     * observe g_stop on the test thread without waiting the full 30 s. */
    {
        g_stop = 0;
        g_stop_ptr = &g_stop;
        SAMPLE_PAIR(g_long_poll_calls, 0, g_last_poll_timeout, -1);
        DRIVE_VALUE(start, monotonic_ms(), wait_for_retry(input, input, 30, &want_connect, &connect_requested));
        int64_t elapsed = monotonic_ms() - start;
        g_stop_ptr = NULL;
        g_stop = 0;
        EXPECT_RESULT(g_long_poll_calls, 1, g_last_poll_timeout > 0 && g_last_poll_timeout <= 1000);
        assert(elapsed < 500);
    }

    /* Connected loop deadline calculation, idle wait, and ZMQ command wakeup. */
    assert(next_connected_wait_ms(1000, 6000, 11000, 1000, DF_STATE_CONNECTED, 1000) == 5000);
    assert(next_connected_wait_ms(1000, 6000, 3500, 1000, DF_STATE_CONNECTED, 1000) == 2500);
    FIXTURE_SOCKET_PAIR(sv, SOCK_STREAM);
    ws_client_t idle_ws = {0};
    mbedtls_ssl_init(&idle_ws.ssl);
    idle_ws.net.fd = sv[0];

    /* With neither WS data nor ZMQ commands, wait must actually block until timeout. */
    start = monotonic_ms();
    connect_requested = false;
    EXPECT_RESULT(ws_wait_readable_or_command(&idle_ws, input, input, 150,
            &want_connect, &connect_requested), 0, monotonic_ms() - start >= 100);

    /* Publish DISCONNECT_SERVICE while blocked to prove ZMQ wakes the poll. */
    {
        pthread_t pub_tid;
        AFTER_OK(pthread_create(&pub_tid, NULL, delayed_disconnect, output), start = monotonic_ms());
        CHECK_RETURN(ws_wait_readable_or_command(&idle_ws, input, input, 5000, &want_connect, &connect_requested), ==, 0);
        int64_t elapsed = monotonic_ms() - start;
        EXPECT_RESULT(pthread_join(pub_tid, NULL), 0, elapsed >= 50 && elapsed < 1000);
    }
    CHECK_THEN(!want_connect && !connect_requested, expect_reply(output, bridge));

    /* A replacement session wins when the socket and a command are both ready.
     * Unrelated traffic must not starve the readable socket. */
    DRIVE_VALUE(want_connect, true, assert(write(sv[1], "x", 1) == 1));
    EXPECT_AFTER(publish_request(output, bridge, CONNECT_SERVICE "@execute|D1"),
        ws_wait_readable_or_command(&idle_ws, input, input, 500, &want_connect, &connect_requested) == 0);
    CHECK_THEN(want_connect && connect_requested, expect_reply(output, bridge));
    connect_requested = false;
    EXPECT_AFTER(publish_request(output, bridge, "other::service"),
        ws_wait_readable_or_command(&idle_ws, input, input, 500, &want_connect, &connect_requested) == 1);
    EXPECT_FLAG(want_connect && !connect_requested, true, read(sv[0], data, 1) == 1);

    /* The HTTP upgrade can also leave the first frame in the client buffer. */
    EXPECT_AFTER(idle_ws.upgrade_tail_len = 2,
        ws_wait_readable_or_command(&idle_ws, input, input, 500, &want_connect, &connect_requested) == 1);
    EXPECT_AFTER(publish_request(output, bridge, DISCONNECT_SERVICE "@execute|D1"),
        ws_wait_readable_or_command(&idle_ws, input, input, 500, &want_connect, &connect_requested) == 0);
    CHECK_THEN(!want_connect && !connect_requested, expect_reply(output, bridge));

    mbedtls_ssl_free(&idle_ws.ssl);
    close_fixture_pair(sv);

    /* Failed status-file write must not be cached; subsequent publish must retry. */
    {
        char *directory = fixture_dir("./df-status");
        fixture_format(g_test_status_file, "%s/status", directory);
        g_status_close_count = 0;

        check_status_write(DF_STATE_DISCONNECTED, "state=disconnected\n");
        connect_report(true);

        /* Unchanged state after a successful write must skip rewriting. */
        check_status_write(DF_STATE_CONNECTED, "state=connected\n");

#ifdef DENEB_IMAGE_STORAGE
        /* The live link survives cached publications but drops at the
         * transition even when a reader still has the old inode open. */
        int report = open(DF_STATUS_FILE, O_RDONLY);
        assert(report >= 0 && flock(report, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK);
        check_status_write(DF_STATE_RECONNECTING, "state=reconnecting\n");
        assert(!flock(report, LOCK_SH | LOCK_NB) && !close(report));
#endif
        reconnect_cycles(input, output);
        CHECK_THEN(!unlink(g_test_status_file) && !rmdir(directory), g_test_status_file[0] = '\0');
    }

    zmq_close(output);
    zmq_close(input);
    zmq_ctx_term(ctx);
    alarm(0);
}
