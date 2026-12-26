/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Deneb API Server - main entry point.
 * Implements UltiMaker REST API v1 over Unix domain socket.
 */

#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <pthread.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/statvfs.h>
#if !defined(_WIN32)
#include <syslog.h>
#endif

#include "api_http.h"
#include "api_auth.h"
#include "api_cluster.h"
#include "api_multipart.h"
#include "api_print_job.h"
#include "backend_zmq.h"
#include "df_bridge.h"
#include "web_pairing.h"
#ifdef DENEB_IMAGE_ADMIN
#include "api_admin.h"
#endif
#include "print_string.h"
#ifdef DENEB_IMAGE_STORAGE
#include "sd_card.h"
#endif

#ifndef DENEB_API_SOCKET_PATH
#define DENEB_API_SOCKET_PATH "/var/run/deneb-api.sock"
#endif
#define MAX_EVENTS      16
#define MAX_SSE_CLIENTS 4
#define SSE_PUSH_INTERVAL_MS 250
/* After a client FIN, lighttpd may need another downstream write to
 * distinguish a half-close from a browser that closed its stream. */
#define SSE_KEEPALIVE_MS 500
#define MAX_PENDING_UPLOADS 8 /* The packaged proxy accepts eight clients. */
#define UPLOAD_IDLE_TIMEOUT_MS 30000
#define MAX_PENDING_HTTP 8
#define HTTP_RECEIVE_SIZE 8192
#ifndef HTTP_WAIT_TIMEOUT_MS
#define HTTP_WAIT_TIMEOUT_MS 30000
#endif
#define UPLOAD_FD_PREFIX "/proc/self/fd/"

/* The signal handler may run on the upload worker thread. */
_Static_assert(ATOMIC_BOOL_LOCK_FREE == 2, "Signal flag must be lock-free");
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "Signal wake descriptor must be lock-free");
static atomic_bool running = 1;
static atomic_int wake_fd = -1;
static int listen_fd = -1;
static int epoll_fd = -1;
static int owner_lock_fd = -1;

/* SSE client tracking */
static struct {
    int fd;
    uint64_t revision;
    uint64_t last_write_ms;
} sse_clients[MAX_SSE_CLIENTS];
static int sse_client_count = 0;
static uint64_t sse_last_push_ms = 0;

typedef struct {
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t storage;
#endif
    char path[HTTP_MAX_PATH];
    char authorization[HTTP_AUTHORIZATION_SIZE];
#ifdef DENEB_IMAGE_ADMIN
    int image_https;
    char upload_key[UPLOAD_KEY_LEN + 1];
    char selection[sizeof(((http_response_t *)0)->file_request)];
#endif
    char upload_path[sizeof(UPLOAD_FD_PREFIX "2147483647")];
    char multipart_boundary[HTTP_MULTIPART_BOUNDARY_SIZE];
    int content_length;
    int upload_size;
    int body_prefix_len;
} upload_request_t;

_Static_assert(sizeof(((upload_request_t *)0)->upload_path) <= sizeof(((http_request_t *)0)->upload_path),
               "Upload name must fit in the routed request");

typedef struct {
    int client_fd;
    int temp_fd;
    uint64_t last_progress_ms;
    uint64_t preparation_order;
    upload_request_t *request;
} upload_t;

static upload_t uploads[MAX_PENDING_UPLOADS];
static uint64_t next_preparation_order;
static struct {
    upload_t *upload;
    pthread_t thread;
    atomic_bool cancelled, done;
    int prepared;
#ifdef DENEB_IMAGE_ADMIN
    upload_receipt_t receipt;
    upload_result_t result;
#endif
    api_print_upload_t files;
    http_response_t response;
} preparation;

#ifdef DENEB_IMAGE_ADMIN
/* One in-flight operation. The main loop owns all client descriptors.
 * A disconnected client cannot reclaim an action already authorized. */
static struct {
    int client_fd;
    bool active;
    atomic_bool done;
    pthread_t thread;
    http_response_t response;
} admin = { .client_fd = -1 };
#endif

typedef struct {
    char *body;
    size_t body_len;
    size_t body_written;
    size_t header_len;
    size_t header_written;
    int keep_alive;
    uint64_t sse_revision;
} response_write_t;

typedef struct {
    response_write_t output;
    char headers[];
} pending_response_t;

/* Only sockets waiting for a request or a blocked write live here.
 * Uploads and SSE own their sockets separately. A complete first read
 * uses the stack and allocates no receive buffer. */
typedef struct {
    int fd;
    uint64_t since_ms;
    char *fragment;
    size_t received;
    pending_response_t *response;
} pending_http_t;

static pending_http_t waiting[MAX_PENDING_HTTP];
static int waiting_count;

static void wake_event_loop(void)
{
    int fd = atomic_load(&wake_fd);
    if (fd < 0)
        return;
    int saved_errno = errno;
    uint64_t one = 1;
    while (write(fd, &one, sizeof(one)) < 0 && errno == EINTR) {}
    errno = saved_errno;
}

static void signal_handler(int sig)
{
    (void)sig;
    running = 0;
    wake_event_loop();
}

static int set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

enum write_result {
    WRITE_ERROR,
    WRITE_BLOCKED,
    WRITE_COMPLETE
};

static enum write_result write_progress(int fd, const char *data, size_t len, size_t *written)
{
    while (*written < len) {
        ssize_t nw = write(fd, data + *written, len - *written);
        if (nw < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return WRITE_BLOCKED;
            return WRITE_ERROR;
        }
        if (nw == 0) return WRITE_ERROR;
        *written += (size_t)nw;
    }
    return WRITE_COMPLETE;
}

