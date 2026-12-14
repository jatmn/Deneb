/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_PRINT_HISTORY_H
#define DENEB_COMMON_PRINT_HISTORY_H

#include <stddef.h>
#ifdef DENEB_IMAGE_STORAGE
#include "sd_card.h"
#endif

#define DENEB_HISTORY_NAME "deneb-print-history.json"
#ifndef DENEB_PRINT_HISTORY_PATH
#define DENEB_PRINT_HISTORY_PATH "/home/3D/" DENEB_HISTORY_NAME
#endif

/* Leave room in the jobs response for the current job and 16 KiB of pending jobs. */
#define DENEB_PRINT_HISTORY_MAX_BYTES (15 * 1024)

typedef struct {
    const char *name;
    const char *uuid;
    const char *source;
    const char *state;
    int time_total;
    int time_elapsed;
    float progress;
    long long started_at;
    long long finished_at;
} deneb_print_history_entry_t;

/* Negative means no JSON could be returned. Otherwise the buffer holds
 * an array and the result contains any applicable warning flags. */
#define DENEB_HISTORY_INVALID_BUFFER (-1)
#define DENEB_HISTORY_BLOCKED 1
#define DENEB_HISTORY_UNAVAILABLE 2
int deneb_print_history_read_default_array_or_empty(char *out, size_t out_sz);
/* 0 committed, negative before publication (safe to retry). The image
 * returns a positive result when published but not confirmed durable.
 * Do not replay that entry, as it may already be visible. */
#define DENEB_HISTORY_UNCERTAIN 1
int deneb_print_history_append_entry(const char *path,
                                     const deneb_print_history_entry_t *entry);
#ifdef DENEB_IMAGE_STORAGE
/* Borrow the same ready lease used to check the job's approval. Release
 * it immediately after the append to drop the volume's writer lock. */
int deneb_print_history_append_leased(const deneb_sd_lease_t *lease,
                                      const deneb_print_history_entry_t *entry);
#endif

#endif
