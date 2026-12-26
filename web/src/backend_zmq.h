/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Backend ZMQ communication for deneb-api.
 * Uses native deneb-printsvc for print status and commands.
 */

#ifndef BACKEND_ZMQ_H
#define BACKEND_ZMQ_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "print_backend_route.h"
#include "print_job_summary.h"
#include "print_job_file.h"
#include "printer_status_response.h"
#include "status_state.h"

/* Printer state, updated from ZMQ SUB status stream */
typedef deneb_backend_status_state_t printer_state_t;

/* Initialize ZMQ connections. Returns 0 on success. */
int backend_zmq_init(void);

/* Get the ZMQ SUB socket fd for epoll registration. Returns -1 if not available. */
int backend_zmq_get_fd(void);

/* Expire stale state and process a bounded batch. True means more data is ready. */
bool backend_zmq_poll(void);

/* Get cached printer state. */
const printer_state_t *backend_zmq_get_state(void);

/* One live, recognized controller stop. No raw diagnostic data. */
typedef struct {
    const char *code, *message;
    char uuid[37], timestamp[24];
} backend_cluster_fault_t;
const backend_cluster_fault_t *backend_zmq_get_cluster_fault(void);

const char *backend_zmq_get_status_label(void);
/* Cura and Digital Factory see a busy printer during local removal. */
bool backend_zmq_awaiting_removal(void);
const char *backend_zmq_get_client_status_label(void);
bool backend_zmq_get_cleanup_job(deneb_print_job_summary_t *summary);
void backend_zmq_get_job_summary(deneb_print_job_summary_t *summary);
/* The same for the cluster job list, which has states for preparing and pausing. */
void backend_zmq_get_cluster_job_summary(deneb_print_job_summary_t *summary);
/* Observe each accepted status, including transitions within a single poll. */
void backend_zmq_set_job_observer(void (*observer)(const printer_state_t *));
void backend_zmq_get_printer_status_response(
    deneb_printer_status_response_t *status);
/* Append the active file's optional material if the complete field fits. */
size_t backend_zmq_add_job_material(char *json, size_t cap, size_t len);
int backend_zmq_has_active_job(void);
int backend_zmq_print_start_allowed(void);
int backend_zmq_manual_action_allowed(void);

/* Send a command to the native print service. Returns 0 on success. */
int backend_zmq_send_command(const char *cmd, const char *args);

/* Send raw G-code. Returns 0 on success. */
int backend_zmq_send_gcode(const char *gcode);
int backend_zmq_send_gcodes(const char *const *gcodes, size_t count);
int backend_zmq_send_macro(const char *macro);
int backend_zmq_send_job(const deneb_print_job_start_plan_t *plan);
int backend_zmq_send_pending_instruction(const char *uuid, const char *instruction);
int backend_zmq_send_job_action(const char *uuid, const char *verb);

/* Convenience: pause/resume/abort print. */
int backend_zmq_pause(void);
int backend_zmq_resume(void);
int backend_zmq_abort(void);
/* Cluster Stop supplies a UUID. The local Web control uses NULL. */
int backend_zmq_stop_print(const char *uuid);

/* Borrow the current complete SSE event until the next call or deinit.
 * On success, len and revision are filled and revision is nonzero. */
const char *backend_zmq_get_status_event(size_t *len, uint64_t *revision);
deneb_print_backend_t backend_zmq_get_print_backend(void);
const char *backend_zmq_get_print_backend_name(void);
const char *backend_zmq_get_print_backend_status_url(void);
const char *backend_zmq_get_print_backend_command_url(void);

/* Cleanup. */
void backend_zmq_deinit(void);

#endif /* BACKEND_ZMQ_H */