static int write_all(int fd, const char *data, size_t len)
{
    size_t written = 0;
    return write_progress(fd, data, len, &written) == WRITE_COMPLETE ? 0 : -1;
}

static uint64_t monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int limit_wait(int wait, uint64_t elapsed, int interval)
{
    int remaining = elapsed >= (uint64_t)interval ? 0 : interval - (int)elapsed;
    return wait < 0 || remaining < wait ? remaining : wait;
}

static int next_wait_ms(uint64_t now_ms, int zmq_fd)
{
    int wait = -1;
    if (sse_client_count)
        wait = limit_wait(wait, now_ms - sse_last_push_ms, SSE_PUSH_INTERVAL_MS);
    if (zmq_fd >= 0) {
        const printer_state_t *state = backend_zmq_get_state();
        if (state->connected)
            wait = limit_wait(wait, (uint32_t)now_ms - state->last_update_ms,
                              DENEB_STATUS_STALE_MS);
    }
    for (int i = 0; i < waiting_count; i++)
        wait = limit_wait(wait, now_ms - waiting[i].since_ms, HTTP_WAIT_TIMEOUT_MS);
    for (int i = 0; i < MAX_PENDING_UPLOADS; i++) {
        if (uploads[i].request && !uploads[i].preparation_order)
            wait = limit_wait(wait, now_ms - uploads[i].last_progress_ms,
                              UPLOAD_IDLE_TIMEOUT_MS);
    }
    return wait;
}

static int watch_fd(int fd)
{
    struct epoll_event ev = { .events = EPOLLIN, .data.fd = fd };
    return epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &ev);
}

static int create_listen_socket_at(const char *path)
{
    char lock_path[sizeof(((struct sockaddr_un *)0)->sun_path) + 8];
    int length = snprintf(lock_path, sizeof(lock_path), "%s.lock", path);
    if (length < 0 || (size_t)length >= sizeof(lock_path))
        return -1;
    int lock_fd = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lock_fd < 0)
        return -1;
    if (flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
        close(lock_fd);
        return -1;
    }
    owner_lock_fd = lock_fd;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) { perror("socket"); return -1; }

    unlink(path);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(fd);
        return -1;
    }

#ifdef DENEB_IMAGE_ADMIN
    /* lighttpd and the API share an owner. Only that owner may assert
     * X-Deneb-HTTPS. Set permissions before accepting any connections. */
    const mode_t mode = 0600;
#else
    const mode_t mode = 0660;
#endif
    if (chmod(path, mode) < 0) {
        perror("chmod");
        close(fd);
        unlink(path);
        return -1;
    }
    if (listen(fd, 8) < 0) {
        perror("listen");
        close(fd);
        return -1;
    }

    set_nonblocking(fd);
    return fd;
}

/* Register a file descriptor as an SSE client */
static void sse_register_client(int fd, uint64_t revision)
{
    if (sse_client_count >= MAX_SSE_CLIENTS) {
        fprintf(stderr, "deneb-api: SSE client limit reached\n");
        epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, NULL);
        close(fd);
        return;
    }
    sse_clients[sse_client_count].fd = fd;
    sse_clients[sse_client_count].revision = revision;
    sse_clients[sse_client_count++].last_write_ms = monotonic_ms();
    set_nonblocking(fd);
    fprintf(stderr, "deneb-api: SSE client registered (fd=%d, total=%d)\n", fd, sse_client_count);
}

/* Remove a client from the SSE list */
static void sse_remove_client(int fd)
{
    for (int i = 0; i < sse_client_count; i++) {
        if (sse_clients[i].fd == fd) {
            sse_clients[i] = sse_clients[--sse_client_count];
            fprintf(stderr, "deneb-api: SSE client removed (fd=%d, total=%d)\n", fd, sse_client_count);
            return;
        }
    }
}

/* Push status update to all connected SSE clients */
static void sse_push_status(uint64_t now_ms)
{
    if (sse_client_count == 0 || now_ms - sse_last_push_ms < SSE_PUSH_INTERVAL_MS)
        return;
    sse_last_push_ms = now_ms;

    /* EventSource hides comments. A named event lets the dashboard detect
     * a silent link loss without sending or rendering another snapshot. */
    static const char keepalive[] = "event: ping\ndata: 1\n\n";
    size_t event_len;
    uint64_t revision;
    const char *event = backend_zmq_get_status_event(&event_len, &revision);

    for (int i = 0; i < sse_client_count; i++) {
        int fd = sse_clients[i].fd;
        bool changed = event && revision != sse_clients[i].revision;
        if (event && !changed && now_ms - sse_clients[i].last_write_ms < SSE_KEEPALIVE_MS)
            continue;

        const char *data = changed ? event : keepalive;
        size_t len = changed ? event_len : sizeof(keepalive) - 1;
        if (event && write(fd, data, len) == (ssize_t)len) {
            if (changed)
                sse_clients[i].revision = revision;
            sse_clients[i].last_write_ms = now_ms;
        } else {
            /* A missing snapshot or blocked write requires a reconnect.
             * A ping must never keep an unsendable status looking live. */
            epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, NULL);
            close(fd);
            sse_remove_client(fd);
            i--; /* re-check this index */
        }
    }
}

static pending_http_t *wait_for_http(int fd)
{
    if (waiting_count == MAX_PENDING_HTTP)
        return NULL;
    pending_http_t *slot = &waiting[waiting_count++];
    *slot = (pending_http_t){ .fd = fd, .since_ms = monotonic_ms() };
    return slot;
}

