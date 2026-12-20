/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_STORAGE_PROMPT_H
#define DENEB_STORAGE_PROMPT_H
#include "locale.h"
#include "sd_card.h"

static inline const char *storage_prompt(deneb_sd_state_t state)
{
    switch (state) {
    case DENEB_SD_READY:
        return NULL;
    case DENEB_SD_CHANGED:
        return locale_get("storage.changed");
    case DENEB_SD_EMPTY:
        return locale_get("storage.empty");
    case DENEB_SD_PREPARING:
        return locale_get("storage.preparing");
    case DENEB_SD_READ_ONLY:
    case DENEB_SD_NO_VOLUME:
        return locale_get("storage.volume");
    case DENEB_SD_MISSING:
    case DENEB_SD_TOO_SMALL:
        return locale_get("storage.install");
    default:
        return locale_get("storage.unavailable");
    }
}

#ifndef DENEB_STATUS_ONLY
/* Offer only the replacement identified when the user saw the prompt. */
static inline const char *storage_offer_prompt(uint64_t *offer)
{
    deneb_sd_state_t state = deneb_sd_prepare();
    *offer = state == DENEB_SD_CHANGED ? deneb_sd_offer_replacement() : 0;
    return *offer ? locale_get("storage.replace") : storage_prompt(state);
}

static inline bool storage_use_offer(uint64_t *offer)
{
    uint64_t token = *offer;
    *offer = 0;
    return token && deneb_sd_accept_replacement(token) == DENEB_SD_READY;
}
#endif
#endif
