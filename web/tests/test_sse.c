/* SPDX-License-Identifier: MPL-2.0 */
#define main deneb_api_main
#include "../src/main.c"
#undef main
#include "../../common/tests/fixture_host.h"

static char status_event[1200];
static uint64_t status_revision = 1;
static int snapshot_requests;
static printer_state_t printer_state;
static bool poll_result;
static unsigned status_polls;

COUNTED_RESPONSE(bool, backend_zmq_poll, (void), status_polls, poll_result)

STUB_RESPONSE(const printer_state_t *, backend_zmq_get_state, (void), &printer_state)

int api_print_job_prepare_upload(const char *boundary, const char *upload_path,
                                 api_print_upload_t *upload STUB_UNUSED, http_response_t *resp STUB_UNUSED,
                                 const atomic_bool *cancelled)
{
    EXPECT_STRING(boundary, "status-fixture", strcmp(upload_path, UPLOAD_FD_PREFIX "17") == 0);
    return FIXTURE_REPLY(!atomic_load(cancelled), 0);
}

OUTPUT_RESPONSE(upload_result_t, api_print_job_commit_upload,
    (api_print_upload_t *upload STUB_UNUSED, http_response_t *resp),
    resp->status_code, 200, UPLOAD_ALREADY_QUEUED)

void api_print_job_release_upload(const api_print_upload_t *upload STUB_UNUSED)
{
}

int api_http_serialize_headers(const http_response_t *resp, char *dest, size_t size)
{
    assert(resp->status_code == 200);
    return snprintf(dest, size, "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
}

static void test_upload_status_pending(void)
{
    for (int ready = 0; ready < 2; ready++) {
        FIXTURE_SOCKET_PAIR(peer, SOCK_STREAM);
        uploads[0] = (upload_t){ .client_fd = peer[0], .temp_fd = -1,
                                 .request = calloc(1, sizeof(upload_request_t)) };
        assert(uploads[0].request);
        preparation.upload = &uploads[0];
        preparation.prepared = 1;
        EXPECT_AFTER(poll_result = ready != 0, collect_print_upload(!poll_result) == poll_result);
        assert(!preparation.upload);
        assert(close(peer[1]) == 0);
    }
    assert(status_polls == 2);

    uploads[0] = (upload_t){ .client_fd = -1, .temp_fd = -1,
                             .request = calloc(1, sizeof(upload_request_t)) };
    assert(uploads[0].request);
    preparation.upload = &uploads[0];
    EXPECT_AFTER(preparation.prepared = 0, collect_print_upload(true));
    assert(!preparation.upload && status_polls == 2);
}

static void test_event_wait(void)
{
    FIXTURE_RESULT(const uint64_t now, (uint64_t)UINT32_MAX + 1, next_wait_ms(now, -1) == -1);

    SAMPLE_FIELDS(printer_state, connected, true, last_update_ms, (uint32_t)(now - 100));
    assert(next_wait_ms(now, 1) == DENEB_STATUS_STALE_MS - 100);
    upload_request_t request = { .multipart_boundary = "status-fixture",
                                 .upload_path = UPLOAD_FD_PREFIX "17" };
    uploads[0].request = &request;
    EXPECT_AFTER(uploads[0].last_progress_ms = now - UPLOAD_IDLE_TIMEOUT_MS + 350, next_wait_ms(now, 1) == 350);
    EXPECT_INPUT(sse_client_count, 1, sse_last_push_ms = now - 50, next_wait_ms(now, 1) == SSE_PUSH_INTERVAL_MS - 50);
    EXPECT_AFTER(sse_client_count = 0, next_wait_ms(now + 350, 1) == 0);

    EXPECT_AFTER(uploads[0].preparation_order = 1, next_wait_ms(now, -1) == -1);
    FIXTURE_RESULT(int fd, eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK), fd >= 0 && watch_fd(fd) == 0);
    atomic_store(&wake_fd, fd);
    preparation.upload = &uploads[0];
    assert(pthread_create(&preparation.thread, NULL, prepare_print_upload, NULL) == 0);
    FIXTURE_OUTPUT(struct epoll_event ready, epoll_wait(epoll_fd, &ready, 1, 2000) == 1 && ready.data.fd == fd);
    FIXTURE_OUTPUT(uint64_t notification, read(fd, &notification, sizeof(notification)) == sizeof(notification));
    assert(pthread_join(preparation.thread, NULL) == 0 && preparation.prepared);

    EXPECT_AFTER(signal_handler(SIGTERM), !running && epoll_wait(epoll_fd, &ready, 1, 0) == 1 && ready.data.fd == fd);
    assert(close(atomic_exchange(&wake_fd, -1)) == 0);
    running = true;
    preparation.upload = NULL;
    uploads[0] = (upload_t){0};
    printer_state = (printer_state_t){0};
    sse_last_push_ms = 0;
}