static pending_http_t *find_http(int fd)
{
    for (int i = 0; i < waiting_count; i++)
        if (waiting[i].fd == fd)
            return &waiting[i];
    return NULL;
}

static void release_http(pending_http_t *slot)
{
    if (!slot)
        return;
    free(slot->fragment);
    if (slot->response) {
        free(slot->response->output.body);
        free(slot->response);
    }
    *slot = waiting[--waiting_count];
}

/* No free slot to queue a response. Try one nonblocking write and
 * release the descriptor even if the peer is already stalled. */
static void reject_http_overload(int fd)
{
    static const char unavailable[] =
        "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
    (void)send(fd, unavailable, sizeof(unavailable) - 1, MSG_DONTWAIT | MSG_NOSIGNAL);
    close(fd);
}

static void handle_accept(void)
{
    int client_fd = accept4(listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (client_fd < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK)
            perror("accept");
        return;
    }
    if (waiting_count == MAX_PENDING_HTTP) {
        reject_http_overload(client_fd);
        return;
    }
    if (watch_fd(client_fd) < 0) {
        perror("epoll_ctl add client");
        close(client_fd);
    } else {
        wait_for_http(client_fd);
    }
}

static upload_t *find_upload(int fd)
{
    for (int i = 0; i < MAX_PENDING_UPLOADS; i++) {
        if (uploads[i].request && uploads[i].client_fd == fd)
            return &uploads[i];
    }
    return NULL;
}

static void release_upload(upload_t *upload)
{
    if (upload->temp_fd >= 0)
        close(upload->temp_fd);
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_release(&upload->request->storage);
#endif
    free(upload->request);
    upload->request = NULL;
}

static void close_client(int fd)
{
#ifdef DENEB_IMAGE_ADMIN
    if (fd == admin.client_fd) admin.client_fd = -1;
#endif
    release_http(find_http(fd));
    upload_t *upload = find_upload(fd);
    if (upload && upload == preparation.upload) {
        upload->client_fd = -1;
        atomic_store(&preparation.cancelled, 1);
    } else if (upload) {
        release_upload(upload);
    }
    epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, NULL);
    sse_remove_client(fd);
    close(fd);
}

/* These requests can outlive the session check in the router. Retire
 * them before the next status push or print commit. Cura has no Web
 * session, and actions already dispatched keep their existing owner. */
static void close_previous_web_clients(void)
{
    while (sse_client_count)
        close_client(sse_clients[sse_client_count - 1].fd);
    for (int i = waiting_count - 1; i >= 0; --i)
        if (waiting[i].response && waiting[i].response->output.sse_revision)
            close_client(waiting[i].fd);
    for (int i = 0; i < MAX_PENDING_UPLOADS; ++i) {
        upload_t *upload = &uploads[i];
        if (upload->request && upload->client_fd >= 0 &&
            (!strcmp(upload->request->path, "/api/v1/print_job") ||
             !strcmp(upload->request->path, "/api/v1/deneb/admin/reprint")))
            close_client(upload->client_fd);
    }
}

static void expire_http(uint64_t now_ms)
{
    for (int i = waiting_count - 1; i >= 0; i--)
        if (now_ms - waiting[i].since_ms >= HTTP_WAIT_TIMEOUT_MS)
            close_client(waiting[i].fd);
}

static enum write_result write_response(int fd, const char *headers, response_write_t *output)
{
    enum write_result result = write_progress(fd, headers, output->header_len, &output->header_written);
    if (result != WRITE_COMPLETE)
        return result;
    return write_progress(fd, output->body, output->body_len, &output->body_written);
}

static void finish_response(int fd, uint64_t sse_revision, int keep_alive, enum write_result result)
{
    if (result != WRITE_COMPLETE || (!sse_revision && !keep_alive)) {
        close_client(fd);
        return;
    }

    /* SSE only needs disconnect events. Other persistent sockets read again. */
    struct epoll_event ev = {
        .events = sse_revision ? EPOLLRDHUP | EPOLLHUP | EPOLLERR : EPOLLIN,
        .data.fd = fd,
    };
    if (epoll_ctl(epoll_fd, EPOLL_CTL_MOD, fd, &ev) < 0)
        close_client(fd);
    else if (sse_revision)
        sse_register_client(fd, sse_revision);
    else if (!wait_for_http(fd))
        close_client(fd);
}

static int defer_response(int fd, const char *headers, const response_write_t *output)
{
    size_t remaining = output->header_len - output->header_written;
    pending_response_t *pending = malloc(sizeof(*pending) + remaining);
    if (!pending)
        return -1;
    pending->output = *output;
    pending->output.header_len = remaining;
    pending->output.header_written = 0;
    memcpy(pending->headers, headers + output->header_written, remaining);

    /* A write-side half-close can still read the pending response. */
    struct epoll_event ev = { .events = EPOLLOUT, .data.fd = fd };
    if (epoll_ctl(epoll_fd, EPOLL_CTL_MOD, fd, &ev) < 0) {
        free(pending);
        return -1;
    }

    pending_http_t *slot = wait_for_http(fd);
    if (!slot) {
        free(pending);
        return -1;
    }
    slot->response = pending;
    return 0;
}

static void resume_response(int fd)
{
    pending_http_t *slot = find_http(fd);
    if (!slot || !slot->response)
        return;

    pending_response_t *pending = slot->response;
    size_t before = pending->output.header_written + pending->output.body_written;
    enum write_result result = write_response(fd, pending->headers, &pending->output);
    if (result == WRITE_BLOCKED) {
        if (pending->output.header_written + pending->output.body_written != before)
            slot->since_ms = monotonic_ms();
        return;
    }
    uint64_t sse_revision = pending->output.sse_revision;
    int keep_alive = pending->output.keep_alive;
    release_http(slot);
    finish_response(fd, sse_revision, keep_alive, result);
}

