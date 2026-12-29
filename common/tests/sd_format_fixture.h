/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_SD_FORMAT_FIXTURE_H
#define DENEB_TEST_SD_FORMAT_FIXTURE_H

/* Both callers supply their backend's printing flag. */
#include "background_action.h"

#define LOCK "format.lock"

static uint64_t next_token;
static bool print_starts_at_lock;
static bool supported = true;
static atomic_int offers, formats;
static atomic_bool hold_offer;
static deneb_sd_state_t format_result = DENEB_SD_READY;

STUB_RESPONSE(bool, deneb_sd_format_supported, (void), supported)

uint64_t deneb_sd_format_offer(deneb_sd_layout_t *layout)
{
    ++offers;
    SLEEP_WHILE(hold_offer, 1000);
    *layout = (deneb_sd_layout_t){.log_start = 2048, .log_sectors = 2097152,
                                  .data_start = 2099200, .data_sectors = 5713300};
    return next_token;
}

int deneb_sd_format_lock(void)
{
    SAMPLE_WHEN(print_starts_at_lock, printing, true);
    return deneb_background_action_exclusive(LOCK);
}

/* The caller's own descriptor must hold the exclusive lock for the whole
 * call: no job, upload or card worker can take even a shared lock. */
FIXTURE_MEASUREMENT(bool lock_held_by(int lock),
    int probe = deneb_background_action_share(LOCK),
    if (probe >= 0) {
        close(probe);
        return false;
    },
    lock >= 0 && !flock(lock, LOCK_EX | LOCK_NB))

#endif
