/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Backend ZMQ communication. Adapted from ui/src/backend_comm.c.
 * Connects to native deneb-printsvc.
 */

#include "backend_zmq.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <stdbool.h>
#include "command_format.h"
#include "gcode_command.h"
#include "json_field.h"
#include "json_string.h"
#include "pending_job_dispatch.h"
#include "pending_job_file.h"
#include "print_backend_route.h"
#include "print_history.h"
#include "history_queue.h"
#include "print_job_file.h"
#include "print_state_rules.h"
#include "status_state.h"

#define STOP_INFLIGHT_MS 3000
static deneb_print_stop_guard_t stop_guard;
static char stop_uuid[64];

static const char *live_job_material(const printer_state_t *s)
{
    return s->connected && !s->has_error && s->has_native_active && s->native_active &&
           !deneb_status_state_has_abort_context(s, 0) ? s->job_material : "";
}

size_t backend_zmq_add_job_material(char *json, size_t cap, size_t len)
{
    const printer_state_t *s = backend_zmq_get_state();
    const char *material = live_job_material(s);
    if (!*material || len < 3 || len >= cap || json[len - 1] != '}')
        return len;

    char escaped[2 * sizeof(s->job_material)];
    deneb_json_escape_string(material, escaped, sizeof(escaped));
    if (!*escaped || cap - len < sizeof(",\"job_material\":\"\"") + strlen(escaped))
        return len;
    int n = snprintf(json + len - 1, cap - len + 1, ",\"job_material\":\"%s\"}", escaped);
    if (n < 1 || (size_t)n >= cap - len + 1) {
        memcpy(json + len - 1, "}", 2);
        return len;
    }
    return len + (size_t)n - 1;
}

/* Cura offers Pause for every job that is "printing" and does not show a
 * refusal. It knows both states below, says so and takes the button away. */
void backend_zmq_get_cluster_job_summary(deneb_print_job_summary_t *summary)
{
    backend_zmq_get_job_summary(summary);
    if (!summary->active)
        return;
    const char *label = backend_zmq_get_status_label();
    if (!strcmp(label, "pausing"))
        summary->state = label;
    else if (!strcmp(label, "printing") && backend_zmq_get_state()->pause_unavailable)
        summary->state = DENEB_PRINT_PHASE_NAME_PRE_PRINT;
}

static int pending_dispatch_start_allowed(void *ctx)
{
    (void)ctx;
    return backend_zmq_print_start_allowed();
}

static int pending_confirm_idle(void *ctx)
{
    (void)ctx;
    /* The dispatcher has matched the UUID under the queue lock. Losing a
     * read-only reply must leave Cancel retryable, even after a lost JOB. */
    int rc = backend_zmq_send_command(DENEB_COMMAND_VERB_CHECK_IDLE, "{}");
    return rc == DENEB_COMMAND_UNCONFIRMED ? -1 : rc;
}

static int pending_dispatch_job(void *ctx,
                                const deneb_print_job_start_plan_t *plan)
{
    (void)ctx;
    if (!plan)
        return -1;
    return backend_zmq_send_job(plan);
}

static void (*job_observer)(const printer_state_t *);

void backend_zmq_set_job_observer(void (*observer)(const printer_state_t *))
{
    job_observer = observer;
}

int backend_zmq_send_pending_instruction(const char *uuid, const char *instruction)
{
    deneb_pending_job_dispatch_ops_t ops = {
        NULL,
        pending_dispatch_start_allowed,
        pending_confirm_idle,
        pending_dispatch_job
    };

    fprintf(stderr, "deneb-api: sending pending job instruction=%s\n",
            instruction ? instruction : "(none)");
    return deneb_pending_job_dispatch_uuid(uuid, instruction, &ops);
}

int backend_zmq_print_start_allowed(void)
{
    return deneb_status_state_print_start_allowed(backend_zmq_get_state());
}

int backend_zmq_send_job_action(const char *uuid, const char *verb)
{
    char args[64];
    if (!deneb_print_is_job_uuid(uuid))
        return DENEB_COMMAND_STALE;
    snprintf(args, sizeof(args), "{\"uuid\":\"%s\"}", uuid);
    return backend_zmq_send_command(verb, args);
}

#ifdef BACKEND_ZMQ_STUB

/* ========== STUB IMPLEMENTATION ========== */

#ifdef DENEB_TEST_TRACE_PENDING
#include <unistd.h>
int test_pending_idle(void);

static int trace_command(const char *command)
{
    if (!strcmp(command, DENEB_COMMAND_VERB_PAUSE) && access("still-preparing", F_OK) == 0)
        return DENEB_COMMAND_PREPARING;
    if (!strcmp(command, DENEB_COMMAND_VERB_RESUME) && access("material-asked", F_OK) == 0)
        return DENEB_COMMAND_MATERIAL;
    if (!strcmp(command, DENEB_COMMAND_VERB_RESUME) && access("material-changing", F_OK) == 0)
        return DENEB_COMMAND_CHANGING;
    FILE *trace = fopen("accepted-commands", "a");
    if (!trace || fprintf(trace, "%s\n", command) < 0 || fclose(trace) != 0)
        abort();
    return unlink("lose-pending-reply") == 0 ? DENEB_COMMAND_UNCONFIRMED : 0;
}
#endif

