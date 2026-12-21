/* SPDX-License-Identifier: MPL-2.0 */
#include "config.h"
#include "command_format.h"
#include "diagnostics_log.h"
#include "ipc_zmq.h"
#ifdef DENEB_PRINTSVC_STATUS_ONLY
#include "status_monitor.h"
#endif

#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef DENEB_PRINTSVC_HOST_STUB

int deneb_printsvc_ipc_run(deneb_print_service_t *svc, const volatile sig_atomic_t *stop)
{
    char frame[1536];
    (void)stop;
    deneb_status_serialize_frame(&svc->status, frame, sizeof(frame));
    printf("%s\n", frame);
    return 0;
}

#else

#include <errno.h>
#include <zmq.h>

#define DENEB_PRINTSVC_IDLE_POLL_MS 250
#define DENEB_PRINTSVC_ACTIVE_POLL_MS 10
#define DENEB_PRINTSVC_JOB_POLL_BURST 8
#define DENEB_PRINTSVC_IDLE_STATUS_PUBLISH_MS 1000
#define DENEB_PRINTSVC_ACTIVE_STATUS_PUBLISH_MS 250
#define DENEB_PRINTSVC_STATUS_HWM 4
#define DENEB_PRINTSVC_ZMQ_MAX_SOCKETS 16
#define DENEB_PRINTSVC_ZMQ_THREAD_STACK_BYTES 65536

static int publish_status(void *pub, const deneb_status_t *status)
{
    char frame[1536];
    int len = deneb_status_serialize_frame(status, frame, sizeof(frame));
    if (len < 0)
        return -1;
    return zmq_send(pub, frame, (size_t)len, ZMQ_DONTWAIT) >= 0 ? 0 : -1;
}

