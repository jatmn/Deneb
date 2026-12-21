/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_SD_CARD_PROMPT_H
#define DENEB_SD_CARD_PROMPT_H
#include "sd_card.h"

/* Private to the touchscreen. Return the Use as is offer and, if possible,
 * a reference for comparing a later reformat warning. Neither authorizes
 * erasure. An incompatible volume may have only the second choice. */
uint64_t deneb_sd_replacement_choices(uint64_t *reformat);

/* Call on the UI thread after collecting the worker's format offer.
 * Consume the replacement prompt and compare the two card snapshots. */
bool deneb_sd_replacement_matches(uint64_t replacement, uint64_t format);

#endif
