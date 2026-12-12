/* SPDX-License-Identifier: MPL-2.0 */
#include "boot_splash.h"
#include "locale.h"
#include "ui_theme.h"

LV_IMAGE_DECLARE(deneb_logo_116);

static lv_obj_t *splash;
static lv_obj_t *boot_message;
static lv_obj_t *progress;

void deneb_boot_show(deneb_boot_stage_t stage)
{
    static const char *const messages[] = {
        [DENEB_BOOT_TOUCH] = "boot.touch",
        [DENEB_BOOT_BACKEND] = "boot.service",
        [DENEB_BOOT_SETTINGS] = "boot.settings"
    };
    if (stage < DENEB_BOOT_TOUCH || stage > DENEB_BOOT_SETTINGS)
        return;
    if (!splash) {
        /* Keep the first navigation stack redraws under this layer. */
        splash = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(splash);
        lv_obj_set_size(splash, UI_SCREEN_W, UI_HEADER_H + UI_SCREEN_H);
        lv_obj_set_style_bg_color(splash, lv_color_hex(UI_COLOR_BG), 0);
        lv_obj_set_style_bg_opa(splash, LV_OPA_COVER, 0);
        lv_obj_t *logo = lv_image_create(splash);
        lv_image_set_src(logo, &deneb_logo_116);
        lv_obj_align(logo, LV_ALIGN_TOP_MID, 0, DENEB_LOGO_Y);

        lv_obj_t *name = lv_label_create(splash);
        lv_label_set_text(name, locale_get("app.name"));
        lv_obj_set_style_text_font(name, &deneb_font_16, 0);
        lv_obj_set_style_text_color(name, lv_color_hex(UI_COLOR_TEXT), 0);
        lv_obj_align(name, LV_ALIGN_TOP_MID, 0, 142);

        progress = lv_bar_create(splash);
        lv_obj_set_size(progress, DENEB_BAR_WIDTH, DENEB_BAR_HEIGHT);
        lv_obj_align(progress, LV_ALIGN_TOP_MID, 0, DENEB_BAR_Y);
        lv_bar_set_range(progress, 0, DENEB_BOOT_STEPS);
        lv_obj_set_style_radius(progress, 0, 0);
        lv_obj_set_style_radius(progress, 0, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(progress, lv_color_hex(UI_COLOR_TRACK), 0);
        lv_obj_set_style_bg_opa(progress, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(progress, lv_color_hex(UI_COLOR_CYAN), LV_PART_INDICATOR);
        boot_message = lv_label_create(splash);
        lv_obj_set_style_text_font(boot_message, &deneb_font_12, 0);
        lv_obj_set_style_text_color(boot_message, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
        lv_obj_align(boot_message, LV_ALIGN_TOP_MID, 0, 193);
    }
    lv_label_set_text(boot_message, locale_get(messages[stage]));
    lv_bar_set_value(progress, (int)stage, LV_ANIM_OFF);
    lv_refr_now(NULL);
}

void deneb_boot_finish(void)
{
    if (!splash)
        return;
    lv_obj_delete(splash);
    splash = progress = boot_message = NULL;
    lv_refr_now(NULL);
}
