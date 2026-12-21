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
#include "screen_mgr.h"
#include "ui_theme.h"

typedef struct {
    uint64_t use, reformat;
    const screen_ops_t *origin;
    lv_obj_t *row;
} storage_offer_t;

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
#include "sd_card_prompt.h"

void sd_format_replacement(uint64_t replacement, const screen_ops_t *origin);

static inline void storage_reformat(lv_event_t *event)
{
    storage_offer_t *offer = lv_event_get_user_data(event);
    if (!offer->reformat)
        return;
    uint64_t replacement = offer->reformat;
    offer->use = offer->reformat = 0;
    sd_format_replacement(replacement, offer->origin);
}
#endif

/* Offer only the replacement identified when the user saw the prompt. */
static inline const char *storage_offer_prompt(storage_offer_t *offer)
{
    *offer = (storage_offer_t){0};
    deneb_sd_state_t state = deneb_sd_prepare();
    if (state != DENEB_SD_CHANGED)
        return storage_prompt(state);
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
    if (deneb_sd_format_supported())
        offer->use = deneb_sd_replacement_choices(&offer->reformat);
    else
#endif
        offer->use = deneb_sd_offer_replacement();
    if (offer->use)
        return locale_get("storage.replace");
    return offer->reformat ? locale_get("storage.reformat") : storage_prompt(state);
}

static inline lv_obj_t *storage_choices(storage_offer_t *offer, const screen_ops_t *origin,
                                        lv_obj_t *parent, lv_obj_t *warning, int w, int h,
                                        const lv_font_t *font, lv_event_cb_t use)
{
    if (!offer->use && !offer->reformat)
        return NULL;
    offer->origin = origin;
    lv_obj_t *row = parent;
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
    if (offer->reformat) {
        row = ui_create_transparent_box(parent, w, h);
        offer->row = row;
        if (offer->use)
            w = (w - 6) / 2;
        /* Keep this tap away from the warning's bottom-right Confirm. */
        ui_create_btn(row, w, h, locale_get("admin.format"), &deneb_font_12,
                      UI_BTN_DANGER, storage_reformat, offer, NULL);
    }
#endif
    if (offer->use) {
        lv_obj_t *button = ui_create_btn(row, w, h, locale_get("storage.use"), font,
                                         UI_BTN_DEFAULT, use, warning, NULL);
        if (row == parent)
            offer->row = button;
        else
            lv_obj_align(button, LV_ALIGN_RIGHT_MID, 0, 0);
    }
    return offer->row;
}

static inline bool storage_use_offer(storage_offer_t *offer)
{
    uint64_t token = offer->use;
    offer->use = offer->reformat = 0;
    lv_obj_set_hidden(offer->row, true);
    return token && deneb_sd_accept_replacement(token) == DENEB_SD_READY;
}
#endif
#endif