static void send_response(int fd, http_response_t *resp)
{
    char headers[768];
    int header_len = api_http_serialize_headers(resp, headers, sizeof(headers));
    enum write_result result = WRITE_ERROR;
    if (header_len > 0) {
        response_write_t output = {
            .body = resp->body,
            .body_len = resp->body_len,
            .header_len = (size_t)header_len,
            .keep_alive = resp->keep_alive,
            .sse_revision = resp->sse_revision,
        };
        result = write_response(fd, headers, &output);
        if (result == WRITE_BLOCKED && defer_response(fd, headers, &output) == 0)
            return;
    }
    free(resp->body);
    finish_response(fd, resp->sse_revision, resp->keep_alive, result);
}

/* Cura shows the same text for every refusal, so the log has the reason. */
static void send_upload_response(int fd, http_response_t *resp)
{
    if (resp->status_code >= 400 && resp->body)
        fprintf(stderr, "deneb-api: upload answered with HTTP %d: %.*s\n", resp->status_code,
                resp->body_len > 300 ? 300 : (int)resp->body_len, resp->body);
    send_response(fd, resp);
}

static void set_upload_failed(http_response_t *resp)
{
    resp->status_code = 500;
    api_http_set_body_str(resp, "{\"message\":\"Upload failed\"}");
}

#ifdef DENEB_IMAGE_STORAGE
static void set_storage_unavailable(http_response_t *resp)
{
    resp->status_code = 503;
    api_http_set_body_str(resp, "{\"message\":\"Storage unavailable or maintenance active\"}");
}
#endif

static int upload_peer_gone(int fd)
{
    /* A write-side half-close still allows the upstream to read our reply. */
    struct pollfd peer = { .fd = fd };
    return poll(&peer, 1, 0) > 0 && (peer.revents & (POLLHUP | POLLERR | POLLNVAL));
}

#ifdef DENEB_IMAGE_ADMIN
static void *run_admin(void *unused)
{
    (void)unused;
    api_admin_execute(&admin.response);
    atomic_store(&admin.done, true);
    wake_event_loop();
    return NULL;
}

static bool start_admin(int fd, http_response_t *resp)
{
    if (resp->admin_action == ADMIN_NONE || resp->admin_action == ADMIN_BUSY)
        return false;
    struct epoll_event ev = { .data.fd = fd };
    if (!admin.active && epoll_ctl(epoll_fd, EPOLL_CTL_MOD, fd, &ev) == 0) {
        admin.response = *resp;
        atomic_store(&admin.done, false);
        if (!pthread_create(&admin.thread, NULL, run_admin, NULL)) {
            admin.client_fd = fd;
            admin.active = true;
            return true;
        }
        memset(&admin.response, 0, sizeof(admin.response));
    }
    api_admin_abandon(resp);
    resp->status_code = 503;
    memset(resp->admin_password, 0, sizeof(resp->admin_password));
    api_http_set_body_str(resp, resp->admin_action == ADMIN_PAIRED_PASSWORD ?
        "{\"outcome\":\"rejected\",\"pairing_consumed\":true}" :
        "{\"message\":\"Settings unavailable\",\"outcome\":\"rejected\"}");
    return false;
}

static void collect_admin(void)
{
    pthread_join(admin.thread, NULL);
    int fd = admin.client_fd;
    admin.active = false;
    admin.client_fd = -1;
    if (running && fd >= 0 && !upload_peer_gone(fd))
        send_response(fd, &admin.response);
    else {
        free(admin.response.body);
        if (fd >= 0) close_client(fd);
    }
}
#endif

#ifdef DENEB_IMAGE_ADMIN
static int claim_upload(const upload_request_t *request)
{
    if (!request->upload_key[0]) return 0;
#ifdef DENEB_IMAGE_STORAGE
    int volume = request->storage.volume;
#else
    int volume = AT_FDCWD;
#endif
    int status = upload_claim(volume, request->upload_key, &preparation.receipt);
    if (status) {
        preparation.response.status_code = status;
        const char *body = "{\"message\":\"Check previous upload\"}";
        if (status == 201 || status == 200)
            body = "{\"replayed\":true,\"accepted\":true}";
        else if (status == 409)
            body = "{\"message\":\"Check previous print\",\"outcome\":\"reservation_closed\"}";
        api_http_set_body_str(&preparation.response, body);
    }
    return status;
}

/* Keep card writes and syncs off the request loop. Only the loop may dispatch. */
static void *save_upload_result(void *unused)
{
    (void)unused;
    if (upload_finish(&preparation.receipt, preparation.result)) {
        preparation.response.status_code = 503;
        api_http_set_body_str(&preparation.response, "{\"outcome\":\"unknown\"}");
    } else if (preparation.files.reprint && preparation.result == UPLOAD_RETRYABLE) {
        /* The saved job was refused and its reservation is reusable.
         * A lost command reply must never be classified by HTTP status. */
        api_http_set_body_str(&preparation.response, "{\"outcome\":\"rejected\"}");
    }
    atomic_store(&preparation.done, true);
    wake_event_loop();
    return NULL;
}
#endif

