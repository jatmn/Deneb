/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_DIAGNOSTICS_EXPORT_H
#define DENEB_DIAGNOSTICS_EXPORT_H

#include "status_state.h"

#define DENEB_DIAGNOSTICS_FILENAME "deneb-diagnostics.json"
#define DENEB_DIAGNOSTICS_SUMMARY_SIZE 384

/* JSON byte count excluding the terminator, or -1. Includes no free text. */
int deneb_diagnostics_summary(const deneb_backend_status_state_t *state,
                              char *out, size_t out_sz);

typedef enum {
    DENEB_EXPORT_SAVED,
    DENEB_EXPORT_NO_USB,
    DENEB_EXPORT_EXISTS,
    DENEB_EXPORT_FAILED
} deneb_export_result_t;

/* Borrow a pinned, already verified directory. Never accepts a filename. */
deneb_export_result_t deneb_diagnostics_export_at(
    int dir, const deneb_backend_status_state_t *state);
/* Write an already formatted summary the same way. */
deneb_export_result_t deneb_diagnostics_write_at(int dir, const char *json, int count);

/* Pick one verified USB mount and keep it open through the final flush. */
deneb_export_result_t deneb_diagnostics_export_usb(
    const deneb_backend_status_state_t *state);

#endif
