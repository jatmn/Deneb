/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Settings screen. LVGL v9.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "preview_menu.h"
#include "lvgl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_obj_t *settings_screen = NULL;

extern const screen_ops_t screen_settings;
extern const screen_ops_t screen_about;
extern const screen_ops_t screen_network;
extern const screen_ops_t screen_frame_lighting;
extern const screen_ops_t screen_nozzle_size;
extern const screen_ops_t screen_factory_reset;
extern const screen_ops_t screen_digital_factory;
extern const screen_ops_t screen_language;
#ifdef DENEB_IMAGE_ADMIN
#ifndef DENEB_RAM_PREVIEW
#include "release_button.h"
#endif
extern const screen_ops_t screen_admin;
#endif

static void nav_btn_cb(lv_event_t *e)
{
    const screen_ops_t *target = (const screen_ops_t *)lv_event_get_user_data(e);
    if (target)
        screen_mgr_push(target);
}

static void create_nav_btn(lv_obj_t *parent, const char *icon,
                           uint32_t icon_color, const char *label,
                           const screen_ops_t *target)
{
    ui_create_list_row(parent, 300, 34, icon, icon_color, label,
                       &deneb_font_12, true, false, nav_btn_cb, (void *)target);
}

static lv_obj_t *settings_create(void)
{
    settings_screen = ui_create_screen(8, 5, true);
    lv_obj_set_flex_flow(settings_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(settings_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    create_nav_btn(settings_screen, LV_SYMBOL_EDIT, UI_COLOR_CYAN,
                   locale_get("settings.language"), &screen_language);
    create_nav_btn(settings_screen, LV_SYMBOL_SETTINGS, UI_COLOR_CYAN,
                   locale_get("settings.nozzle_size"), &screen_nozzle_size);
    create_nav_btn(settings_screen, LV_SYMBOL_WIFI, UI_COLOR_OK,
                   locale_get("settings.network"), &screen_network);
#ifdef DENEB_IMAGE_ADMIN
    create_nav_btn(settings_screen, LV_SYMBOL_SETTINGS, UI_COLOR_CYAN,
                   locale_get("settings.admin"), &screen_admin);
#endif
#ifdef DENEB_RAM_PREVIEW
    preview_locked_row(settings_screen, LV_SYMBOL_UPLOAD, "settings.digital_factory");
    preview_locked_row(settings_screen, LV_SYMBOL_EYE_OPEN, "settings.frame_lighting");
#else
    create_nav_btn(settings_screen, LV_SYMBOL_UPLOAD, UI_COLOR_CYAN,
                   locale_get("settings.digital_factory"), &screen_digital_factory);
    create_nav_btn(settings_screen, LV_SYMBOL_EYE_OPEN, UI_COLOR_TEXT,
                   locale_get("settings.frame_lighting"), &screen_frame_lighting);
#endif
    create_nav_btn(settings_screen, LV_SYMBOL_WARNING, UI_COLOR_DANGER,
                   locale_get("settings.factory_reset"), &screen_factory_reset);
    create_nav_btn(settings_screen, LV_SYMBOL_LIST, UI_COLOR_TEXT_DIM,
                   locale_get("settings.about"), &screen_about);
#ifdef DENEB_RAM_PREVIEW
    preview_locked_row(settings_screen, LV_SYMBOL_DOWNLOAD, "release.check");
#elif defined(DENEB_IMAGE_ADMIN)
    add_release_button(settings_screen);
#endif

    return settings_screen;
}

static void settings_destroy(void) { settings_screen = NULL; }

const screen_ops_t screen_settings = {
    .name = "menu.settings",
    .create = settings_create,
    .destroy = settings_destroy,
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
    .refresh = refresh_release, .refresh_period_ms = 250,
#endif
    .show_back = true,
};