static void *prepare_print_upload(void *unused)
{
    (void)unused;
    const upload_request_t *request = preparation.upload->request;
    preparation.files.cluster_upload = !strcmp(request->path, "/cluster-api/v1/print_jobs") ||
                                       !strcmp(request->path, "/cluster-api/v1/print_jobs/");
#ifdef DENEB_IMAGE_STORAGE
    /* The request loop took this lease without reading the card. A reprint
     * has no received file and must not accept a first card. */
    if (!deneb_sd_confirm_action(&request->storage, preparation.upload->temp_fd >= 0)) {
        preparation.prepared = 0;
        set_storage_unavailable(&preparation.response);
        atomic_store(&preparation.done, true);
        wake_event_loop();
        return NULL;
    }
#endif
#ifdef DENEB_IMAGE_ADMIN
    if (claim_upload(request)) {
        preparation.prepared = 0;
        atomic_store(&preparation.done, true);
        wake_event_loop();
        return NULL;
    }
    if (request->selection[0])
        preparation.prepared = api_admin_prepare_reprint(request->selection,
            &preparation.files, &preparation.response);
    else
#endif
        preparation.prepared = api_print_job_prepare_upload(
            request->multipart_boundary, request->upload_path,
            &preparation.files, &preparation.response,
            &preparation.cancelled) == 0;
#ifdef DENEB_IMAGE_ADMIN
    if (!preparation.prepared && preparation.receipt.fd >= 0) {
        if (preparation.response.status_code < 400)
            set_upload_failed(&preparation.response);
        return save_upload_result(NULL);
    }
#endif
    atomic_store(&preparation.done, true);
    wake_event_loop();
    return NULL;
}

static bool collect_print_upload(bool status_pending)
{
    upload_t *upload = preparation.upload;
    int fd = upload->client_fd;
    int respond = running && fd >= 0 && !upload_peer_gone(fd);
#ifdef DENEB_IMAGE_STORAGE
    if (respond && preparation.prepared && deneb_sd_inspect(NULL, false) != DENEB_SD_READY) {
        set_storage_unavailable(&preparation.response);
        preparation.prepared = 0;
    }
#endif
    if (respond && preparation.prepared) {
        status_pending = backend_zmq_poll();
#ifdef DENEB_IMAGE_ADMIN
        preparation.result = api_print_job_commit_upload(&preparation.files, &preparation.response);
#else
        api_print_job_commit_upload(&preparation.files, &preparation.response);
#endif
    }
#ifdef DENEB_IMAGE_ADMIN
    if (preparation.receipt.fd >= 0) {
        /* A disconnect before commit leaves the default retryable result.
         * Once committed, never infer admission from HTTP or socket state. */
        preparation.prepared = 0;
        atomic_store(&preparation.done, false);
        if (running && !pthread_create(&preparation.thread, NULL, save_upload_result, NULL))
            return status_pending;
        /* No worker at shutdown or on thread exhaustion. Finish the claim
         * here rather than abandoning an otherwise retryable reservation. */
        save_upload_result(NULL);
    }
#endif
    api_print_job_release_upload(&preparation.files);
    release_upload(upload);
    preparation.upload = NULL;
    if (respond) {
        send_upload_response(fd, &preparation.response);
    } else {
        free(preparation.response.body);
        if (fd >= 0)
            close_client(fd);
    }
    return status_pending;
}

static void start_print_preparation(void)
{
    while (!preparation.upload && running) {
        upload_t *next = NULL;
        for (int i = 0; i < MAX_PENDING_UPLOADS; i++) {
            upload_t *upload = &uploads[i];
            if (upload->request && upload->preparation_order &&
                (!next || upload->preparation_order < next->preparation_order))
                next = upload;
        }
        if (!next)
            return;
        if (upload_peer_gone(next->client_fd)) {
            close_client(next->client_fd);
            continue;
        }
        preparation.upload = next;
#ifdef DENEB_IMAGE_ADMIN
        preparation.receipt.fd = -1;
        preparation.result = UPLOAD_RETRYABLE;
#endif
        memset(&preparation.files, 0, sizeof(preparation.files));
#ifdef DENEB_IMAGE_STORAGE
        preparation.files.volume_fd = next->request->storage.volume;
        preparation.files.spool_fd = -1;
#endif
        atomic_store(&preparation.cancelled, 0);
        atomic_store(&preparation.done, false);
        api_http_response_init(&preparation.response);
        if (pthread_create(&preparation.thread, NULL, prepare_print_upload, NULL) == 0)
            return;
        set_upload_failed(&preparation.response);
        preparation.prepared = 0;
        (void)collect_print_upload(false);
    }
}

static int route_completed_upload(upload_t *upload, http_response_t *resp)
{
    const upload_request_t *saved = upload->request;
    http_request_t req = { .method = "POST", .is_multipart = 1 };
    snprintf(req.path, sizeof(req.path), "%s", saved->path);
    snprintf(req.upload_path, sizeof(req.upload_path), "%s", saved->upload_path);
    snprintf(req.multipart_boundary, sizeof(req.multipart_boundary), "%s",
             saved->multipart_boundary);
    req.content_length = saved->content_length;
    req.upload_size = saved->upload_size;
#ifdef DENEB_IMAGE_ADMIN
    req.image_https = saved->image_https;
#endif
    if (saved->authorization[0]) {
        snprintf(req.authorization, sizeof(req.authorization), "%s",
                 saved->authorization);
    }

    /* Reconstruct the same prefix regardless of where the headers split. */
    while (req.body_len < saved->body_prefix_len) {
        ssize_t n = pread(upload->temp_fd, req.body + req.body_len,
                          (size_t)(saved->body_prefix_len - req.body_len), req.body_len);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        req.body_len += (int)n;
    }

    fprintf(stderr, "deneb-api: uploaded %d bytes\n", saved->upload_size);
    backend_zmq_poll();
    api_http_route(&req, resp);
    return 0;
}

