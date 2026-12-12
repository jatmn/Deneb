/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_SD_CARD_H
#define DENEB_SD_CARD_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    DENEB_SD_UNKNOWN,
    DENEB_SD_MISSING,
    DENEB_SD_TOO_SMALL,
    DENEB_SD_CHANGED,
    DENEB_SD_READ_ONLY,
    DENEB_SD_NO_VOLUME,
    DENEB_SD_EMPTY,
    DENEB_SD_FIRST_USE,
    DENEB_SD_READY
} deneb_sd_state_t;

typedef struct {
    uint64_t sectors;
    unsigned partitions;
    unsigned data_partition;
} deneb_sd_info_t;

/* No mount, format or settings writes. Only an explicit offline check may
 * read the entire card. No card identifier leaves this interface. */
deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *out, bool check_empty);

/* Accept only the first already-mounted writable card. Writes a private
 * receipt in settings, never on the card. Never replaces an identity. */
deneb_sd_state_t deneb_sd_prepare(void);

/* Keep the volume open against ordinary unmount and exclude maintenance.
 * Release after all work, including cleanup, has finished. */
typedef struct {
    int lock;
    int volume;
} deneb_sd_lease_t;

#define DENEB_SD_LEASE_INIT { -1, -1 }
int deneb_sd_acquire(deneb_sd_lease_t *lease);
void deneb_sd_release(deneb_sd_lease_t *lease);

#endif
