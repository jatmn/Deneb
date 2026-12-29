/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_SERVICE_FIXTURE_H
#define DENEB_TEST_SERVICE_FIXTURE_H

#include <sys/socket.h>
#include "command_format.h"
#include "crc.h"
#include "manual_request.h"
#include "material_workflow.h"
#include "gcode_control.h"
#include "job_control.h"
#include "print_profile.h"
#include "service.h"
#include "status_state.h"
#include "ipc_zmq.h"
#include "../../common/tests/fixture_host.h"

/* Initialize each fresh object in place. A subsequent reset still calls
 * the initializer directly so that reuse stays visible in each scenario. */
#define FIXTURE_SERVICE(name) FIXTURE_INIT(deneb_print_service_t, name, deneb_print_service_init)
#define FIXTURE_STATUS(name) FIXTURE_INIT(deneb_status_t, name, deneb_status_init)
#define FIXTURE_BACKEND_STATE(name) FIXTURE_INIT(deneb_backend_status_state_t, name, deneb_status_state_init)
#define FIXTURE_PENDING_JOB(name, path) \
    deneb_pending_job_t name; \
    deneb_pending_job_init(&(name), (path))

/* Reinitializing a used service in place would lose its storage lease. */
FIXTURE_SEQUENCE(inline void reset_job_fixture(deneb_print_service_t *svc), svc,
    EXPECT_AFTER(deneb_print_service_close(svc), svc->job_stream.fd < 0),
    deneb_print_service_init(svc))

/* Hold both clocks fixed while the record worker finishes its pass. */
static inline void settle_service(deneb_print_service_t *svc, long long now_ms, long long wall_s)
{
    do {
        deneb_print_service_poll_record(svc, now_ms, wall_s);
        usleep(200);
    } while (svc->record.pass);
}

/* Accept the full payload. Only the terminator is outside the packet. */
enum { FAKE_MAX_PAYLOAD = 96 };
typedef char fake_command_t[FAKE_MAX_PAYLOAD + 1];

/* A numbered controller reply has five payload bytes and two CRC digits.
 * The flow parser sees a bare packet, the serial peer terminates the line. */
FIXTURE_SEQUENCE(inline void format_sync_packet(char code, uint8_t seq, uint8_t space, char out[static 8]), out && code,
    assert(snprintf(out, 8, "%c%02X%02X", code, seq, space) == 5),
    assert(snprintf(out + 5, 3, "%02X", deneb_crc8((const uint8_t *)out, 5)) == 2))

FIXTURE_SEQUENCE(inline void format_sync_line(char code, uint8_t seq, uint8_t space, char out[static 9]), out && code,
    format_sync_packet(code, seq, space, out),
    memcpy(out + 7, "\n", 2))

FIXTURE_MEASUREMENT(inline int open_controller_peer(int *service_fd),
    FIXTURE_SOCKET_PAIR(wire, SOCK_STREAM | SOCK_NONBLOCK),
    CHECK_SAMPLE(*service_fd, wire[0], "controller peer"),
    wire[1])

/* One nonblocking read. A short fragment belongs to the caller, only
 * an empty receive queue is silence. EOF means the link was lost. */
FIXTURE_READING(inline size_t controller_read(int fd, void *buf, size_t capacity),
    FIXTURE_RESULT(ssize_t n, read(fd, buf, capacity), n > 0 || (n < 0 && errno == EAGAIN)),
    n > 0 ? (size_t)n : 0)

FIXTURE_ACTION(inline void controller_report(int fd, const char *line), fd >= 0 && line,
    assert(write(fd, line, strlen(line)) == (ssize_t)strlen(line)))

FIXTURE_SEQUENCE(inline void close_controller_pair(deneb_print_service_t *svc, int *peer), svc && peer,
    EXPECT_AFTER(deneb_print_service_close(svc), svc->serial.fd < 0 && !svc->serial_ready && svc->job_stream.fd < 0),
    if (*peer >= 0) AFTER_OK(close(*peer), *peer = -1))

/* A borrowed endpoint may survive a service reset. The caller chooses
 * whether to initialize the service or keep the current job and state. */
FIXTURE_ACTION(inline void attach_controller(deneb_print_service_t *svc, int fd), svc && fd >= 0,
    SAMPLE_FIELDS(*svc, serial.fd, fd, serial_ready, 1))

/* Release only the service endpoint. The test still owns its peer. */
FIXTURE_SEQUENCE(inline void detach_controller(deneb_print_service_t *svc), svc,
    deneb_serial_close(&svc->serial),
    CHECK_THEN(svc->serial.fd == -1, svc->serial_ready = 0))