static int queue_preparation(upload_t *upload)
{
    /* Only receive full disconnects while waiting to send the reply. */
    struct epoll_event ev = { .data.fd = upload->client_fd };
    if (epoll_ctl(epoll_fd, EPOLL_CTL_MOD, upload->client_fd, &ev) < 0)
        return -1;
    upload->preparation_order = ++next_preparation_order;
    return 0;
}

static void finish_upload(upload_t *upload, int complete)
{
    int fd = upload->client_fd;
    http_response_t resp;
    api_http_response_init(&resp);

    if (complete && route_completed_upload(upload, &resp) == 0) {
        if (resp.prepare_print_upload) {
            if (!queue_preparation(upload)) return;
            set_upload_failed(&resp);
        }
    } else {
        set_upload_failed(&resp);
    }
    release_upload(upload);
    send_upload_response(fd, &resp);
}

static size_t upload_remaining(const upload_t *upload)
{
    return (size_t)(upload->request->content_length - upload->request->upload_size);
}

static void append_upload(upload_t *upload, const char *data, size_t len)
{
    size_t remaining = upload_remaining(upload);
    if (len > remaining)
        len = remaining;
    if (write_all(upload->temp_fd, data, len) < 0) {
        finish_upload(upload, 0);
        return;
    }
    upload->request->upload_size += (int)len;
    upload->last_progress_ms = monotonic_ms();
    if (len == remaining)
        finish_upload(upload, 1);
}

static int start_upload(int fd, const http_request_t *req, const char *data, size_t len)
{
#if defined(DENEB_IMAGE_STORAGE) || defined(DENEB_IMAGE_ADMIN)
    /* Mirror the router's exact and slash-prefixed material routes. */
    const size_t base = sizeof(CLUSTER_MATERIALS_PATH) - 1;
    bool material = !strncmp(req->path, CLUSTER_MATERIALS_PATH, base) &&
                    (req->path[base] == '\0' || req->path[base] == '/');
    if (material && req->authorization[0] && !api_cluster_material_session(req))
        return -3;
#endif
    upload_t *upload = NULL;
    /* The receive files share /tmp, which may be RAM-backed on the printer. */
    int available = HTTP_MAX_CONTENT_LENGTH;
    for (int i = 0; i < MAX_PENDING_UPLOADS; i++) {
        if (uploads[i].request)
            available -= uploads[i].request->content_length;
        else if (!upload)
            upload = &uploads[i];
    }
    if (!upload || req->content_length > available)
        return -1;

    upload_request_t *saved = calloc(1, sizeof(*saved));
    if (!saved)
        return -1;
    snprintf(saved->path, sizeof(saved->path), "%s", req->path);
#ifdef DENEB_IMAGE_ADMIN
    saved->image_https = req->image_https;
    snprintf(saved->upload_key, sizeof(saved->upload_key), "%s", req->upload_key);
#endif
    const char *authorization = api_http_authorization(req);
    snprintf(saved->authorization, sizeof(saved->authorization), "%s",
             authorization ? authorization : "");
    snprintf(saved->multipart_boundary, sizeof(saved->multipart_boundary), "%s",
             req->multipart_boundary);
    saved->content_length = req->content_length;
    saved->upload_size = 0;
    saved->body_prefix_len = req->content_length < HTTP_MAX_BODY ?
        req->content_length : HTTP_MAX_BODY - 1;
#ifdef DENEB_IMAGE_STORAGE
    /* Stock Cura uploads without a Web session. A profile upload can
     * use an approved volume but must never enroll a card. A job's worker
     * waits for a busy card, so Cancel and status never wait here. */
    saved->storage = (deneb_sd_lease_t)DENEB_SD_LEASE_INIT;
    if (material ? deneb_sd_acquire_ready(&saved->storage)
                 : deneb_sd_acquire_unread(&saved->storage, req->is_multipart)) {
        free(saved);
        return -2;
    }
#endif
#ifdef DENEB_IMAGE_ADMIN
    if (!req->is_multipart) {
        /* The router authorized and validated a saved selection. It needs
         * a normal upload receipt and registration, but no temporary file. */
        memcpy(saved->upload_key, req->body, UPLOAD_KEY_LEN);
        const char *selection = req->body + UPLOAD_KEY_LEN + 1;
        memcpy(saved->selection, selection, strlen(selection) + 1);
        *upload = (upload_t){ .client_fd = fd, .temp_fd = -1, .request = saved };
        if (!queue_preparation(upload)) return 0;
        release_upload(upload);
        return -1;
    }
#endif
    /* Drop the name before the first byte. A crash cannot strand a request
     * body on tmpfs. Keep the descriptor through routing and worker join. */
    char name[] = DENEB_UPLOAD_TEMP_DIR "/deneb-upload-XXXXXX";
    int temp_fd = mkostemp(name, O_CLOEXEC);
    if (temp_fd < 0 || unlink(name) < 0) {
        perror("create private upload");
        if (temp_fd >= 0)
            close(temp_fd);
#ifdef DENEB_IMAGE_STORAGE
        deneb_sd_release(&saved->storage);
#endif
        free(saved);
        return -1;
    }
    snprintf(saved->upload_path, sizeof(saved->upload_path), UPLOAD_FD_PREFIX "%d", temp_fd);
    *upload = (upload_t){ .client_fd = fd, .temp_fd = temp_fd, .request = saved };
    append_upload(upload, data, len);
    return 0;
}

static void receive_upload(upload_t *upload)
{
    /* One chunk per readiness event lets other clients and SSE make progress. */
    char chunk[8192];
    size_t remaining = upload_remaining(upload);
    ssize_t n;
    do {
        n = read(upload->client_fd, chunk, remaining < sizeof(chunk) ? remaining : sizeof(chunk));
    } while (n < 0 && errno == EINTR);
    if (n > 0) {
        append_upload(upload, chunk, (size_t)n);
    } else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
        finish_upload(upload, 0);
    }
}

