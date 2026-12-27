/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Backend communication module for Deneb UI.
 * Connects to native deneb-printsvc via ZeroMQ.
 *
 * Two sockets:
 *   1. SUB receives printer status on topic "10001"
 *   2. REQ sends commands (GCODE, JOB, PAUSE, etc.)
 *
 * Status updates are polled in the LVGL main loop and cached locally.
 * UI screens read the cached state directly (no locking needed on single thread).
 */

#ifndef BACKEND_COMM_H
#define BACKEND_COMM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "print_backend_route.h"
#include "pending_job_file.h"
#include "status_state.h"
#include "buildplate_level.h"

/* Printer state, updated from ZMQ SUB status stream */
typedef deneb_backend_status_state_t printer_state_t;

/**
 * Initialize backend communication.
 * Creates ZMQ SUB and REQ sockets.
 * Returns 0 on success, -1 on failure.
 */
int backend_init(void);

/**
 * Poll for new native print-service status updates.
 * Non-blocking -- returns immediately if no data available.
 */
void backend_poll(void);

/**
 * Return the pollable ZMQ status socket descriptor, or -1 if unavailable.
 */
int backend_get_status_fd(void);

/**
 * Return true if the ZMQ status socket has unread frames ready.
 */
bool backend_status_readable(void);

/**
 * Return milliseconds remaining until the cached status becomes stale.
 */
uint32_t backend_status_expiry_wait_ms(uint32_t now_ms);

/**
 * Get the current cached printer state.
 * Safe to call from any screen at any time.
 */
const printer_state_t *backend_get_state(void);
#ifdef BACKEND_COMM_STUB
/* A NULL sample restores the state from before the capture. */
void backend_example_state(const printer_state_t *sample);
#endif
deneb_print_backend_t backend_get_print_backend(void);
const char *backend_get_print_backend_name(void);
const char *backend_get_print_backend_status_url(void);
const char *backend_get_print_backend_command_url(void);
int backend_is_ready(void);
int backend_print_start_allowed(void);
int backend_manual_action_allowed(void);
/* Resolve the filename and its display flags together for one screen refresh. */
deneb_print_context_flags_t backend_get_print_display_context(
    char *display_name, size_t display_name_sz);
int backend_has_active_print_context(void);
int backend_has_stoppable_print_context(void);
int backend_has_abort_print_context(void);

/**
 * Send a G-code command to the printer.
 * Example: backend_send_gcode("M140 S60")
 * Returns 0 on success and a negative value on failure. A move or a macro
 * can also return the positive DENEB_COMMAND_* notes about an accepted move.
 */
int backend_send_gcode(const char *gcode);
int backend_send_gcodes(const char *const *gcodes, size_t count);
/* Follow an accepted batch with deneb_status_state_manual_result(). */
int backend_send_tracked_gcodes(const char *const *gcodes, size_t count, uint64_t *operation);
int backend_send_macro(const char *macro);
uint64_t backend_new_manual_request(void);
int backend_send_reviewed_job(const char *path, const char *review);
int backend_send_pending_instruction(const deneb_pending_job_file_t *shown,
                                     const char *instruction);

/**
 * Send a command to the native print service.
 * Example: backend_send_command("PAUSE", "{}")
 * Returns 0 on acceptance, DENEB_COMMAND_UNCONFIRMED if no usable reply
 * arrived after sending, and another negative result on failure.
 */
int backend_send_command(const char *cmd, const char *args_json);

/**
 * Abort the current print.
 */
int backend_abort_print(void);
int backend_cancel_manual(uint64_t operation);

#ifndef DENEB_STATUS_ONLY
/* Acknowledge only the file refusal shown to the operator. */
int backend_ack_file_refusal(uint64_t shown);
#endif

/**
 * Force-stop the current print, cool down nozzle/bed, and home axes.
 */
/* Positive: Stop was accepted but the queue could not be cleared, or nothing
 * was stopped (DENEB_COMMAND_NOTHING_STOPPED) and a waiting job stays. */
#define BACKEND_STOP_QUEUE_UNCLEARED 1
int backend_stop_print(void);

/**
 * Whether a stop request is currently in-flight.
 */
int backend_is_stop_print_inflight(void);

/**
 * Pause the current print.
 */
int backend_pause_print(void);

/**
 * Resume the current print.
 */
int backend_resume_print(void);

/**
 * Cleanup: close ZMQ sockets and context.
 */
void backend_deinit(void);

#endif /* BACKEND_COMM_H */
