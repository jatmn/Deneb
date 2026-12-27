/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Backend communication implementation.
 * Connects to native deneb-printsvc.
 *
 * Build note: requires libzmq (static link for MIPS target).
 * For host testing without libzmq, define BACKEND_COMM_STUB to
 * compile a stub that returns dummy data.
 */

#include "backend_comm.h"
#include "command_format.h"
#include "manual_request.h"
#include "json_field.h"
#include "pending_job_dispatch.h"
#include "pending_job_file.h"
#include "print_backend_route.h"
#include "print_job_file.h"
#include "print_state_rules.h"
#include "status_state.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BACKEND_RPC_TIMEOUT_MS 1000

uint64_t backend_new_manual_request(void)
{
    static uint64_t last;
    uint64_t request = deneb_manual_request_now();
    if (request <= last)
        return 0;
    last = request;
    return request;
}

#ifdef BACKEND_COMM_STUB

/* ========== STUB IMPLEMENTATION (for host testing without ZMQ) ========== */

static uint64_t stub_operation_id;
static printer_state_t state = {
    .nozzle_temp_cur = 0, .nozzle_temp_set = 0,
    .bed_temp_cur = 0, .bed_temp_set = 0,
    .pos_x = 0, .pos_y = 0, .pos_z = 0, .pos_e = 0,
    .filename = "(stub)", .source = "usb", .uuid = "",
    .time_total = 0, .time_left = 0, .progress = 0,
    .is_printing = false, .is_paused = false, .has_error = false,
    .native_active = false, .native_stop_allowed = false,
    .has_native_active = false, .has_native_stop_allowed = false,
    .current_req = "", .connected = false, .last_update_ms = 0,
};
static deneb_print_backend_route_t backend_route = {
    DENEB_PRINT_BACKEND_NATIVE,
    DENEB_PRINTSVC_STATUS_URL,
    DENEB_PRINTSVC_COMMAND_URL
};

int backend_init(void) {
    fprintf(stderr, "backend: stub mode (no ZMQ)\n");
    state.connected = true;
    return 0;
}