static void check_stream_capacity(http_response_t *resp)
{
    if (resp->sse_revision) {
        /* A blocked initial write also reserves a stream. Refuse overload
         * before sending a misleading 200 and then closing the connection. */
        int reserved = sse_client_count;
        for (int i = 0; i < waiting_count; ++i)
            if (waiting[i].response && waiting[i].response->output.sse_revision)
                ++reserved;
        if (reserved >= MAX_SSE_CLIENTS) {
            resp->sse_revision = 0;
            resp->keep_alive = 0;
            resp->status_code = 503;
            strcpy(resp->content_type, "application/json");
            api_http_set_body_str(resp, "{\"message\":\"Status stream limit reached\"}");
        }
    }
}

static void handle_client(int fd)
{
    pending_http_t *slot = find_http(fd);
    if (!slot || slot->response)
        return;

    char first[HTTP_RECEIVE_SIZE];
    char *buf = slot->fragment ? slot->fragment : first;
    size_t used = slot->received;
    ssize_t n = read(fd, buf + used, sizeof(first) - used - 1);
    if (n <= 0) {
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
        close_client(fd);
        return;
    }
    used += (size_t)n;
    buf[used] = '\0';

    http_request_t req;
    int parsed = api_http_parse(&req, buf, used);
    if (parsed == HTTP_PARSE_MORE && used < sizeof(first) - 1) {
        if (!slot->fragment) {
            slot->fragment = malloc(sizeof(first));
            if (!slot->fragment) {
                close_client(fd);
                return;
            }
            memcpy(slot->fragment, buf, used);
        }
        slot->received = used;
        return;
    }

    /* Release the request slot before handing the fd to the next owner. */
    char *fragment = slot->fragment;
    slot->fragment = NULL;
    release_http(slot);
    http_response_t resp;
    api_http_response_init(&resp);

    if (parsed != HTTP_PARSE_READY) {
        resp.status_code = 400;
        api_http_set_body_str(&resp, "{\"message\":\"Bad request\",\"outcome\":\"rejected\"}");
#ifdef DENEB_RAM_PREVIEW
    } else if (strcmp(req.method, "GET") != 0 || req.is_multipart) {
        /* Refuse before creating a spool file or dispatching any action. */
        resp.status_code = 405;
        api_http_set_body_str(&resp, "{\"message\":\"Read-only RAM preview\"}");
#endif
    } else if (req.is_multipart && strcmp(req.method, "POST") == 0) {
#ifdef DENEB_IMAGE_ADMIN
        /* The router only sees a streamed upload after the last byte. */
        if (api_http_reject_unconfigured(&req, &resp)) {
            free(fragment);
            send_response(fd, &resp);
            return;
        }
#endif
        int result = start_upload(fd, &req, buf + req.body_offset, used - req.body_offset);
        if (result == 0) {
            free(fragment);
            return;
        }
        if (result == -3) {
            resp.status_code = 403;
            api_http_set_body_str(&resp, "{\"message\":\"Invalid material upload credentials\"}");
        }
#ifdef DENEB_IMAGE_STORAGE
        else if (result == -2)
            set_storage_unavailable(&resp);
#endif
        else
            set_upload_failed(&resp);
        free(fragment);
        send_upload_response(fd, &resp);
        return;
    } else {
        backend_zmq_poll();
#ifdef DENEB_IMAGE_ADMIN
        if (admin.active) resp.admin_action = ADMIN_BUSY;
#ifdef DENEB_WEB_RESTART
        for (int i = 0; i < MAX_PENDING_UPLOADS; ++i)
            if (uploads[i].request) resp.upload_active = 1;
#endif
#endif
        api_http_route(&req, &resp);
        check_stream_capacity(&resp);
#ifdef DENEB_IMAGE_ADMIN
        if (resp.prepare_print_upload) {
            int result = start_upload(fd, &req, NULL, 0);
            if (result == 0) {
                free(fragment);
                return;
            }
#ifdef DENEB_IMAGE_STORAGE
            if (result == -2) set_storage_unavailable(&resp);
            else
#endif
                set_upload_failed(&resp);
        } else if (start_admin(fd, &resp)) {
            free(fragment);
            return;
        }
#endif
    }
    free(fragment);
    send_response(fd, &resp);
}

#ifdef DENEB_WEB_PAIR_PATH
static int print_pairing_code(void)
{
#ifdef DENEB_IMAGE_STORAGE
    if (!isatty(STDOUT_FILENO)) {
        fputs("deneb-api --pair requires a private terminal. Run it without redirecting output.\n",
              stderr);
        return 1;
    }
#endif
    char code[DENEB_WEB_PAIR_DIGITS + 1];
    if (web_pair_create(code)) return 1;
    return printf("%s\n", code) < 0;
}
#endif

int main(int argc, char *argv[])
{
#ifdef DENEB_RAM_PREVIEW
    if (argc != 1) return 2;
#endif
#ifdef DENEB_WEB_PAIR_PATH
    if (argc == 2 && strcmp(argv[1], "--pair") == 0) return print_pairing_code();
#endif
    if (argc >= 2 && strcmp(argv[1], "digital-factory") == 0) {
        if (argc < 3) {
            fprintf(stderr,
                    "Usage: %s digital-factory <connect|disconnect|status> "
                    "[--timeout SECS]\n",
                    argv[0]);
            return 1;
        }
        int timeout = 20;
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--timeout") == 0) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "deneb-api: invalid --timeout value\n");
                    return 1;
                }
                if (deneb_parse_int(argv[++i], &timeout) != 0) {
                    fprintf(stderr, "deneb-api: invalid --timeout value\n");
                    return 1;
                }
            }
        }
        char result[160];
        int rc = deneb_df_bridge_run(argv[2], timeout, result, sizeof(result));
        printf("%s\n", result);
        return rc == 0 ? 0 : 1;
    }

