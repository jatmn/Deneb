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
    DENEB_SD_PREPARING,
    DENEB_SD_READY
} deneb_sd_state_t;

typedef struct {
    uint64_t sectors;
    unsigned partitions;
    unsigned data_partition;
} deneb_sd_info_t;

/* No mount, format or settings writes. Only an explicit offline inspection
 * may set check_empty. No card identifier leaves this interface. */
deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *out, bool check_empty);
/* The state to name to a user, from the same readings. UNKNOWN while
 * maintenance holds the card: one that is being prepared or reformatted can
 * look changed or blank, and nobody may be advised to switch off then. */
deneb_sd_state_t deneb_sd_report(void);

/* Read-only preview in 512-byte sectors. No partition or mount operations. */
typedef struct {
    uint64_t log_start, log_sectors;
    uint64_t data_start, data_sectors;
} deneb_sd_layout_t;

bool deneb_sd_preview(deneb_sd_state_t state, const deneb_sd_info_t *info,
                      deneb_sd_layout_t *layout);

/* Read-only preview for the reformat warning. Never authorizes a write,
 * even if the card appears unused. Refuse during jobs and maintenance. */
bool deneb_sd_format_plan(deneb_sd_layout_t *layout);

/* The reformat option of the touchscreen and the Web UI. This file owns
 * the operation; neither interface formats a card by itself. False when
 * the build has no block-device backend; then every offer is 0. */
bool deneb_sd_format_supported(void);
/* Single-use confirmation for the exact card the warning describes, with
 * its layout. 0 when unsupported, no eligible card, or a job, upload or
 * maintenance holds the lock. Each offer supersedes the previous one. */
uint64_t deneb_sd_format_offer(deneb_sd_layout_t *layout);
/* Try once for the exclusive maintenance lock. While it is held, no print
 * starts, no upload or other card work runs, and no other maintenance. */
int deneb_sd_format_lock(void);
/* Only after explicit confirmation, with the caller holding the lock from
 * deneb_sd_format_lock until this returns. Consumes the token, erases the
 * whole card, writes Deneb's layout and accepts the card again. Returns
 * DENEB_SD_READY only when the card is accepted and ready for work. */
deneb_sd_state_t deneb_sd_format(uint64_t token, int lock);

/* Interactive startup may mount an existing volume. With a card in the slot
 * it first drops the volume of one that was taken out. Only the opt-in
 * installed UI may also start first-use setup of a wholly zero card.
 * PREPARING is asynchronous. Never replaces a saved identity. UNKNOWN can
 * be a busy printer: another task held the card, or its marker was not
 * read, or not in time. A later call can succeed. */
deneb_sd_state_t deneb_sd_prepare(void);

/* Only the interactive UI may confirm use of an existing
 * replacement. A nonzero offer is process-local and single-use. Capture it
 * when showing the choice, then pass it back only on explicit confirmation.
 * Each offer supersedes the previous one. No mount before confirmation. */
uint64_t deneb_sd_offer_replacement(void);
deneb_sd_state_t deneb_sd_accept_replacement(uint64_t token);

/* Keep the volume open against ordinary unmount and exclude maintenance.
 * Release after all work, including cleanup, has finished. Until then the
 * card's marker is read once; everything else is checked each time. */
typedef struct {
    int lock;
    int volume;
} deneb_sd_lease_t;

#define DENEB_SD_LEASE_INIT { -1, -1 }
int deneb_sd_acquire(deneb_sd_lease_t *lease);
/* For background readers and writers. Never enroll media or mount it.
 * Only a missing card is absent. An inserted card without a usable,
 * approved volume is unavailable. Write protection has its own result. */
#define DENEB_SD_LEASE_ABSENT (-1)
#define DENEB_SD_LEASE_UNAVAILABLE (-2)
#define DENEB_SD_LEASE_READ_ONLY (-3)
int deneb_sd_acquire_ready(deneb_sd_lease_t *lease);
/* For one action somebody asked for, such as an upload, a print start or a
 * copy: only enroll accepts a first card, as deneb_sd_acquire does. A busy
 * card may take up to a second to answer, so never call this on the panel,
 * on an event loop or while streaming a print. Results as
 * deneb_sd_acquire_ready. */
int deneb_sd_acquire_action(deneb_sd_lease_t *lease, bool enroll);
/* The same in two steps, for an event loop. The first step never reads the
 * marker, but it refuses for every other reason and keeps maintenance out.
 * Nothing may use the volume until the second step has succeeded, on a
 * thread that can wait. Only that step accepts a first card. */
int deneb_sd_acquire_unread(deneb_sd_lease_t *lease, bool enroll);
bool deneb_sd_confirm_action(const deneb_sd_lease_t *lease, bool enroll);
bool deneb_sd_lease_current(const deneb_sd_lease_t *lease);
/* For a separate log mount, require Deneb's exact two-partition layout. */
bool deneb_sd_log_partition_current(const deneb_sd_lease_t *lease, int logs);
void deneb_sd_release(deneb_sd_lease_t *lease);

/* The caller closes the pin. Check it under a ready lease before retry. */
int deneb_sd_pin_approval(void);
bool deneb_sd_approval_current(int pin);

#endif