static void test_http_wait(void)
{
    int peers[MAX_PENDING_HTTP][2];
    const uint64_t now = (uint64_t)UINT32_MAX + 1;
    for (int i = 0; i < MAX_PENDING_HTTP; ++i) {
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, peers[i]) == 0);
        FIXTURE_RESULT(pending_http_t *slot, wait_for_http(peers[i][0]), slot);
        slot->since_ms = now - HTTP_WAIT_TIMEOUT_MS + (i % 2 ? 50 : 100);
    }
    assert(!wait_for_http(-1));
    /* A ninth real connection gets a bounded response without a new slot. */
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    /* On Linux this length requests autobind. Use the generated abstract
     * address and its exact length for the connecting peer. */
    socklen_t len = sizeof(sa_family_t);
    listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listen_fd >= 0 && bind(listen_fd, (struct sockaddr *)&addr, len) == 0);
    EXPECT_AFTER(len = sizeof(addr), getsockname(listen_fd, (struct sockaddr *)&addr, &len) == 0);
    EXPECT_FLAG(len > sizeof(sa_family_t) + 1 && len <= sizeof(addr), true, addr.sun_path[0] == '\0');
    assert(listen(listen_fd, 1) == 0);
    int extra = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
    CHECK_THEN(extra >= 0 && connect(extra, (struct sockaddr *)&addr, len) == 0, handle_accept());
    FIXTURE_OUTPUT(char response[128] = {0}, read(extra, response, sizeof(response) - 1) > 0);
    assert(!strcmp(response, "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"));
    CHECK_THEN(read(extra, response, sizeof(response)) == 0, close(extra));
    AFTER_OK(close(listen_fd), EXPECT_AFTER(listen_fd = -1, next_wait_ms(now, -1) == 50));
    EXPECT_AFTER(expire_http(now + 49), waiting_count == MAX_PENDING_HTTP);
    EXPECT_AFTER(expire_http(now + 50), waiting_count == MAX_PENDING_HTTP / 2);
    assert(next_wait_ms(now + 50, -1) == 50);
    EXPECT_AFTER(expire_http(now + 100), !waiting_count && next_wait_ms(now + 100, -1) == -1);
    for (int i = 0; i < MAX_PENDING_HTTP; ++i) {
        CHECK_THEN(fcntl(peers[i][0], F_GETFD) == -1 && errno == EBADF, close(peers[i][1]));
    }
}

const char *backend_zmq_get_status_event(size_t *len, uint64_t *revision)
{
    snapshot_requests++;
    if (!status_event[0]) return NULL;
    SAMPLE_INPUTS(*len, strlen(status_event), *revision, status_revision);
    return status_event;
}

static void assert_event(int fd, const char *expected)
{
    char received[sizeof(status_event)];
    size_t length = strlen(expected);
    assert(recv(fd, received, length, MSG_WAITALL | MSG_DONTWAIT) == (ssize_t)length);
    assert(memcmp(received, expected, length) == 0);
}

static void assert_quiet(int fd)
{
    FIXTURE_OUTPUT(char byte, recv(fd, &byte, 1, MSG_DONTWAIT) < 0 && errno == EAGAIN);
}

