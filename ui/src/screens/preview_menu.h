/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PREVIEW_MENU_H
#define DENEB_PREVIEW_MENU_H

#ifdef DENEB_RAM_PREVIEW
#include "locale.h"
#include "ui_theme.h"

/* Show where a control belongs, without linking its action into navigation.
 * A second line keeps the reason visible even when the title is long. */
static inline void preview_locked_row(lv_obj_t *page, const char *icon, const char *key)
{
    lv_obj_t *row = ui_create_list_row(page, 300, 44, icon, UI_COLOR_TEXT_DIM,
        locale_get(key), &deneb_font_12, false, false, NULL, NULL);
    lv_obj_add_state(row, LV_STATE_DISABLED);
    lv_obj_t *title = lv_obj_get_child(row, -1);
    lv_obj_set_style_text_color(title, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 24, -8);
    lv_obj_t *hint = lv_label_create(row);
    lv_obj_set_style_text_font(hint, &deneb_font_12, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(UI_COLOR_WARN), 0);
    lv_label_set_text(hint, locale_get("preview.locked"));
    lv_obj_align(hint, LV_ALIGN_LEFT_MID, 24, 8);
}

static inline lv_obj_t *preview_notice(lv_obj_t *page)
{
    lv_obj_t *hint = lv_label_create(page);
    lv_obj_set_style_text_font(hint, &deneb_font_12, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(UI_COLOR_WARN), 0);
    lv_label_set_text(hint, locale_get("preview.read_only"));
    return hint;
}
#endif
#endif