void backend_poll(void) { /* no-op in stub */ }
int backend_get_status_fd(void) { return -1; }
bool backend_status_readable(void) { return false; }
uint32_t backend_status_expiry_wait_ms(uint32_t now_ms)
{
    (void)now_ms;
    return DENEB_STATUS_STALE_MS;
}
const printer_state_t *backend_get_state(void) { return &state; }
void backend_example_state(const printer_state_t *sample)
{
    static bool showing;
    static printer_state_t saved;
    if (sample) {
        if (!showing)
            saved = state;
        state = *sample;
    } else if (showing) {
        state = saved;
    }
    showing = sample != NULL;
}
deneb_print_context_flags_t backend_get_print_display_context(
    char *display_name, size_t display_name_sz)
{
    deneb_pending_job_file_display_value(state.filename, display_name, display_name_sz);
    return (deneb_print_context_flags_t){
        .has_active_context = state.native_active,
        .has_stoppable_context = state.native_stop_allowed,
    };
}
int backend_has_active_print_context(void) { return state.native_active; }
int backend_has_stoppable_print_context(void) { return state.native_stop_allowed; }
int backend_has_abort_print_context(void) { return deneb_print_req_is_abort(state.current_req); }
deneb_print_backend_t backend_get_print_backend(void) { return backend_route.backend; }
const char *backend_get_print_backend_name(void) { return deneb_print_backend_name(backend_route.backend); }
const char *backend_get_print_backend_status_url(void) { return backend_route.status_url; }
const char *backend_get_print_backend_command_url(void) { return backend_route.command_url; }
int backend_is_ready(void) { return state.connected && !state.has_error; }
int backend_print_start_allowed(void)
{
    return deneb_status_state_print_start_allowed(&state);
}
int backend_manual_action_allowed(void)
{
    return !deneb_status_state_manual_busy(&state) &&
        deneb_print_manual_action_allowed(state.connected, state.has_error,
                                             state.is_paused,
                                             state.is_printing);
}
int backend_is_stop_print_inflight(void) { return 0; }
int backend_send_gcode(const char *gcode) { (void)gcode; return 0; }
int backend_send_gcodes(const char *const *gcodes, size_t count) { (void)gcodes; (void)count; state.manual_id = ++stub_operation_id; state.manual_state = DENEB_MANUAL_COMPLETE; return 0; }
int backend_send_tracked_gcodes(const char *const *gcodes, size_t count, uint64_t *operation)
{
    int result = backend_send_gcodes(gcodes, count);
    if (operation)
        *operation = state.manual_id;
    return result;
}
int backend_send_macro(const char *macro) { (void)macro; state.manual_id = ++stub_operation_id; state.manual_state = DENEB_MANUAL_COMPLETE; return 0; }
int backend_send_reviewed_job(const char *path, const char *review)
{
    char msg[1024];
    return deneb_command_format_reviewed_job(path, review, msg, sizeof(msg)) < 0 ? -1 : 0;
}
int backend_send_pending_instruction(const deneb_pending_job_file_t *shown,
                                     const char *instruction)
{
    (void)shown;
    (void)instruction;
    return 0;
}
int backend_send_command(const char *cmd, const char *args)
{
    char id[24];
    if (cmd && args && !strcmp(cmd, DENEB_COMMAND_VERB_MACRO) &&
        !deneb_json_get_value(args, "request", id, sizeof(id)) &&
        !strstr(args, "\"action\":\"set\"")) {
        state.manual_id = deneb_manual_id_parse(id);
        state.manual_state = DENEB_MANUAL_COMPLETE;
    }
    return 0;
}
int backend_abort_print(void) { return 0; }
int backend_cancel_manual(uint64_t operation)
{
    return operation && operation == state.manual_id ? 0 : -1;
}
int backend_stop_print(void) { return 0; }
int backend_pause_print(void) { return 0; }
int backend_resume_print(void) { return 0; }
void backend_deinit(void) { /* no-op */ }

#else /* ========== REAL ZMQ IMPLEMENTATION ========== */

#include "ui_watch.h"
#include <zmq.h>
#include <errno.h>

#define STATUS_TOPIC "10001"
#define MAX_STATUS_MSGS_PER_POLL 4
#define STOP_INFLIGHT_MS 3000
#define STATUS_QUEUE_HWM 4

static deneb_print_backend_route_t backend_route;

static void *zmq_ctx = NULL;
static void *status_socket = NULL;  /* SUB - native print status */
static void *rpc_socket = NULL;     /* REQ - native print commands */
static const char *rpc_socket_url = NULL;

static printer_state_t state = {0};
static int had_previous_status = 0;
static printer_state_t previous_state = {0};
static deneb_print_preheat_tracker_t preheat_tracker;
static char retained_print_filename[128];
static deneb_print_stop_guard_t stop_guard;

static int configure_socket_linger(void *socket)
{
    int linger = 0;
    return zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof(linger));
}

static void configure_status_socket(void *socket)
{
    int hwm = STATUS_QUEUE_HWM;
    int conflate = 1;

    if (!socket)
        return;

    zmq_setsockopt(socket, ZMQ_RCVHWM, &hwm, sizeof(hwm));
    zmq_setsockopt(socket, ZMQ_CONFLATE, &conflate, sizeof(conflate));
}

static void configure_zmq_context(void *ctx)
{
    if (!ctx)
        return;
#ifdef ZMQ_IO_THREADS
    (void)zmq_ctx_set(ctx, ZMQ_IO_THREADS, 1);
#endif
#ifdef ZMQ_MAX_SOCKETS
    (void)zmq_ctx_set(ctx, ZMQ_MAX_SOCKETS, 16);
#endif
}

static void close_rpc_socket(void)
{
    if (rpc_socket) {
        zmq_close(rpc_socket);
        rpc_socket = NULL;
    }
    rpc_socket_url = NULL;
}

