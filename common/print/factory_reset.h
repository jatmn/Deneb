/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_FACTORY_RESET_H
#define DENEB_FACTORY_RESET_H

#include <stdbool.h>
#include <stdint.h>

/* The touchscreen runs these in this order and stops at the first failure. */
enum deneb_reset_step {
    DENEB_RESET_SSH_OFF, DENEB_RESET_PRINTER_DEFAULTS, DENEB_RESET_PRINT_FILES,
    DENEB_RESET_PRINT_HISTORY, DENEB_RESET_MATERIAL_CATALOG, DENEB_RESET_LOGS,
    DENEB_RESET_LINUX_DEFAULTS, DENEB_RESET_SSH_PASSWORD, DENEB_RESET_WEB_DEFAULTS,
    DENEB_RESET_REQUIRE_SETUP, DENEB_RESET_RESTART
};

/* Nonzero disk sequence of the accepted, mounted microSD card, else 0. */
uint64_t deneb_factory_reset_card(void);

/* Call only after confirmation on the touchscreen, while holding the
 * exclusive maintenance lock until the restart. That lock keeps print
 * admission, uploads and card maintenance out. A step refuses without the
 * lock or a different card. Card steps touch only Deneb's own names on the
 * card. Linux defaults clear the writable overlay through the filesystem,
 * never a flash device. The controller step has no established safe
 * command and always fails, so no full reset can complete yet. */
bool deneb_factory_reset_step(enum deneb_reset_step step, uint64_t card);

#endif
