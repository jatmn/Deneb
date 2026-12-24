/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_DIAGNOSTICS_EXPORT_H
#define DENEB_DIAGNOSTICS_EXPORT_H

#include "diagnostics_log_extract.h"
#include "status_state.h"

#define DENEB_DIAGNOSTICS_FILENAME "deneb-diagnostics.json"
#define DENEB_DIAGNOSTICS_SUMMARY_SIZE (40 * 1024)

typedef struct {
    const char *version; /* of this Deneb build */
    char time[32];       /* when the summary was made */
    long uptime_s;       /* of the printer, or -1 */
    const deneb_log_extract_t *log; /* NULL without a readable log */
} deneb_diagnostics_facts_t;

/* JSON byte count excluding the terminator, or -1. Text is copied only
 * through deneb_log_plain_text(). Never includes a file name. */
int deneb_diagnostics_summary(const deneb_backend_status_state_t *state,
                              const deneb_diagnostics_facts_t *facts,
                              char *out, size_t out_sz);
/* Read the clock and the print service log, then format the summary. It
 * reads the microSD card. The caller frees the result, NULL on failure. */
char *deneb_diagnostics_report(const deneb_backend_status_state_t *state,
                               const char *version, int *count);

typedef enum {
    DENEB_EXPORT_SAVED,
    DENEB_EXPORT_NO_USB,
    DENEB_EXPORT_EXISTS,
    DENEB_EXPORT_FAILED
} deneb_export_result_t;

/* Borrow a pinned, already verified directory. Never accepts a filename. */
deneb_export_result_t deneb_diagnostics_write_at(int dir, const char *json, int count);

/* Pick one verified USB mount and keep it open through the final flush. */
deneb_export_result_t deneb_diagnostics_export_usb(const char *json, int count);

#endif