static int open_rpc_socket(void)
{
    if (!zmq_ctx || !backend_route.command_url)
        return -1;

    close_rpc_socket();

    rpc_socket = zmq_socket(zmq_ctx, ZMQ_REQ);
    if (!rpc_socket) {
        fprintf(stderr, "backend: rpc socket failed\n");
        return -1;
    }

    configure_socket_linger(rpc_socket);

    if (zmq_connect(rpc_socket, backend_route.command_url) != 0) {
        fprintf(stderr, "backend: connect %s failed: %s\n",
                backend_route.command_url, zmq_strerror(errno));
        close_rpc_socket();
        return -1;
    }

    rpc_socket_url = backend_route.command_url;
    return 0;
}

static void set_filename_or_none(char *dst, const char *value)
{
    if (deneb_pending_job_file_display_value(value, dst, 128) != 0)
        dst[0] = '\0';
}

static void retain_print_filename(const char *filename)
{
    deneb_pending_job_file_display_value(filename, retained_print_filename,
                                         sizeof(retained_print_filename));
}

static void log_status_transition(const printer_state_t *curr)
{
    deneb_status_transition_t transition;
    int preheat_events;

    if (!had_previous_status) {
        previous_state = *curr;
        had_previous_status = 1;
        return;
    }

    if (deneb_status_state_transition_from_pair(
            &transition, &previous_state, curr) != 0)
        return;

    if (transition.req_changed)
        fprintf(stderr, "backend: printer req changed: \"%s\" -> \"%s\"\n",
                previous_state.current_req[0] ? previous_state.current_req : "none",
                curr->current_req[0] ? curr->current_req : "none");

    if (transition.print_resumed)
        fprintf(stderr, "backend: print resumed (filename=%s)\n", curr->filename[0] ? curr->filename : "(unknown)");
    if (transition.print_paused)
        fprintf(stderr, "backend: print paused (filename=%s)\n", curr->filename[0] ? curr->filename : "(unknown)");

    if (transition.print_ended) {
        if (strcmp(transition.completion_label, "error") == 0)
            fprintf(stderr, "backend: print ended with error (filename=%s)\n",
                    previous_state.filename[0] ? previous_state.filename : "(unknown)");
        else if (strcmp(transition.completion_label, "completed") == 0)
            fprintf(stderr, "backend: print completed (filename=%s)\n",
                    previous_state.filename[0] ? previous_state.filename : "(unknown)");
        else
            fprintf(stderr, "backend: print stopped before completion (filename=%s)\n",
                    previous_state.filename[0] ? previous_state.filename : "(unknown)");
        retained_print_filename[0] = '\0';
    }

    if (transition.print_started)
        fprintf(stderr, "backend: print started (filename=%s, req=%s, uuid=%s, source=%s)\n",
                curr->filename[0] ? curr->filename : "(unknown)",
                curr->current_req[0] ? curr->current_req : "unknown",
                curr->uuid[0] ? curr->uuid : "(none)",
                curr->source[0] ? curr->source : "(none)");

    preheat_events =
        deneb_status_state_preheat_events(curr, &preheat_tracker);

    if (preheat_events & DENEB_PRINT_PREHEAT_EVENT_TARGETS_ACTIVE) {
        fprintf(stderr, "backend: print preheating targets active: bed=%0.1fC(nozzle=%0.1fC)\n",
                curr->bed_temp_set, curr->nozzle_temp_set);
    }

    if (preheat_events & DENEB_PRINT_PREHEAT_EVENT_TARGETS_READY) {
        fprintf(stderr, "backend: print preheat targets reached: bed=%0.1fC(nozzle=%0.1fC)\n",
                curr->bed_temp_cur, curr->nozzle_temp_cur);
    }

    previous_state = *curr;
}

/**
 * Parse a status JSON payload and update the cached state.
 */