static printer_state_t state = {
    .frame_light_pct = -1,
    .nozzle_temp_cur = 0, .nozzle_temp_set = 0,
    .bed_temp_cur = 0, .bed_temp_set = 0,
    .pos_x = 0, .pos_y = 0, .pos_z = 0, .pos_e = 0,
    .filename = "", .source = "", .uuid = "",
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

int backend_zmq_init(void)
{
    fprintf(stderr, "backend_zmq: stub mode\n");
    deneb_print_stop_guard_init(&stop_guard, STOP_INFLIGHT_MS);
#ifdef DENEB_TEST_TRACE_PENDING
    state.plate_id = access("fixture-occupied-plate", F_OK) == 0 ? 1 : 0;
#endif
    state.connected = true;
    return 0;
}
int backend_zmq_get_fd(void) { return -1; }
bool backend_zmq_poll(void)
{
#ifdef DENEB_TEST_TRACE_PENDING
    bool fault = access("controller-fault", F_OK) == 0;
    state.policy_refused = !fault && access("policy-refusal", F_OK) == 0;
    state.has_error = fault || state.policy_refused;
    state.has_native_active = state.has_native_stop_allowed = state.policy_refused;
    strcpy(state.error_key, state.policy_refused ? "command_fault" : "");
    strcpy(state.error_category, state.policy_refused ? "command" : "");
    strcpy(state.error_detail, state.policy_refused ? "job policy refused G28 on line 3" : "");
    state.connected = access("controller-offline", F_OK) != 0;
    if (!state.connected)
        state.frame_light_pct = -1;
#endif
    return false;
}
const printer_state_t *backend_zmq_get_state(void) { return &state; }
const backend_cluster_fault_t *backend_zmq_get_cluster_fault(void) { return NULL; }
const char *backend_zmq_get_status_event(size_t *len, uint64_t *revision)
{
    static const char event[] = "data: {\"status\":\"idle\",\"connected\":true"
#ifdef DENEB_RAM_PREVIEW
        ",\"has_error\":false,\"nozzle_temp_cur\":0,\"bed_temp_cur\":0"
#endif
        "}\n\n";
    *len = sizeof(event) - 1;
    *revision = 1;
    return event;
}
const char *backend_zmq_get_status_label(void)
{
    return deneb_print_status_label_with_req(
        state.connected, state.has_error, state.is_paused, state.is_printing,
        state.current_req, state.has_native_active && state.native_active);
}
void backend_zmq_get_job_summary(deneb_print_job_summary_t *summary)
{
    bool paused = state.is_paused;
    const char *uuid = state.uuid;
#ifdef DENEB_TEST_TRACE_PENDING
    paused = paused || access("paused-job", F_OK) == 0;
    if (paused)
        uuid = access("replacement-job", F_OK) == 0 ?
            "22222222-2222-4333-8aaa-bbbbbbbbbbbb" :
            "11111111-2222-4333-8aaa-bbbbbbbbbbbb";
#endif
    deneb_print_job_summary_init(summary, state.filename, uuid,
                                 state.source, state.has_error && !backend_zmq_print_start_allowed(),
                                 paused, state.is_printing,
                                 state.time_total, state.time_left,
                                 state.progress);
}
void backend_zmq_get_printer_status_response(
    deneb_printer_status_response_t *status)
{
    deneb_printer_status_response_init(status);
    if (!status)
        return;

    status->nozzle_temp_cur = state.nozzle_temp_cur;
    status->nozzle_temp_set = state.nozzle_temp_set;
    status->bed_temp_cur = state.bed_temp_cur;
    status->bed_temp_set = state.bed_temp_set;
    status->nozzle_temp_missing = state.nozzle_temp_missing;
    status->bed_temp_missing = state.bed_temp_missing;
    status->frame_light_pct = state.frame_light_pct;
    status->pos_x = state.pos_x;
    status->pos_y = state.pos_y;
    status->pos_z = state.pos_z;
    status->connected = state.connected;
    status->plate_waiting = state.connected && state.plate_id;
    status->is_printing = state.is_printing;
    status->is_paused = state.is_paused;
    status->resume_needs_stop = state.resume_needs_stop;
    status->pause_unavailable = state.pause_unavailable;
    status->has_error = state.has_error;
    status->native_active = state.native_active;
    status->native_stop_allowed = state.native_stop_allowed;
    status->has_native_active = state.has_native_active;
    status->has_native_stop_allowed = state.has_native_stop_allowed;
    status->manual_action_allowed = backend_zmq_manual_action_allowed();
    status->print_start_allowed = backend_zmq_print_start_allowed();
    status->topcap_present = state.topcap_present;
    status->topcap_temp_cur = state.topcap_temp_cur;
    status->firmware = state.firmware;
    status->file_refusal_id = state.file_refusal_id;
    status->job_run = state.job_run;
    status->machine_type = state.machine_type;
    status->pcb_id = state.pcb_id;
    status->pcb_id_valid = state.pcb_id_valid;
    status->progress = state.progress;
    status->time_total = state.time_total;
    status->time_left = state.time_left;
    status->filename = state.filename;
    status->status_label = backend_zmq_get_status_label();
    status->error_key = state.error_key;
    status->error_category = state.error_category;
    status->error_detail = state.error_detail;
}
int backend_zmq_has_active_job(void)
{
    deneb_print_job_summary_t summary;

    backend_zmq_get_job_summary(&summary);
    return summary.active;
}
int backend_zmq_manual_action_allowed(void)
{
#ifdef DENEB_RAM_PREVIEW
    return 0;
#endif
    return !deneb_status_state_manual_busy(&state) &&
        deneb_print_manual_action_allowed(state.connected, state.has_error,
                                             state.is_paused,
                                             state.is_printing);
}
deneb_print_backend_t backend_zmq_get_print_backend(void) { return backend_route.backend; }
const char *backend_zmq_get_print_backend_name(void) { return deneb_print_backend_name(backend_route.backend); }
const char *backend_zmq_get_print_backend_status_url(void) { return backend_route.status_url; }
const char *backend_zmq_get_print_backend_command_url(void) { return backend_route.command_url; }
int backend_zmq_send_command(const char *cmd, const char *args)
{
#ifdef DENEB_TEST_TRACE_PENDING
    if (!strcmp(cmd, DENEB_COMMAND_VERB_CHECK_IDLE))
        return test_pending_idle();
    if (!strcmp(cmd, DENEB_COMMAND_VERB_ABORT))
        return backend_zmq_abort();
    if (!strcmp(cmd, DENEB_COMMAND_VERB_RESUME))
        return backend_zmq_resume();
    if (!strcmp(cmd, DENEB_COMMAND_VERB_PAUSE))
        return trace_command(cmd);
#endif
    (void)cmd;
    (void)args;
    return 0;
}
int backend_zmq_send_gcode(const char *gcode)
{
#ifdef DENEB_TEST_TRACE_PENDING
    char expected[32];
    for (int level = 0; level <= 100; ++level) {
        if (!deneb_gcode_format_frame_light(level, expected, sizeof(expected)) &&
            !strcmp(gcode, expected)) {
            state.frame_light_pct = level;
            return trace_command(gcode);
        }
    }
#else
    (void)gcode;
#endif
    return 0;
}
int backend_zmq_send_gcodes(const char *const *gcodes, size_t count) { (void)gcodes; (void)count; return 0; }
int backend_zmq_send_macro(const char *macro) { (void)macro; return 0; }
int backend_zmq_send_job(const deneb_print_job_start_plan_t *plan)
{
    (void)plan;
#ifdef DENEB_TEST_TRACE_PENDING
    return trace_command("JOB");
#else
    return 0;
#endif
}
int backend_zmq_pause(void) { return backend_zmq_send_command(DENEB_COMMAND_VERB_PAUSE, "{}"); }
int backend_zmq_resume(void)
{
#ifdef DENEB_TEST_TRACE_PENDING
    return access("paused-job", F_OK) == 0 ? trace_command("RESUME") : -1;
#else
    return 0;
#endif
}
int backend_zmq_abort(void)
{
#ifdef DENEB_TEST_TRACE_PENDING
    if (unlink("refuse-idle-abort") == 0)
        return -1;
    if (unlink("service-starting") == 0)
        return DENEB_COMMAND_NOTHING_STOPPED;
    return trace_command("ABORT");
#else
    return 0;
#endif
}
void backend_zmq_deinit(void) {}

#else /* ========== REAL ZMQ IMPLEMENTATION ========== */

#include "controller_fault.h"
#include <fcntl.h>
#include <unistd.h>
#include <zmq.h>
#include <errno.h>

#define STATUS_TOPIC "10001"
#define MAX_STATUS_MSGS 64
#define MAX_STATUS_FRAME_SIZE 2048
#define STATUS_QUEUE_HWM 4
/* Fits the largest event plus SSE framing: every string escaped to its
 * limit, every float at -FLT_MAX, every int at INT_MIN and a full route
 * (test_worst_case_status_event). An event that does not fit is not served,
 * which drops every SSE client. */
/* Allow for three escaped fault strings and their JSON keys. */
#define STATUS_EVENT_CAP (2048 + 512 + sizeof("data: \n\n") - 1)

static deneb_print_backend_route_t backend_route;

static void *zmq_ctx = NULL;
static void *status_sock = NULL;
static void *rpc_sock = NULL;
static printer_state_t state;
static backend_cluster_fault_t cluster_fault;

const backend_cluster_fault_t *backend_zmq_get_cluster_fault(void)
{
    return state.connected && state.has_error && cluster_fault.uuid[0] ? &cluster_fault : NULL;
}

/* Observe every accepted publication, including recoveries between client
 * polls. The Connect fault timestamp is monotonic seconds as a string. */
static void observe_cluster_fault(time_t now)
{
    const deneb_controller_fault_t *ref = state.has_error ?
        deneb_controller_fault(state.error_key, state.error_detail) : NULL;
    if (!ref) {
        cluster_fault.uuid[0] = '\0';
        return;
    }
    if (cluster_fault.uuid[0] && !strcmp(cluster_fault.code, ref->cluster_code))
        return;

    cluster_fault.uuid[0] = '\0';
    int fd = open("/proc/sys/kernel/random/uuid", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return;
    char uuid[37] = {0};
    ssize_t n = read(fd, uuid, sizeof(uuid) - 1);
    close(fd);
    if (n != 36 || !deneb_print_is_job_uuid(uuid))
        return;
    memcpy(cluster_fault.uuid, uuid, sizeof(uuid));
    cluster_fault.code = ref->cluster_code;
    cluster_fault.message = ref->message;
    snprintf(cluster_fault.timestamp, sizeof(cluster_fault.timestamp), "%lld", (long long)now);
}

static char *status_event;
static size_t status_event_len;
static uint64_t status_revision = 1;
static unsigned history_revision;
static uint64_t serialized_revision;
static int had_previous_status = 0;
static printer_state_t previous_state;
static deneb_print_preheat_tracker_t preheat_tracker;
static time_t current_print_start_time = 0;
static char retained_print_filename[128];

/* The service clears its active job at completion. Keep only an observed
 * print and require the service's terminal UUID before reporting it. */
static struct {
    char uuid[64], name[128], cloud_job_id[96];
    time_t started;
    int total, left;
    uint64_t plate_id;
} cleanup_job;

static void track_cleanup_job(const printer_state_t *curr,
                              const deneb_status_transition_t *transition)
{
    if (transition->print_started && current_print_start_time > 0 &&
        deneb_print_is_job_uuid(curr->uuid)) {
        memset(&cleanup_job, 0, sizeof(cleanup_job));
        cleanup_job.started = current_print_start_time;
        memcpy(cleanup_job.uuid, curr->uuid, sizeof(cleanup_job.uuid));
        memcpy(cleanup_job.cloud_job_id, curr->cloud_job_id, sizeof(cleanup_job.cloud_job_id));
    }
    if (!cleanup_job.started)
        return;
    if (curr->is_printing && !cleanup_job.plate_id && !strcmp(curr->uuid, cleanup_job.uuid)) {
        /* Aborting may have already removed the display name. */
        if (curr->filename[0])
            memcpy(cleanup_job.name, curr->filename, sizeof(cleanup_job.name));
        cleanup_job.total = curr->time_total;
        cleanup_job.left = curr->time_left;
    } else if (curr->plate_id && !strcmp(curr->plate_job_uuid, cleanup_job.uuid) &&
               (!cleanup_job.plate_id || cleanup_job.plate_id == curr->plate_id)) {
        cleanup_job.plate_id = curr->plate_id;
        if (!strcmp(transition->completion_label, "completed")) {
            cleanup_job.left = 0;
        } else if (!strcmp(transition->completion_label, "stopped") ||
                   deneb_status_state_stop_reason(curr)) {
            /* Cura 5.13 needs wait_cleanup for its removal prompt and
             * elapsed < total for Aborted. Reserve one second only in
             * this snapshot if the estimate is absent or exhausted. */
            if (cleanup_job.total < 1)
                cleanup_job.total = 1;
            if (cleanup_job.left < 1)
                cleanup_job.left = 1;
        }
    } else {
        memset(&cleanup_job, 0, sizeof(cleanup_job));
    }
}

static void append_print_history(const printer_state_t *prev,
                                 const char *completion_label);

static void retain_backend_filename(const char *path)
{
    if (!path || !*path)
        return;

    deneb_pending_job_file_display_value(path, retained_print_filename,
                                         sizeof(retained_print_filename));
    if (strcmp(state.filename, retained_print_filename) != 0) {
        snprintf(state.filename, sizeof(state.filename), "%s", retained_print_filename);
        ++status_revision;
    }
    fprintf(stderr, "backend_zmq: job command path retained as active filename=%s\n",
            state.filename[0] ? state.filename : "(none)");
}

static void log_status_transition(const printer_state_t *curr)
{
    deneb_status_transition_t transition;

    if (!had_previous_status) {
        /* A job already in progress may have started on a different card.
         * Only an observed idle-to-printing transition can pin approval. */
        previous_state = *curr;
        had_previous_status = 1;
        return;
    }

    if (deneb_status_state_transition_from_pair(
            &transition, &previous_state, curr) != 0)
        return;

    if (transition.req_changed)
        fprintf(stderr, "deneb-api: printer req changed: \"%s\" -> \"%s\"\n",
                previous_state.current_req[0] ? previous_state.current_req : "none",
                curr->current_req[0] ? curr->current_req : "none");

    if (transition.print_resumed)
        fprintf(stderr, "deneb-api: print resumed (filename=%s)\n", curr->filename[0] ? curr->filename : "(unknown)");
    if (transition.print_paused)
        fprintf(stderr, "deneb-api: print paused (filename=%s)\n", curr->filename[0] ? curr->filename : "(unknown)");

    if (transition.print_ended) {
        if (strcmp(transition.completion_label, "error") == 0)
            fprintf(stderr, "deneb-api: print ended with error (filename=%s)\n", previous_state.filename[0] ? previous_state.filename : "(unknown)");
        else if (strcmp(transition.completion_label, "completed") == 0)
            fprintf(stderr, "deneb-api: print completed (filename=%s)\n", previous_state.filename[0] ? previous_state.filename : "(unknown)");
        else
            fprintf(stderr, "deneb-api: print stopped before completion (filename=%s)\n", previous_state.filename[0] ? previous_state.filename : "(unknown)");

        append_print_history(&previous_state, transition.completion_label);
        deneb_print_preheat_tracker_init(&preheat_tracker);
    }

    if (transition.print_started) {
#ifdef DENEB_IMAGE_STORAGE
        history_queue_begin();
#endif
        fprintf(stderr, "deneb-api: print started (filename=%s, req=%s)\n",
                curr->filename[0] ? curr->filename : "(unknown)",
                curr->current_req[0] ? curr->current_req : "unknown");
        current_print_start_time = time(NULL);
    }
    track_cleanup_job(curr, &transition);

    int preheat_events =
        deneb_status_state_preheat_events(curr, &preheat_tracker);

    if (preheat_events & DENEB_PRINT_PREHEAT_EVENT_TARGETS_ACTIVE) {
        fprintf(stderr, "deneb-api: print preheating targets active: bed=%0.1fC(nozzle=%0.1fC)\n",
                curr->bed_temp_set, curr->nozzle_temp_set);
    }

    if (preheat_events & DENEB_PRINT_PREHEAT_EVENT_TARGETS_READY) {
        fprintf(stderr, "deneb-api: preheat targets reached: bed=%0.1fC(nozzle=%0.1fC)\n",
                curr->bed_temp_cur, curr->nozzle_temp_cur);
    }

    previous_state = *curr;
}

static void append_print_history(const printer_state_t *prev,
                                 const char *completion_label)
{
    deneb_print_history_entry_t entry;

    memset(&entry, 0, sizeof(entry));
    entry.name = prev->filename;
    entry.uuid = prev->uuid;
    entry.source = prev->source;
    entry.state = completion_label && completion_label[0] ?
        completion_label : "stopped";
    entry.time_total = prev->time_total;
    entry.time_elapsed = deneb_print_elapsed_seconds(prev->time_total,
                                                     prev->time_left);
    entry.progress = prev->progress;
    entry.started_at = (long long)current_print_start_time;
    entry.finished_at = (long long)time(NULL);
#ifdef DENEB_IMAGE_STORAGE
    history_queue_finish(&entry);
#else
    if (deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry) != 0)
        fprintf(stderr, "deneb-api: failed to save completed print history\n");
#endif
    current_print_start_time = 0;
}

static int create_rpc_socket(void)
{
#ifdef DENEB_RAM_PREVIEW
    /* The initial connection and all reconnects subscribe to status only. */
    return 0;
#else
    rpc_sock = zmq_socket(zmq_ctx, ZMQ_REQ);
    if (!rpc_sock) return -1;
    if (zmq_connect(rpc_sock, backend_route.command_url) < 0) {
        zmq_close(rpc_sock);
        rpc_sock = NULL;
        return -1;
    }

    int timeout = 1000;
    zmq_setsockopt(rpc_sock, ZMQ_RCVTIMEO, &timeout, sizeof(timeout));
    zmq_setsockopt(rpc_sock, ZMQ_SNDTIMEO, &timeout, sizeof(timeout));
    return 0;
#endif
}

static void reset_rpc_socket(void)
{
    if (rpc_sock) {
        zmq_close(rpc_sock);
        rpc_sock = NULL;
    }
    if (zmq_ctx) create_rpc_socket();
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

static const char *live_job_warning(const printer_state_t *s)
{
    return s->connected && !s->has_error && s->has_native_active && s->native_active &&
           !deneb_status_state_has_abort_context(s, 0) ? s->job_warning : "";
}

/* The SSE number format distinguishes positive and negative zero. */
static bool status_number_changed(float current, float previous)
{
    return memcmp(&current, &previous, sizeof(current)) != 0;
}

/* Compare the status fields sent to SSE clients, ignoring freshness timestamps
 * and fields used only by other consumers. */
static bool status_fields_changed(const printer_state_t *prev)
{
    return status_number_changed(state.nozzle_temp_cur, prev->nozzle_temp_cur) ||
           status_number_changed(state.nozzle_temp_set, prev->nozzle_temp_set) ||
           status_number_changed(state.bed_temp_cur, prev->bed_temp_cur) ||
           status_number_changed(state.bed_temp_set, prev->bed_temp_set) ||
           state.nozzle_temp_missing != prev->nozzle_temp_missing ||
           state.bed_temp_missing != prev->bed_temp_missing ||
           state.print_interrupted != prev->print_interrupted ||
           !!state.plate_id != !!prev->plate_id ||
           status_number_changed(state.topcap_temp_cur, prev->topcap_temp_cur) ||
           state.topcap_present != prev->topcap_present ||
           state.frame_light_pct != prev->frame_light_pct ||
           status_number_changed(state.pos_x, prev->pos_x) ||
           status_number_changed(state.pos_y, prev->pos_y) ||
           status_number_changed(state.pos_z, prev->pos_z) ||
           status_number_changed(state.progress, prev->progress) ||
           strcmp(live_job_material(&state), live_job_material(prev)) != 0 ||
           state.time_total != prev->time_total || state.time_left != prev->time_left ||
           deneb_status_state_print_start_allowed(&state) != deneb_status_state_print_start_allowed(prev) ||
           strcmp(state.filename, prev->filename) != 0 ||
           strcmp(live_job_warning(&state), live_job_warning(prev)) != 0 ||
           strcmp(state.current_req, prev->current_req) != 0 ||
           state.file_refusal_id != prev->file_refusal_id ||
           state.job_run != prev->job_run ||
           strcmp(state.firmware, prev->firmware) != 0 ||
           strcmp(state.machine_type, prev->machine_type) != 0 ||
           state.pcb_id != prev->pcb_id || state.pcb_id_valid != prev->pcb_id_valid ||
           state.is_printing != prev->is_printing || state.is_paused != prev->is_paused ||
           state.resume_needs_stop != prev->resume_needs_stop ||
           state.pause_unavailable != prev->pause_unavailable ||
           state.has_error != prev->has_error || state.connected != prev->connected ||
           (state.has_error && (strcmp(state.error_key, prev->error_key) ||
                                strcmp(state.error_category, prev->error_category) ||
                                strcmp(state.error_detail, prev->error_detail))) ||
           (state.has_native_active && state.native_active) !=
               (prev->has_native_active && prev->native_active) ||
           (state.has_native_stop_allowed && state.native_stop_allowed) !=
               (prev->has_native_stop_allowed && prev->native_stop_allowed) ||
           state.manual_state != prev->manual_state;
}

static size_t serialize_status_event(char *event)
{
    char escaped_filename[sizeof(state.filename) * 2 + 1];
    char refusal[48] = "";
    char run[40] = "";
    char escaped_firmware[sizeof(state.firmware) * 2 + 1];
    char escaped_machine_type[sizeof(state.machine_type) * 2 + 1];
    char route_fields[256];
    char fault[512] = "";
    const char *status = backend_zmq_get_status_label();

    if (state.has_error) {
        char key[sizeof(state.error_key) * 2], category[sizeof(state.error_category) * 2];
        char detail[sizeof(state.error_detail) * 2], help[DENEB_FAULT_HELP_CAP];
        deneb_json_escape_string(state.error_key, key, sizeof(key));
        deneb_json_escape_string(state.error_category, category, sizeof(category));
        deneb_json_escape_string(state.error_detail, detail, sizeof(detail));
        deneb_printer_status_response_fault_help(state.error_key, state.error_category,
                                                 state.error_detail, help, sizeof(help));
        snprintf(fault, sizeof(fault),
                 "\"diagnostics\":{\"error_key\":\"%s\",\"error_category\":\"%s\","
                 "\"error_detail\":\"%s\"%s},", key, category, detail, help);
    }
    deneb_json_escape_string(state.filename, escaped_filename, sizeof(escaped_filename));
    if (state.connected && state.has_error && state.file_refusal_id)
        snprintf(refusal, sizeof(refusal), "\"file_refusal_id\":\"%" PRIu64 "\",",
                 state.file_refusal_id);
    if (state.connected && state.job_run)
        snprintf(run, sizeof(run), "\"job_run\":\"%" PRIu64 "\",", state.job_run);
    deneb_json_escape_string(state.firmware, escaped_firmware,
                             sizeof(escaped_firmware));
    deneb_json_escape_string(state.machine_type, escaped_machine_type,
                             sizeof(escaped_machine_type));
    if (deneb_print_backend_route_json_fields(&backend_route, route_fields,
                                              sizeof(route_fields)) < 0)
        snprintf(route_fields, sizeof(route_fields),
                 "\"print_backend\":\"unknown\"");

    int n = snprintf(event, STATUS_EVENT_CAP,
        "data: {\"nozzle_temp_cur\":%.1f,\"nozzle_temp_set\":%.1f,"
        "\"bed_temp_cur\":%.1f,\"bed_temp_set\":%.1f,%s%s%s"
        "\"history_revision\":%u,"
        "\"topcap_temp_cur\":%.1f,\"topcap_present\":%s,"
        "\"frame_light_pct\":%d,"
        "\"pos_x\":%.1f,\"pos_y\":%.1f,\"pos_z\":%.1f,"
        "\"progress\":%.1f,\"time_total\":%d,\"time_left\":%d,"
        "\"plate_waiting\":%s,\"print_start_allowed\":%s,"
        "\"filename\":\"%s\",\"status\":\"%s\","
        "%s%s\"firmware\":\"%s\",\"machine_type\":\"%s\","
        "\"pcb_id\":%d,\"pcb_id_valid\":%s,"
        "\"controller_identity\":\"%s\","
        "\"is_printing\":%s,\"is_paused\":%s,%s\"has_error\":%s,"
        "\"connected\":%s,\"native_active\":%s,"
        "\"native_stop_allowed\":%s,\"manual_action_allowed\":%s,%s%s}\n\n",
        state.nozzle_temp_cur, state.nozzle_temp_set,
        state.bed_temp_cur, state.bed_temp_set,
        state.nozzle_temp_missing ? "\"nozzle_temp_missing\":true," : "",
        state.bed_temp_missing ? "\"bed_temp_missing\":true," : "",
        state.print_interrupted ? "\"print_interrupted\":true," : "",
        history_revision,
        state.topcap_temp_cur, state.topcap_present ? "true" : "false",
        state.frame_light_pct, state.pos_x, state.pos_y, state.pos_z,
        state.progress, state.time_total, state.time_left,
        state.connected && state.plate_id ? "true" : "false",
        backend_zmq_print_start_allowed() ? "true" : "false",
        escaped_filename,
        status,
        refusal, run, escaped_firmware,
        escaped_machine_type,
        state.pcb_id,
        state.pcb_id_valid ? "true" : "false",
        deneb_printer_status_response_identity_state(
            state.firmware, state.machine_type, state.pcb_id_valid),
        state.is_printing ? "true" : "false",
        state.is_paused ? "true" : "false",
        state.connected && state.is_paused && state.resume_needs_stop ?
            "\"resume_needs_stop\":true," :
        state.connected && state.pause_unavailable ? "\"pause_unavailable\":true," : "",
        state.has_error ? "true" : "false",
        state.connected ? "true" : "false",
        state.has_native_active && state.native_active ? "true" : "false",
        state.has_native_stop_allowed && state.native_stop_allowed ?
            "true" : "false",
        backend_zmq_manual_action_allowed() ? "true" : "false",
        fault, route_fields);

    if (n <= 2 || (size_t)n >= STATUS_EVENT_CAP)
        return 0;
    /* Reserve both event delimiters when extending the JSON object. */
    size_t len = deneb_printer_status_response_add_warning(
        event, STATUS_EVENT_CAP - 2, (size_t)n - 2, live_job_warning(&state));
    memcpy(event + len, "\n\n", 3);
    return len + 2;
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

int backend_zmq_init(void)
{
    deneb_status_state_init(&state);
    deneb_print_stop_guard_init(&stop_guard, STOP_INFLIGHT_MS);
    deneb_print_preheat_tracker_init(&preheat_tracker);
    cluster_fault.uuid[0] = '\0';
    backend_route = deneb_print_backend_route_detect();
#ifdef DENEB_RAM_PREVIEW
    backend_route.command_url = "";
#endif

    zmq_ctx = zmq_ctx_new();
    if (!zmq_ctx) return -1;
    configure_zmq_context(zmq_ctx);

    /* Status SUB socket */
    status_sock = zmq_socket(zmq_ctx, ZMQ_SUB);
    if (!status_sock) goto fail;
    configure_status_socket(status_sock);
    if (zmq_connect(status_sock, backend_route.status_url) < 0) goto fail;
    if (zmq_setsockopt(status_sock, ZMQ_SUBSCRIBE, STATUS_TOPIC, strlen(STATUS_TOPIC)) < 0) goto fail;
    if (backend_zmq_get_fd() < 0) goto fail;

    /* RPC REQ socket */
    if (create_rpc_socket() < 0) goto fail;

    fprintf(stderr, "backend_zmq: selected %s print backend, using %s (status) and %s (rpc)\n",
            deneb_print_backend_name(backend_route.backend),
            backend_route.status_url, backend_route.command_url);
    /* Only a valid status frame confirms the printer is online. */
    ++status_revision;
    return 0;

fail:
    backend_zmq_deinit();
    return -1;
}

int backend_zmq_get_fd(void)
{
    if (!status_sock) return -1;
    int fd = -1;
    size_t fd_size = sizeof(fd);
    zmq_getsockopt(status_sock, ZMQ_FD, &fd, &fd_size);
    return fd;
}

static bool status_readable(void)
{
    int events;
    size_t length = sizeof(events);
    return zmq_getsockopt(status_sock, ZMQ_EVENTS, &events, &length) == 0 &&
           (events & ZMQ_POLLIN);
}

bool backend_zmq_poll(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
#ifdef DENEB_IMAGE_STORAGE
    unsigned retired = history_queue_retry(now.tv_sec);
    if (retired != history_revision) {
        history_revision = retired;
        ++status_revision;
    }
#endif
    if (deneb_status_state_expire(&state, (uint32_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000))) {
        state.frame_light_pct = -1;
        cluster_fault.uuid[0] = '\0';
        ++status_revision;
    }
    if (!status_sock) return false;

    /* ZMQ_FD is edge-triggered. Refresh ZMQ_EVENTS after each receive,
     * including the last one in a full batch. */
    bool readable = status_readable();
    for (int i = 0; i < MAX_STATUS_MSGS && readable; i++, readable = status_readable()) {
        zmq_msg_t msg;
        zmq_msg_init(&msg);
        int rc = zmq_msg_recv(&msg, status_sock, ZMQ_DONTWAIT);
        if (rc < 0) {
            zmq_msg_close(&msg);
            return status_readable();
        }

        const char *data = (const char *)zmq_msg_data(&msg);
        size_t len = zmq_msg_size(&msg);

        /* Skip topic prefix "10001<" */
        if (len >= MAX_STATUS_FRAME_SIZE || len <= 6 ||
            memcmp(data, "10001<", 6) != 0) {
            zmq_msg_close(&msg);
            continue;
        }
        {
            printer_state_t prev = state;
            struct timespec ts;
            uint32_t now_ms;

            clock_gettime(CLOCK_MONOTONIC, &ts);
            now_ms = (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
            if (deneb_status_state_apply_json_span(&state, &prev, data + 6, len - 6,
                                                   retained_print_filename,
                                                   sizeof(retained_print_filename),
                                                   &stop_guard, now_ms) != 0) {
                zmq_msg_close(&msg);
                continue;
            }

            observe_cluster_fault(ts.tv_sec);
            if (status_fields_changed(&prev))
                ++status_revision;
            if (job_observer)
                job_observer(&state);
            log_status_transition(&state);
        }

        zmq_msg_close(&msg);
    }
    return readable;
}

const printer_state_t *backend_zmq_get_state(void)
{
    return &state;
}

const char *backend_zmq_get_status_event(size_t *len, uint64_t *revision)
{
    if (serialized_revision != status_revision) {
        if (!status_event)
            status_event = malloc(STATUS_EVENT_CAP);
        if (!status_event)
            return NULL;
        status_event_len = serialize_status_event(status_event);
        if (status_event_len > 2) {
            /* Keep the final two SSE delimiters outside the JSON budget. */
            size_t n = backend_zmq_add_job_material(
                status_event, STATUS_EVENT_CAP - 2, status_event_len - 2);
            memcpy(status_event + n, "\n\n", 3);
            status_event_len = n + 2;
        }
        serialized_revision = status_revision;
    }
    if (!status_event_len)
        return NULL;

    *len = status_event_len;
    *revision = serialized_revision;
    return status_event;
}

const char *backend_zmq_get_status_label(void)
{
    return deneb_print_status_label_with_req(
        state.connected, state.has_error, state.is_paused, state.is_printing,
        state.current_req, state.has_native_active && state.native_active);
}

void backend_zmq_get_job_summary(deneb_print_job_summary_t *summary)
{
    int native_active = state.has_native_active && state.native_active;

    deneb_print_job_summary_init(summary, state.filename, state.uuid,
                                 state.source, state.has_error && !backend_zmq_print_start_allowed(),
                                 state.is_paused,
                                 state.is_printing || native_active,
                                 state.time_total, state.time_left,
                                 state.progress);
    if (summary) {
        summary->created_at = (long long)current_print_start_time;
        summary->cloud_job_id = state.cloud_job_id;
        if (native_active && !state.is_printing && !state.is_paused &&
            !state.has_error && deneb_print_req_is_lifecycle(state.current_req)) {
            summary->state = DENEB_PRINT_PHASE_NAME_PRE_PRINT;
            summary->started = 1;
        }
    }
}

void backend_zmq_get_printer_status_response(
    deneb_printer_status_response_t *status)
{
    deneb_printer_status_response_init(status);
    if (!status)
        return;

    status->nozzle_temp_cur = state.nozzle_temp_cur;
    status->nozzle_temp_set = state.nozzle_temp_set;
    status->bed_temp_cur = state.bed_temp_cur;
    status->bed_temp_set = state.bed_temp_set;
    status->nozzle_temp_missing = state.nozzle_temp_missing;
    status->bed_temp_missing = state.bed_temp_missing;
    status->frame_light_pct = state.frame_light_pct;
    status->pos_x = state.pos_x;
    status->pos_y = state.pos_y;
    status->pos_z = state.pos_z;
    status->connected = state.connected;
    status->plate_waiting = state.connected && state.plate_id;
    status->is_printing = state.is_printing;
    status->is_paused = state.is_paused;
    status->resume_needs_stop = state.resume_needs_stop;
    status->pause_unavailable = state.pause_unavailable;
    status->has_error = state.has_error;
    status->native_active = state.native_active;
    status->native_stop_allowed = state.native_stop_allowed;
    status->has_native_active = state.has_native_active;
    status->has_native_stop_allowed = state.has_native_stop_allowed;
    status->manual_action_allowed = backend_zmq_manual_action_allowed();
    status->print_start_allowed = backend_zmq_print_start_allowed();
    status->topcap_present = state.topcap_present;
    status->topcap_temp_cur = state.topcap_temp_cur;
    status->firmware = state.firmware;
    status->machine_type = state.machine_type;
    status->pcb_id = state.pcb_id;
    status->pcb_id_valid = state.pcb_id_valid;
    status->progress = state.progress;
    status->time_total = state.time_total;
    status->time_left = state.time_left;
    status->filename = state.filename;
    status->status_label = backend_zmq_get_status_label();
    status->file_refusal_id = state.file_refusal_id;
    status->job_run = state.job_run;
    status->error_key = state.error_key;
    status->error_category = state.error_category;
    status->error_detail = state.error_detail;
    status->job_warning = live_job_warning(&state);
    status->flow_last_response = state.flow_last_response;
    status->history_revision = history_revision;
    status->flow_inflight = state.flow_inflight;
    status->flow_sent = state.flow_sent;
    status->flow_ack = state.flow_ack;
    status->flow_resend = state.flow_resend;
    status->flow_reject = state.flow_reject;
    status->job_line_number = state.job_line_number;
}

int backend_zmq_has_active_job(void)
{
    deneb_print_job_summary_t summary;

    backend_zmq_get_job_summary(&summary);
    return summary.active;
}

int backend_zmq_manual_action_allowed(void)
{
#ifdef DENEB_RAM_PREVIEW
    return 0;
#endif
    return !deneb_status_state_manual_busy(&state) &&
        deneb_print_manual_action_allowed(state.connected, state.has_error,
                                             state.is_paused,
                                             state.is_printing);
}

deneb_print_backend_t backend_zmq_get_print_backend(void)
{
    return backend_route.backend;
}

const char *backend_zmq_get_print_backend_name(void)
{
    return deneb_print_backend_name(backend_route.backend);
}

const char *backend_zmq_get_print_backend_status_url(void)
{
    return backend_route.status_url;
}

const char *backend_zmq_get_print_backend_command_url(void)
{
    return backend_route.command_url;
}

static int backend_zmq_send_frame(const char *buf, size_t len)
{
    if (!rpc_sock) return -1;
    int rc = zmq_send(rpc_sock, buf, len, 0);
    if (rc < 0) {
        reset_rpc_socket();
        return -1;
    }

    /* Wait for reply */
    zmq_msg_t reply;
    zmq_msg_init(&reply);
    rc = zmq_msg_recv(&reply, rpc_sock, 0);
    int result = rc < 0 ? DENEB_COMMAND_UNCONFIRMED :
        deneb_command_reply_result(zmq_msg_data(&reply), zmq_msg_size(&reply));
    zmq_msg_close(&reply);
    if (rc < 0)
        reset_rpc_socket();
    return result;
}

int backend_zmq_send_command(const char *cmd, const char *args)
{
    char buf[4096];
    deneb_command_frame_plan_t plan;
    int len;

    if (!rpc_sock || !cmd || !*cmd) return -1;
    len = deneb_command_plan_frame(cmd, args, buf, sizeof(buf), &plan);
    if (len < 0 || (size_t)len >= sizeof(buf)) {
        fprintf(stderr, "backend_zmq: rpc payload too large\n");
        return -1;
    }
    int rc = backend_zmq_send_frame(buf, (size_t)len);
    if (rc == 0 && plan.has_job_path)
        retain_backend_filename(plan.job_path);
    return rc;
}

int backend_zmq_send_gcode(const char *gcode)
{
    const char *lines[] = {gcode};
    return backend_zmq_send_gcodes(lines, 1);
}

int backend_zmq_send_gcodes(const char *const *gcodes, size_t count)
{
    char buf[512];
    int len;

    len = deneb_command_format_gcode(gcodes, count, buf, sizeof(buf));
    if (len < 0) {
        fprintf(stderr, "backend_zmq: gcode payload too large\n");
        return -1;
    }

    return backend_zmq_send_frame(buf, (size_t)len);
}

int backend_zmq_send_macro(const char *macro)
{
    char buf[512];
    int len = deneb_command_format_macro(macro, buf, sizeof(buf));
    if (len < 0) {
        fprintf(stderr, "backend_zmq: macro payload too large\n");
        return -1;
    }
    return backend_zmq_send_frame(buf, (size_t)len);
}

int backend_zmq_send_job(const deneb_print_job_start_plan_t *plan)
{
    char buf[4096];
    int len = deneb_command_format_job(plan, buf, sizeof(buf));
    if (len < 0) {
        fprintf(stderr, "backend_zmq: job payload too large\n");
        return -1;
    }
    int rc = backend_zmq_send_frame(buf, (size_t)len);
    if (rc == 0)
        retain_backend_filename(plan->path);
    return rc;
}

int backend_zmq_pause(void)
{
    return backend_zmq_send_command(DENEB_COMMAND_VERB_PAUSE, "{}");
}

int backend_zmq_resume(void)
{
    return backend_zmq_send_command(DENEB_COMMAND_VERB_RESUME, "{}");
}

int backend_zmq_abort(void)
{
    return backend_zmq_send_command(DENEB_COMMAND_VERB_ABORT, "{}");
}

void backend_zmq_deinit(void)
{
#ifdef DENEB_IMAGE_STORAGE
    history_queue_close();
#endif
    had_previous_status = 0;
    current_print_start_time = 0;
    memset(&cleanup_job, 0, sizeof(cleanup_job));
    if (status_sock) { zmq_close(status_sock); status_sock = NULL; }
    if (rpc_sock) { zmq_close(rpc_sock); rpc_sock = NULL; }
    if (zmq_ctx) { zmq_ctx_term(zmq_ctx); zmq_ctx = NULL; }
    free(status_event);
    status_event = NULL;
    serialized_revision = 0;
}

#endif /* BACKEND_ZMQ_STUB */

bool backend_zmq_awaiting_removal(void)
{
#ifdef DENEB_TEST_TRACE_PENDING
    state.plate_id = access("occupied-plate", F_OK) == 0 ? 123456789 : 0;
#endif
    return state.plate_id != 0;
}

const char *backend_zmq_get_client_status_label(void)
{
    const char *label = backend_zmq_get_status_label();
    /* The service can end a job like Stop does. Its reason must not hide the
     * plate that waits. */
    bool ended = !strcmp(label, "idle") ||
                 (state.connected && deneb_status_state_stop_reason(&state));
    return backend_zmq_awaiting_removal() && ended ? "printing" : label;
}

bool backend_zmq_get_cleanup_job(deneb_print_job_summary_t *summary)
{
#ifdef BACKEND_ZMQ_STUB
    (void)summary;
    return false;
#else
    if (!summary || !state.connected || !state.plate_id ||
        (state.has_error && !deneb_status_state_stop_reason(&state)) ||
        state.plate_id != cleanup_job.plate_id || !cleanup_job.name[0])
        return false;
    /* Only the cluster GET serializer sees this as a job. Command routes
     * continue to use the service's active job exclusively. */
    deneb_print_job_summary_init(summary, cleanup_job.name, cleanup_job.uuid, NULL,
                                 0, 0, 1, cleanup_job.total, cleanup_job.left, 0);
    summary->state = "wait_cleanup";
    summary->created_at = cleanup_job.started;
    summary->cloud_job_id = cleanup_job.cloud_job_id;
    return true;
#endif
}

int backend_zmq_stop_print(const char *uuid)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        fprintf(stderr, "deneb-api: stop print command failed: clock unavailable\n");
        return -1;
    }

    long long now_ms = (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
    /* Share the guard across callers without suppressing a Stop for a
     * replacement job, even if the intervening idle update was missed. */
    deneb_print_job_summary_t job;
    backend_zmq_get_job_summary(&job);
    const char *key = uuid ? uuid : job.uuid;
    if (strcmp(stop_uuid, key))
        deneb_print_stop_guard_clear(&stop_guard);
    if (!deneb_print_stop_guard_begin(&stop_guard, now_ms))
        return 0;

    snprintf(stop_uuid, sizeof(stop_uuid), "%s", key);
    fprintf(stderr, "deneb-api: stop print command requested\n");
    int rc = uuid ? backend_zmq_send_job_action(uuid, DENEB_COMMAND_VERB_ABORT) :
                    backend_zmq_abort();
    if (rc == 0) {
        fprintf(stderr, "deneb-api: stop print command accepted\n");
    } else {
        /* The next Stop asks the service again. */
        deneb_print_stop_guard_clear(&stop_guard);
        const char *result = rc == DENEB_COMMAND_NOTHING_STOPPED ? "found nothing to stop" :
                             rc == DENEB_COMMAND_UNCONFIRMED ? "unconfirmed" :
                             rc == DENEB_COMMAND_STALE ? "refused for stale job" : "failed";
        fprintf(stderr, "deneb-api: stop print command %s\n", result);
    }
    return rc;
}
