/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_PRINT_RECORD_H
#define DENEB_COMMON_PRINT_RECORD_H

#include "print_history.h"

#include <stdbool.h>

/* Both records live beside the print history, on the same volume. The
 * print service owns them. Other processes only read the notice. */
#define DENEB_PRINT_RECORD_ACTIVE "deneb-print-active"
#define DENEB_PRINT_RECORD_INTERRUPTED "deneb-print-interrupted"
#ifndef DENEB_PRINT_RECORD_DIR
#define DENEB_PRINT_RECORD_DIR "/home/3D"
#endif
#define DENEB_PRINT_RECORD_STATE "interrupted"

typedef struct {
    char uuid[64];
    char file[128];
    char source[32];
    long long started_at;  /* wall clock seconds, 0 if the clock was unset */
    long long updated_at;  /* last time the service saved this record */
    int progress_tenths;   /* 0 to 1000 */
    int elapsed;
    int time_total;
    bool history_saved;    /* notice only: the history entry exists */
} deneb_print_record_t;

#define DENEB_PRINT_RECORD_LOADED 1
#define DENEB_PRINT_RECORD_ABSENT 0
#define DENEB_PRINT_RECORD_IO (-1)
#define DENEB_PRINT_RECORD_INVALID (-2)

int deneb_print_record_save(int dir, const char *name, const deneb_print_record_t *record);
int deneb_print_record_load(int dir, const char *name, deneb_print_record_t *record);
/* Identity of the displayed interruption, independent of history retries. */
void deneb_print_record_review(const deneb_print_record_t *record, char out[65]);

typedef int (*deneb_print_record_history_fn)(void *ctx,
                                             const deneb_print_history_entry_t *entry);

/* Run at service start, before any new job record is written. Moves a
 * leftover job record to the interrupted notice and adds one history
 * entry. Only reads and writes files. Never sends a command.
 * Returns -1 to retry, 0 without a notice, 1 with a notice in *notice.
 * While notice->history_saved is false, retry with log_notice. Recover
 * itself must not run again once a new job record may exist. */
#define DENEB_PRINT_RECORD_NONE 0
#define DENEB_PRINT_RECORD_NOTICE 1
int deneb_print_record_recover(int dir, deneb_print_record_t *notice,
                               deneb_print_record_history_fn save_history, void *ctx);
/* Only the history step, for a notice whose entry is still pending. Safe
 * while a new job record exists. Same results as recover. Pass the notice
 * from the last call as unsaved: if its append published nothing, it is
 * retried even when the card still marks it saved. NULL otherwise. */
int deneb_print_record_log_notice(int dir, deneb_print_record_t *notice,
                                  deneb_print_record_history_fn save_history, void *ctx,
                                  const deneb_print_record_t *unsaved);
int deneb_print_record_dismiss(int dir);

/* For the touchscreen and Web API: 1 with a notice, 0 none, -1 unavailable. */
int deneb_print_record_read_notice(deneb_print_record_t *out);

#endif