int main(void)
{
    int peers[MAX_SSE_CLIENTS + 1][2];
    epoll_fd = checked_fd(epoll_create1(0));
    signal(SIGPIPE, SIG_IGN);
    test_event_wait();
    test_http_wait();
    test_upload_status_pending();
    uint64_t now = monotonic_ms();
    EXPECT_AFTER(sse_push_status(now), snapshot_requests == 0);
    assert(snprintf(status_event, sizeof(status_event), "data: {\"filename\":\"%1100s\"}\n\n", "changed") > 1056);

    for (int i = 0; i <= MAX_SSE_CLIENTS; ++i) {
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, peers[i]) == 0);
        struct epoll_event ev = {.events = EPOLLIN, .data.fd = peers[i][0]};
        assert(epoll_ctl(epoll_fd, EPOLL_CTL_ADD, peers[i][0], &ev) == 0);
        sse_register_client(peers[i][0], i ? status_revision : status_revision - 1);
    }
    assert(sse_client_count == MAX_SSE_CLIENTS);
    /* An over-capacity connection must have no unowned server descriptor. */
    CHECK_THEN(fcntl(peers[MAX_SSE_CLIENTS][0], F_GETFD) == -1 && errno == EBADF, close(peers[MAX_SSE_CLIENTS][1]));

    EXPECT_INPUT(now, monotonic_ms(), sse_push_status(now), snapshot_requests == 1);
    assert_event(peers[0][1], status_event);
    for (int i = 1; i < MAX_SSE_CLIENTS; ++i)
        assert_quiet(peers[i][1]); /* These peers already received the initial revision. */

    ++status_revision;
    EXPECT_AFTER(sse_push_status(now + SSE_PUSH_INTERVAL_MS - 1), snapshot_requests == 1);
    for (int i = 0; i < MAX_SSE_CLIENTS; ++i)
        assert_quiet(peers[i][1]);

    AFTER_DELAY(now, SSE_PUSH_INTERVAL_MS, EXPECT_AFTER(sse_push_status(now), snapshot_requests == 2));
    for (int i = 0; i < MAX_SSE_CLIENTS; ++i)
        assert_event(peers[i][1], status_event);

    AFTER_DELAY(now, SSE_PUSH_INTERVAL_MS, sse_push_status(now));
    for (int i = 0; i < MAX_SSE_CLIENTS; ++i)
        assert_quiet(peers[i][1]);
    AFTER_DELAY(now, SSE_KEEPALIVE_MS, sse_push_status(now));
    for (int i = 0; i < MAX_SSE_CLIENTS; ++i)
        assert_event(peers[i][1], "event: ping\ndata: 1\n\n");

    ++status_revision;
    for (int i = 0; i < MAX_SSE_CLIENTS; ++i)
        close(peers[i][1]);
    AFTER_DELAY(now, SSE_PUSH_INTERVAL_MS, EXPECT_AFTER(sse_push_status(now), sse_client_count == 0));
    EXPECT_RANGE(int, i, 0, MAX_SSE_CLIENTS, fcntl(peers[i][0], F_GETFD) == -1 && errno == EBADF);
    /* A client that stops reading cannot retain a slot or a partial event. */
    FIXTURE_SOCKET_PAIR(slow, SOCK_STREAM);
    sse_register_client(slow[0], status_revision);
    char fill[4096] = {0};
    while (write(slow[0], fill, sizeof(fill)) > 0) {}
    CHECK_THEN(errno == EAGAIN || errno == EWOULDBLOCK, ++status_revision);
    EXPECT_AFTER(sse_push_status(now + SSE_PUSH_INTERVAL_MS), sse_client_count == 0);
    CHECK_THEN(fcntl(slow[0], F_GETFD) == -1 && errno == EBADF, close(slow[1]));

    /* A failed snapshot cannot extend a dashboard's last good reading. */
    FIXTURE_SOCKET_PAIR(stale, SOCK_STREAM);
    sse_register_client(stale[0], status_revision);
    status_event[0] = '\0';
    EXPECT_AFTER(sse_push_status(now + SSE_PUSH_INTERVAL_MS + SSE_KEEPALIVE_MS), sse_client_count == 0);
    CHECK_THEN(recv(stale[1], fill, 1, MSG_DONTWAIT) == 0, close(stale[1]));

    /* A long TMPDIR could truncate both the filename and its unique suffix. */
    char *dir = fixture_dir("sse");
    FIXTURE_LINE(path, sizeof(((struct sockaddr_un *)0)->sun_path), "%s/api.sock", dir);
    FIXTURE_SUFFIX(lock, path, ".lock");
    FIXTURE_RESULT(int owner, checked_fd(create_listen_socket_at(path)), create_listen_socket_at(path) < 0);
    EXPECT_PATH_INFO(path, st, S_ISSOCK(st.st_mode));
    CLOSE_FIXTURE_FDS(owner, owner_lock_fd);
    CLEAN_PATHS({unlink, path}, {unlink, lock}, {rmdir, dir});
    assert(!close(epoll_fd));
    return 0;
}
