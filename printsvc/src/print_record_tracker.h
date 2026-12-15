/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_PRINT_RECORD_TRACKER_H
#define DENEB_PRINTSVC_PRINT_RECORD_TRACKER_H

#include "print_record.h"
#include "status.h"

#include <stdbool.h>

/* Keeps the crash-safe job record and the interrupted-print notice. It
 * observes status only and owns no command path: a notice can be read
 * and dismissed, never resumed. */
typedef struct {
    const char *dir;          /* without image storage only */
    bool moved;               /* startup recovery handled the old job record */
    bool history_pending;     /* the notice still needs its history entry */
    bool notice;              /* published as printInterrupted */
    bool tracking;
    bool dirty;
    bool clear_pending;
    bool dismiss_pending;
    int saved_tenths;
    long long last_save_ms;
    long long next_try_ms;
    long long history_next_ms;  /* next history attempt while it fails */
    long long history_retry_ms; /* doubles after each failure */
    deneb_print_record_t job;
    deneb_print_record_t interrupted;
} deneb_print_record_tracker_t;

/* Rewrite the job record at most this often while progress changes, and
 * at every 5 % of progress. */
#define DENEB_PRINT_RECORD_SAVE_MS 300000LL
#define DENEB_PRINT_RECORD_SAVE_TENTHS 50

void deneb_print_record_tracker_init(deneb_print_record_tracker_t *t);
void deneb_print_record_tracker_poll(deneb_print_record_tracker_t *t,
                                     const deneb_status_t *status,
                                     long long now_ms, long long wall_s);
/* 0 when a notice was present. The file is removed on the next poll. */
int deneb_print_record_tracker_dismiss(deneb_print_record_tracker_t *t);

#endif