FIXTURE_SEQUENCE(inline void init_with_controller(deneb_print_service_t *svc, int fd), svc && fd >= 0,
    deneb_print_service_init(svc),
    attach_controller(svc, fd))

/* All callers here pass a local reply array. Tests of an explicit
 * capacity use the underlying entry point directly. */
#define IPC_REPLY(service, frame, buffer) \
    deneb_printsvc_ipc_handle_frame((service), (frame), TEXT_BUFFER(buffer))

FIXTURE_PROBE(inline int reply_result(const char *reply), deneb_command_reply_result(reply, strlen(reply)))

FIXTURE_READING(inline int send_ipc_frame(deneb_print_service_t *svc, const char *frame),
    char reply[256], IPC_REPLY(svc, frame, reply))

static inline void acknowledge_inflight(deneb_flow_control_t *flow, uint8_t *resend)
{
    while (deneb_flow_inflight(flow))
        assert(deneb_flow_handle_response(flow, "ok", resend) == 1);
}

/* One service transition. If the call succeeds but the observed state is
 * wrong, report the printer state and traffic at that point in the script. */
#define EXPECT_SERVICE(service, call, effect) do { \
    assert(call); \
    const bool fixture_effect = !!(effect); \
    if (!fixture_effect) { \
        const deneb_print_service_t *observed = (service); \
        fprintf(stderr, "%s:%d: after %s (state %d, active %d, fault %d, sent %u, ack %u), expected %s\n", \
                __FILE__, __LINE__, #call, (int)observed->status.state, observed->job_active, \
                observed->status.fault, observed->flow.sent_count, observed->flow.ack_count, #effect); \
    } \
    assert(fixture_effect); \
} while (0)

#define EXPECT_STATE_AFTER(service, call, state_name) \
    EXPECT_SERVICE(service, call, (service)->status.state == DENEB_PRINT_STATE_##state_name)
#define EXPECT_STATE_WITH(service, state_name, effect) \
    EXPECT_SERVICE(service, (service)->status.state == DENEB_PRINT_STATE_##state_name, effect)

#define EXPECT_MOTION_PROGRESS(service, effect) \
    EXPECT_SERVICE(service, deneb_print_service_poll_motion(service) > 0, effect)
#define EXPECT_MOTION_ERROR(service, effect) \
    EXPECT_SERVICE(service, deneb_print_service_poll_motion(service) < 0, effect)

/* Keep the reply in the caller's buffer. Refusals must be negative. */
#define EXPECT_ACCEPTED(service, request, reply, effect) \
    EXPECT_SERVICE(service, IPC_REPLY(service, request, reply) == 0, effect)
#define EXPECT_REFUSED(service, request, reply, effect) \
    EXPECT_SERVICE(service, IPC_REPLY(service, request, reply) < 0, effect)

/* Reject truncated counts and embedded NULs before treating a response
 * as text. The status parser must see exactly as many bytes as the peer. */
static inline int emitted_text(int written, const char *out, size_t capacity)
{
    EXPECT_GIVEN(written > 0 && (size_t)written < capacity, memchr(out, 0, (size_t)written + 1) == out + written);
    return written;
}

#define STATUS_FRAME(status, out) \
    emitted_text(deneb_status_serialize_frame(status, TEXT_BUFFER(out)), TEXT_BUFFER(out))
#define STATUS_PAYLOAD(status, out) \
    emitted_text(deneb_status_serialize_payload(status, TEXT_BUFFER(out)), TEXT_BUFFER(out))
#define EXPECT_FRAME(status, frame, effect) \
    EXPECT_AFTER(STATUS_FRAME(status, frame), effect)
#define EXPECT_PAYLOAD(status, payload, effect) \
    EXPECT_AFTER(STATUS_PAYLOAD(status, payload), effect)

#define EXPECT_SNAPSHOT(state, payload, retained, when, effect) \
    EXPECT_AFTER(APPLY_SNAPSHOT(state, payload, retained, when), effect)

/* A standalone status update, including the retained job name. */
#define APPLY_SNAPSHOT(state, payload, retained, when) \
    assert(deneb_status_state_apply_json(&(state), NULL, (payload), (retained), \
                                          sizeof(retained), NULL, (when)) == 0)

#define ROUND_TRIP_STATUS(status, payload, state, retained, when) do { \
    STATUS_PAYLOAD(&(status), payload); \
    APPLY_SNAPSHOT(state, payload, retained, when); \
} while (0)

#endif
