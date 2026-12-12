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
    case DENEB_SD_READ_ONLY:
    case DENEB_SD_NO_VOLUME:
    case DENEB_SD_EMPTY:
        return locale_get("storage.volume");
    case DENEB_SD_MISSING:
    case DENEB_SD_TOO_SMALL:
        return locale_get("storage.install");
    default:
        return locale_get("storage.unavailable");
    }
}

#endif