static long long monotonic_ms(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void configure_status_pub(void *pub)
{
    int hwm = DENEB_PRINTSVC_STATUS_HWM;
    int conflate = 1;

    if (!pub)
        return;

    zmq_setsockopt(pub, ZMQ_SNDHWM, &hwm, sizeof(hwm));
    zmq_setsockopt(pub, ZMQ_CONFLATE, &conflate, sizeof(conflate));
}

static void configure_zmq_context(void *ctx)
{
    if (!ctx)
        return;

#ifdef ZMQ_IO_THREADS
    (void)zmq_ctx_set(ctx, ZMQ_IO_THREADS, 1);
#endif
#ifdef ZMQ_MAX_SOCKETS
    (void)zmq_ctx_set(ctx, ZMQ_MAX_SOCKETS,
                      DENEB_PRINTSVC_ZMQ_MAX_SOCKETS);
#endif
#ifdef ZMQ_THREAD_STACK_SIZE
    (void)zmq_ctx_set(ctx, ZMQ_THREAD_STACK_SIZE,
                      DENEB_PRINTSVC_ZMQ_THREAD_STACK_BYTES);
#endif
}

#ifndef DENEB_PRINTSVC_STATUS_ONLY
static void poll_job_burst(deneb_print_service_t *svc)
{
    for (int i = 0; i < DENEB_PRINTSVC_JOB_POLL_BURST; i++) {
        int rc = deneb_print_service_poll_job(svc);
        if (rc <= 0)
            return;
    }
}
#endif

int deneb_printsvc_ipc_run(deneb_print_service_t *svc, const volatile sig_atomic_t *stop)
{
    void *ctx = NULL;
    void *pub = NULL;
    void *rep = NULL;
    int linger = 0;
    long long last_status_publish_ms = 0;
    int rc = -1;

    ctx = zmq_ctx_new();
    if (!ctx)
        return -1;
    configure_zmq_context(ctx);

    pub = zmq_socket(ctx, ZMQ_PUB);
    rep = zmq_socket(ctx, ZMQ_REP);
    if (!pub || !rep)
        goto fail;

    zmq_setsockopt(pub, ZMQ_LINGER, &linger, sizeof(linger));
    zmq_setsockopt(rep, ZMQ_LINGER, &linger, sizeof(linger));
    configure_status_pub(pub);

    if (zmq_bind(pub, DENEB_PRINTSVC_STATUS_ENDPOINT) != 0) {
        fprintf(stderr, "deneb-printsvc: bind %s failed: %s\n",
                DENEB_PRINTSVC_STATUS_ENDPOINT, zmq_strerror(errno));
        goto fail;
    }
    if (zmq_bind(rep, DENEB_PRINTSVC_COMMAND_ENDPOINT) != 0) {
        fprintf(stderr, "deneb-printsvc: bind %s failed: %s\n",
                DENEB_PRINTSVC_COMMAND_ENDPOINT, zmq_strerror(errno));
        goto fail;
    }

    int serial_poll_error = 0;
#ifdef DENEB_PRINTSVC_STATUS_ONLY
    deneb_status_monitor_t monitor = {0};
#endif

    while (!stop || !*stop) {
        zmq_pollitem_t items[2];
        int item_count = 1;
        int timeout;
        int active = deneb_print_service_has_active_work(svc);

        items[0] = (zmq_pollitem_t){rep, 0, ZMQ_POLLIN, 0};
        if (svc->serial_ready && svc->serial.fd >= 0 && !serial_poll_error) {
            items[item_count++] =
                (zmq_pollitem_t){NULL, svc->serial.fd, ZMQ_POLLIN, 0};
        }

        if (last_status_publish_ms == 0 ||
            (svc->serial_ready &&
             svc->serial.rx_pending_pos < svc->serial.rx_pending_len)) {
            timeout = 0;
        } else if (active) {
            timeout = DENEB_PRINTSVC_ACTIVE_POLL_MS;
        } else if (svc->firmware_probe_pending ||
                   deneb_flow_inflight(&svc->flow) != 0 ||
                   serial_poll_error) {
            timeout = DENEB_PRINTSVC_IDLE_POLL_MS;
        } else {
            long long now_ms = monotonic_ms();
            long long elapsed = now_ms - last_status_publish_ms;
            int publish_wait;
            int probe_wait;

            if (elapsed >= DENEB_PRINTSVC_IDLE_STATUS_PUBLISH_MS)
                publish_wait = 0;
            else if (elapsed < 0)
                publish_wait = DENEB_PRINTSVC_IDLE_STATUS_PUBLISH_MS;
            else
                publish_wait = (int)(DENEB_PRINTSVC_IDLE_STATUS_PUBLISH_MS - elapsed);

            probe_wait = deneb_print_service_idle_probe_wait_ms(svc, now_ms);
            timeout = (probe_wait >= 0 && probe_wait < publish_wait) ?
                probe_wait : publish_wait;
        }

        int rc = zmq_poll(items, item_count, timeout);
        if (stop && *stop)
            break;
        if (item_count > 1 && rc > 0 && (items[1].revents & ZMQ_POLLERR)) {
            serial_poll_error = 1;
            deneb_status_invalidate_probe(&svc->status);
        }

        if (rc > 0 && (items[0].revents & ZMQ_POLLIN)) {
            char buf[1024];
            char reply[256];
            int n = zmq_recv(rep, buf, sizeof(buf) - 1, 0);
            if (n < 0)
                continue;
            /* libzmq returns the original frame size, even after truncation.
             * A rejected frame still falls through to the service tick. */
            if ((size_t)n >= sizeof(buf)) {
                const char *error = "{\"status\":\"error\",\"message\":\"request too large\"}";
                zmq_send(rep, error, strlen(error), 0);
            } else {
                buf[n] = '\0';
                /* An acknowledgement must match all bytes of its frame,
                 * including any suffix hidden behind an embedded NUL. */
                static const char ack[] = DENEB_COMMAND_VERB_ACK_FILE_REFUSAL "<";
                if (!strncmp(buf, ack, sizeof(ack) - 1) && memchr(buf, '\0', (size_t)n))
                    buf[0] = '\0';
                deneb_printsvc_ipc_handle_frame(svc, buf, reply, sizeof(reply));
                zmq_send(rep, reply, strlen(reply), 0);
            }
        }

#ifdef DENEB_PRINTSVC_STATUS_ONLY
        if (deneb_status_monitor_poll(&monitor, svc, monotonic_ms(), serial_poll_error))
            last_status_publish_ms = 0;
        serial_poll_error = 0;
#else
        /* Only clear serial_poll_error once the transport closes or delivers
         * real data; a hung-up fd returning 0-byte EOF must stay backed off. */
        if (svc->status.error.code != DENEB_ERROR_FIRMWARE_UNVERIFIED) {
            int motion_rc = deneb_print_service_poll_motion(svc);
            if (!svc->serial_ready || motion_rc > 0)
                serial_poll_error = 0;
            poll_job_burst(svc);
        }
#endif
        {
            long long now_ms = monotonic_ms();
            int status_publish_ms = deneb_print_service_has_active_work(svc) ?
                                        DENEB_PRINTSVC_ACTIVE_STATUS_PUBLISH_MS :
                                        DENEB_PRINTSVC_IDLE_STATUS_PUBLISH_MS;
            if (last_status_publish_ms == 0 ||
                now_ms - last_status_publish_ms >=
                    status_publish_ms) {
#ifndef DENEB_PRINTSVC_STATUS_ONLY
                deneb_print_service_poll_record(svc, now_ms, (long long)time(NULL));
#endif
                deneb_print_service_refresh_diagnostics(svc);
                deneb_diagnostics_log_status(&svc->status, 0);
                publish_status(pub, &svc->status);
                last_status_publish_ms = now_ms;
            }
        }
    }
    rc = 0;

fail:
    if (rep)
        zmq_close(rep);
    if (pub)
        zmq_close(pub);
    if (ctx)
        zmq_ctx_term(ctx);
    return rc;
}

#endif