#if !defined(_WIN32)
    openlog("deneb-api", LOG_PID, LOG_DAEMON);
#endif

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    signal(SIGPIPE, SIG_IGN);

    fprintf(stderr, "deneb-api: starting (version=%s)\n", DENEB_VERSION);

    api_http_init();

    if (backend_zmq_init() < 0) {
        fprintf(stderr, "deneb-api: failed to init ZMQ backend\n");
        return 1;
    }

    listen_fd = create_listen_socket_at(DENEB_API_SOCKET_PATH);
    if (listen_fd < 0) {
        fprintf(stderr, "deneb-api: failed to create listen socket\n");
        backend_zmq_deinit();
        return 1;
    }

    epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd < 0) {
        perror("epoll_create1");
        close(listen_fd);
        unlink(DENEB_API_SOCKET_PATH);
        backend_zmq_deinit();
        return 1;
    }

    int result = 0;
    int notify_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    atomic_store(&wake_fd, notify_fd);
    int zmq_fd = backend_zmq_get_fd();
    if (notify_fd < 0 || watch_fd(listen_fd) < 0 || watch_fd(notify_fd) < 0 ||
        (zmq_fd >= 0 && watch_fd(zmq_fd) < 0)) {
        perror("deneb-api: initialize epoll sources");
        result = 1;
        goto shutdown;
    }

    fprintf(stderr, "deneb-api: listening on %s\n", DENEB_API_SOCKET_PATH);

    struct epoll_event events[MAX_EVENTS];
    bool status_pending = backend_zmq_poll();
    while (running) {
        int wait = status_pending ? 0 : next_wait_ms(monotonic_ms(), zmq_fd);
        int n = epoll_wait(epoll_fd, events, MAX_EVENTS, wait);
        if (n < 0) {
            if (errno == EINTR) continue;
            perror("epoll_wait");
            break;
        }
        for (int i = 0; running && i < n; i++) {
            int fd = events[i].data.fd;
            if (fd == listen_fd) {
                handle_accept();
            } else if (fd == zmq_fd) {
                backend_zmq_poll();
            } else if (fd == notify_fd) {
                uint64_t notifications;
                ssize_t size;
                do {
                    size = read(notify_fd, &notifications, sizeof(notifications));
                } while (size < 0 && errno == EINTR);
                /* Workers share this wake-up. Their own completion flags
                 * determine which thread may be joined without waiting. */
            } else {
                uint32_t ready = events[i].events;
                upload_t *upload = find_upload(fd);
                if (upload && !upload->preparation_order &&
                    (ready & EPOLLIN) && !(ready & EPOLLERR)) {
                    /* A hangup can accompany the last readable body bytes. */
                    receive_upload(upload);
                } else if (ready & (EPOLLRDHUP | EPOLLHUP | EPOLLERR)) {
                    close_client(fd);
                } else if (ready & EPOLLOUT) {
                    resume_response(fd);
                } else if (!upload && (ready & EPOLLIN)) {
                    handle_client(fd);
                }
                if (api_auth_take_session_reset()) {
#ifdef DENEB_WEB_RESTART
                    api_admin_forget_restart();
#endif
                    close_previous_web_clients();
                    /* Remaining events may name closed descriptors. All
                     * watches are level triggered, so poll again. */
                    break;
                }
            }
        }

        if (!running)
            break;
        status_pending = backend_zmq_poll();

        uint64_t now_ms = monotonic_ms();
        expire_http(now_ms);
        sse_push_status(now_ms);
        for (int i = 0; i < MAX_PENDING_UPLOADS; i++) {
            if (uploads[i].request && !uploads[i].preparation_order &&
                now_ms - uploads[i].last_progress_ms >= UPLOAD_IDLE_TIMEOUT_MS)
                finish_upload(&uploads[i], 0);
        }
        /* Process peer disconnects before publishing a finished upload. */
#ifdef DENEB_IMAGE_ADMIN
        if (admin.active && atomic_load(&admin.done))
            collect_admin();
#endif
        if (preparation.upload && atomic_load(&preparation.done)) {
            pthread_join(preparation.thread, NULL);
            status_pending = collect_print_upload(status_pending);
        }
        start_print_preparation();
    }

shutdown:
#ifdef DENEB_IMAGE_ADMIN
    if (admin.active) collect_admin();
#endif
    for (int i = 0; i < MAX_PENDING_UPLOADS; i++) {
        if (uploads[i].request && uploads[i].client_fd >= 0)
            close_client(uploads[i].client_fd);
    }
    if (preparation.upload) {
        pthread_join(preparation.thread, NULL);
        (void)collect_print_upload(false);
    }

    while (waiting_count)
        close_client(waiting[waiting_count - 1].fd);

    /* Cleanup SSE clients */
    for (int i = 0; i < sse_client_count; i++) {
        close(sse_clients[i].fd);
    }

    fprintf(stderr, "deneb-api: shutting down\n");
    close(epoll_fd);
    close(listen_fd);
    unlink(DENEB_API_SOCKET_PATH);
    backend_zmq_deinit();
    close(owner_lock_fd);
    if (notify_fd >= 0)
        close(atomic_exchange(&wake_fd, -1));
    return result;
}