static void parse_status(const char *json, size_t json_len)
{
    printer_state_t prev = state;
    struct timespec ts;
    uint32_t now_ms;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    now_ms = (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
    if (deneb_status_state_apply_json_span(&state, &prev, json, json_len,
                                           retained_print_filename,
                                           sizeof(retained_print_filename),
                                           &stop_guard, now_ms) != 0)
        return;

    log_status_transition(&state);
}

int backend_init(void)
{
    memset(&state, 0, sizeof(state));
    deneb_print_stop_guard_init(&stop_guard, STOP_INFLIGHT_MS);
    deneb_print_preheat_tracker_init(&preheat_tracker);
    backend_route = deneb_print_backend_route_detect();
#ifdef DENEB_STATUS_ONLY
    /* Also block lazy RPC setup in send_rpc(). */
    backend_route.command_url = NULL;
#endif

    zmq_ctx = zmq_ctx_new();
    if (!zmq_ctx) {
        fprintf(stderr, "backend: zmq_ctx_new failed\n");
        return -1;
    }
    configure_zmq_context(zmq_ctx);

    /* SUB socket for status updates */
    status_socket = zmq_socket(zmq_ctx, ZMQ_SUB);
    if (!status_socket) {
        fprintf(stderr, "backend: status socket failed\n");
        return -1;
    }
    configure_status_socket(status_socket);
    if (zmq_connect(status_socket, backend_route.status_url) != 0) {
        fprintf(stderr, "backend: connect %s failed: %s\n",
                backend_route.status_url, zmq_strerror(errno));
        return -1;
    }
    zmq_setsockopt(status_socket, ZMQ_SUBSCRIBE, STATUS_TOPIC, strlen(STATUS_TOPIC));

#ifndef DENEB_STATUS_ONLY
    /* REQ socket for commands */
    if (open_rpc_socket() != 0)
        return -1;
#endif

    /* Set linger to 0 so we don't block on shutdown */
    configure_socket_linger(status_socket);

    fprintf(stderr, "backend: selected %s print backend, status %s, rpc %s\n",
            deneb_print_backend_name(backend_route.backend),
            backend_route.status_url, backend_route.command_url ? backend_route.command_url : "disabled");

    return 0;
}

int backend_get_status_fd(void)
{
    if (!status_socket)
        return -1;
    int fd = -1;
    size_t fd_size = sizeof(fd);
    if (zmq_getsockopt(status_socket, ZMQ_FD, &fd, &fd_size) != 0)
        return -1;
    return fd;
}

bool backend_status_readable(void)
{
    if (!status_socket)
        return false;
    int events = 0;
    size_t length = sizeof(events);
    return zmq_getsockopt(status_socket, ZMQ_EVENTS, &events, &length) == 0 &&
           (events & ZMQ_POLLIN);
}

uint32_t backend_status_expiry_wait_ms(uint32_t now_ms)
{
    if (!state.connected)
        return DENEB_STATUS_STALE_MS;
    uint32_t elapsed = now_ms - state.last_update_ms;
    return elapsed >= DENEB_STATUS_STALE_MS ? 0 : DENEB_STATUS_STALE_MS - elapsed;
}

void backend_poll(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    deneb_status_state_expire(&state, (uint32_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000));
    if (!status_socket)
        return;

    zmq_msg_t msg;
    /* ZMQ_FD is edge-triggered: check ZMQ_EVENTS after draining messages so
     * subsequent status frames re-arm the descriptor cleanly. */
    for (int msg_count = 0;
         msg_count < MAX_STATUS_MSGS_PER_POLL && backend_status_readable();
         msg_count++) {
        zmq_msg_init(&msg);
        int rc = zmq_msg_recv(&msg, status_socket, ZMQ_DONTWAIT);
        if (rc < 0) {
            zmq_msg_close(&msg);
            break;
        }

        /* Parse: expect "10001<{json}" */
        const char *data = (const char *)zmq_msg_data(&msg);
        size_t len = zmq_msg_size(&msg);

        if (len > 6 && memcmp(data, "10001<", 6) == 0)
            parse_status(data + 6, len - 6);

        zmq_msg_close(&msg);
    }
    (void)backend_status_readable();
}

const printer_state_t *backend_get_state(void)
{
    return &state;
}

static void get_print_display_name(char *out, size_t out_sz)
{
    deneb_status_filename_context_t curr;
    deneb_status_filename_context_t prev;
    const printer_state_t *prev_state;

    if (!out || out_sz == 0)
        return;

    prev_state = had_previous_status ? &previous_state : &state;
    curr = deneb_status_state_filename_context(&state);
    prev = deneb_status_state_filename_context(prev_state);

    deneb_status_payload_resolve_filename_value(
        state.filename,
        state.filename[0] && strcmp(state.filename, DENEB_PRINT_NONE_VALUE) != 0,
        &curr, &prev, retained_print_filename,
        sizeof(retained_print_filename), out, out_sz);
}

static deneb_print_context_flags_t get_print_display_context(
    char *display_name, size_t display_name_sz, bool clear_if_idle)
{
    int has_print_name;
    deneb_print_context_flags_t flags;

    get_print_display_name(display_name, display_name_sz);
    has_print_name = deneb_status_state_has_print_name(&state, display_name);
    flags = deneb_status_state_context_flags(&state, has_print_name);
    if (state.has_native_active)
        flags.has_active_context = state.native_active;
    if (state.has_native_stop_allowed)
        flags.has_stoppable_context = state.native_stop_allowed;

    if (clear_if_idle && !flags.has_active_context && !has_print_name &&
        state.time_total <= 0 && state.time_left <= 0 &&
        state.bed_temp_set <= 0.0f && state.nozzle_temp_set <= 0.0f)
        retained_print_filename[0] = '\0';
    return flags;
}

deneb_print_context_flags_t backend_get_print_display_context(
    char *display_name, size_t display_name_sz)
{
    return get_print_display_context(display_name, display_name_sz, true);
}

int backend_has_active_print_context(void)
{
    char display_name[128];

    if (state.has_native_active)
        return state.native_active;
    return get_print_display_context(display_name, sizeof(display_name), false)
        .has_active_context;
}

int backend_has_stoppable_print_context(void)
{
    char display_name[128];

    if (state.has_native_stop_allowed)
        return state.native_stop_allowed;
    return get_print_display_context(display_name, sizeof(display_name), false)
        .has_stoppable_context;
}

int backend_has_abort_print_context(void)
{
    return deneb_status_state_has_abort_context(
        &state, backend_is_stop_print_inflight());
}

deneb_print_backend_t backend_get_print_backend(void)
{
    return backend_route.backend;
}

const char *backend_get_print_backend_name(void)
{
    return deneb_print_backend_name(backend_route.backend);
}

const char *backend_get_print_backend_status_url(void)
{
    return backend_route.status_url;
}

const char *backend_get_print_backend_command_url(void)
{
    return backend_route.command_url;
}

int backend_is_ready(void)
{
    return state.connected && !state.has_error;
}

int backend_print_start_allowed(void)
{
    return deneb_status_state_print_start_allowed(&state);
}

int backend_manual_action_allowed(void)
{
    return !deneb_status_state_manual_busy(&state) &&
        deneb_print_manual_action_allowed(state.connected, state.has_error,
                                             state.is_paused,
                                             state.is_printing);
}

int backend_is_stop_print_inflight(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return stop_guard.in_flight;

    return deneb_print_stop_guard_inflight(
        &stop_guard,
        (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL);
}

static int send_rpc(const char *msg, size_t len, uint64_t *operation)
{
    int rc;

    if (!zmq_ctx || !backend_route.command_url)
        return -1;

    if (!rpc_socket || !rpc_socket_url ||
        (rpc_socket_url != backend_route.command_url &&
         strcmp(rpc_socket_url, backend_route.command_url) != 0)) {
        if (open_rpc_socket() != 0)
            return -1;
    }

    rc = zmq_send(rpc_socket, msg, len, ZMQ_DONTWAIT);
    if (rc < 0) {
        fprintf(stderr, "backend: send failed: %s\n", zmq_strerror(errno));
        close_rpc_socket();
        return -1;
    }

    zmq_pollitem_t items[] = {{rpc_socket, 0, ZMQ_POLLIN, 0}};
    rc = zmq_poll(items, 1, BACKEND_RPC_TIMEOUT_MS);
    if (rc > 0) {
        zmq_msg_t reply;
        zmq_msg_init(&reply);
        rc = zmq_msg_recv(&reply, rpc_socket, 0);
        if (rc < 0) {
            zmq_msg_close(&reply);
            close_rpc_socket();
            return DENEB_COMMAND_UNCONFIRMED;
        }
        int result = deneb_command_reply_operation(
            zmq_msg_data(&reply), zmq_msg_size(&reply), operation);
        zmq_msg_close(&reply);
        return result;
    }

    if (rc == 0)
        fprintf(stderr, "backend: rpc reply timeout after %d ms\n",
                BACKEND_RPC_TIMEOUT_MS);
    else
        fprintf(stderr, "backend: rpc poll failed: %s\n",
                zmq_strerror(errno));
    close_rpc_socket();
    return DENEB_COMMAND_UNCONFIRMED;
}

static int send_formatted_rpc(const char *msg, int len, size_t msg_size, uint64_t *operation)
{
    if (operation)
        *operation = 0;
    if (len < 0 || (size_t)len >= msg_size) {
        fprintf(stderr, "backend: rpc payload too large\n");
        return -1;
    }

    static ui_watch_t warning;
    uint32_t start = monotonic_ms();
    int result = send_rpc(msg, (size_t)len, operation);
    ui_watch_elapsed(&warning, "command", start, monotonic_ms());
    return result;
}

int backend_send_gcode(const char *gcode)
{
    const char *lines[] = {gcode};
    return backend_send_gcodes(lines, 1);
}

int backend_send_gcodes(const char *const *gcodes, size_t count)
{
    return backend_send_tracked_gcodes(gcodes, count, NULL);
}

int backend_send_tracked_gcodes(const char *const *gcodes, size_t count, uint64_t *operation)
{
    char msg[256];
    int len = deneb_command_format_gcode(gcodes, count, msg, sizeof(msg));
    return send_formatted_rpc(msg, len, sizeof(msg), operation);
}

int backend_send_macro(const char *macro)
{
    char msg[256];
    int len = deneb_command_format_macro(macro, msg, sizeof(msg));
    return send_formatted_rpc(msg, len, sizeof(msg), NULL);
}


static int send_job_frame(const char *path, const char *msg, int len, size_t capacity)
{
    int rc = send_formatted_rpc(msg, len, capacity, NULL);
    if (rc == 0 && path && *path) {
        retain_print_filename(path);
        set_filename_or_none(state.filename, path);
        fprintf(stderr, "backend: job command path retained as active filename=%s\n",
                state.filename[0] ? state.filename : "(none)");
    }

    return rc;
}

int backend_send_reviewed_job(const char *path, const char *review)
{
    char msg[1024];
    int len = deneb_command_format_reviewed_job(path, review, msg, sizeof(msg));
    return send_job_frame(path, msg, len, sizeof(msg));
}

static int pending_dispatch_start_allowed(void *ctx)
{
    (void)ctx;
    return backend_print_start_allowed();
}

static int pending_confirm_idle(void *ctx)
{
    (void)ctx;
    /* Only discard the displayed record. A lost read-only reply is safe
     * to retry, so let the dispatcher release the cancellation claim. */
    int rc = backend_send_command(DENEB_COMMAND_VERB_CHECK_IDLE, "{}");
    return rc == DENEB_COMMAND_UNCONFIRMED ? -1 : rc;
}

static int pending_dispatch_job(void *ctx,
                                const deneb_print_job_start_plan_t *plan)
{
    (void)ctx;
    if (!plan)
        return -1;
    char msg[1024];
    int len = deneb_command_format_job(plan, msg, sizeof(msg));
    return send_job_frame(plan->path, msg, len, sizeof(msg));
}

int backend_send_pending_instruction(const deneb_pending_job_file_t *shown,
                                     const char *instruction)
{
    deneb_pending_job_dispatch_ops_t ops = {
        NULL,
        pending_dispatch_start_allowed,
        pending_confirm_idle,
        pending_dispatch_job
    };

    fprintf(stderr, "backend: send pending instruction=%s\n",
            instruction ? instruction : "(none)");
    return deneb_pending_job_dispatch_conflict(shown, instruction, &ops);
}

int backend_send_command(const char *cmd, const char *args_json)
{
    char msg[1024];
    deneb_command_frame_plan_t plan;
    int len;

    if (!cmd || !*cmd)
        return -1;

    fprintf(stderr, "backend: command send cmd=%s args=%s\n", cmd, args_json ? args_json : "{}");
    len = deneb_command_plan_frame(cmd, args_json, msg, sizeof(msg), &plan);
    int rc = send_formatted_rpc(msg, len, sizeof(msg), NULL);
    if (rc == 0 && plan.has_job_path) {
        retain_print_filename(plan.job_path);
        set_filename_or_none(state.filename, plan.job_path);
        fprintf(stderr, "backend: job command path retained as active filename=%s\n",
                state.filename[0] ? state.filename : "(none)");
    }
    return rc;
}

int backend_abort_print(void)
{
    return backend_send_command(DENEB_COMMAND_VERB_ABORT, "{}");
}

int backend_cancel_manual(uint64_t operation)
{
    if (!operation)
        return -1;
    char payload[48];
    snprintf(payload, sizeof(payload), "{\"operation\":\"%" PRIu64 "\"}", operation);
    return backend_send_command(DENEB_COMMAND_VERB_CANCEL_MANUAL, payload);
}

int backend_pause_print(void)
{
    return backend_send_command(DENEB_COMMAND_VERB_PAUSE, "{}");
}

int backend_resume_print(void)
{
    return backend_send_command(DENEB_COMMAND_VERB_RESUME, "{}");
}

int backend_stop_print(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return -1;

    long long now_ms = (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
    if (!deneb_print_stop_guard_begin(&stop_guard, now_ms))
        return 0;

    fprintf(stderr, "backend: stop print command requested\n");
    /* Name the job on the panel, so that a job that started since then goes
     * on. A fault and manual heating have no job to name. */
    char args[80] = "{}";
    if (backend_has_active_print_context() && !state.has_error &&
        (deneb_print_is_job_uuid(state.uuid) || !strcmp(state.uuid, DENEB_PRINT_DEFAULT_JOB_UUID)))
        snprintf(args, sizeof(args), "{\"uuid\":\"%s\"}", state.uuid);
    int result = backend_send_command(DENEB_COMMAND_VERB_ABORT, args);
    if (result != 0) {
        deneb_print_stop_guard_clear(&stop_guard);
        return result;
    }
    return deneb_pending_job_file_clear_after_stop() == 0 ? 0 : BACKEND_STOP_QUEUE_UNCLEARED;
}

void backend_deinit(void)
{
    if (status_socket) {
        zmq_close(status_socket);
        status_socket = NULL;
    }
    if (rpc_socket) {
        zmq_close(rpc_socket);
        rpc_socket = NULL;
    }
    if (zmq_ctx) {
        zmq_ctx_destroy(zmq_ctx);
        zmq_ctx = NULL;
    }
}

#endif /* BACKEND_COMM_STUB */

#ifndef DENEB_STATUS_ONLY
int backend_ack_file_refusal(uint64_t shown)
{
    /* Drain pending status and expire a lost link before submitting the ID.
     * The service checks it again when it processes the request. */
    backend_poll();
    if (!shown || !state.connected || state.file_refusal_id != shown)
        return DENEB_COMMAND_STALE;
    char payload[21];
    snprintf(payload, sizeof(payload), "%" PRIu64, shown);
    return backend_send_command(DENEB_COMMAND_VERB_ACK_FILE_REFUSAL, payload);
}
#endif
