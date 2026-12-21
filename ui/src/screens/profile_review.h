/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PROFILE_REVIEW_H
#define DENEB_PROFILE_REVIEW_H

#include "locale.h"
#include "screen_mgr.h"
#include "ui_theme.h"

static inline void profile_cancel(lv_event_t *event)
{
    (void)event;
    screen_mgr_pop();
}

/* The value can wrap or scroll without moving the two actions off screen. */
static inline lv_obj_t *profile_review(const char *key, const char *value, lv_event_cb_t confirm)
{
    lv_obj_t *page = ui_create_screen(10, 8, false);
    lv_obj_t *title = lv_label_create(page);
    lv_label_set_text(title, locale_get(key));
    lv_obj_set_style_text_font(title, &deneb_font_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t *card = ui_create_card(page, 300, 112, 8);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 24);
    lv_obj_set_scrollable(card, true);
    lv_obj_set_scroll_dir(card, LV_DIR_VER);
    lv_obj_t *details = lv_label_create(card);
    lv_obj_set_width(details, 276);
    lv_obj_set_style_text_font(details, &deneb_font_14, 0);
    lv_obj_set_style_text_align(details, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(details, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(details, value);
    lv_obj_align(details, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t *cancel = ui_create_btn(page, 146, 42, locale_get("print.cancel"), &deneb_font_12,
                                     UI_BTN_DEFAULT, profile_cancel, NULL, NULL);
    lv_obj_align(cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t *apply = ui_create_btn(page, 146, 42, locale_get("confirm.title"), &deneb_font_12,
                                    UI_BTN_PRIMARY, confirm, NULL, NULL);
    lv_obj_align(apply, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    return page;
}
#endif
