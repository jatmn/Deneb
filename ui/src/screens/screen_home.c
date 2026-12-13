/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Home screen - main menu. LVGL v9.
 * Cygnus Observatory vertical menu for 320x240.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "lvgl.h"

extern const screen_ops_t screen_status;
extern const screen_ops_t screen_print;
extern const screen_ops_t screen_material;
extern const screen_ops_t screen_set_material;
extern const screen_ops_t screen_maintenance;
extern const screen_ops_t screen_jog;
extern const screen_ops_t screen_temp;
extern const screen_ops_t screen_settings;

static lv_obj_t *home_screen = NULL;

static void btn_click_cb(lv_event_t *e)
{
    const screen_ops_t *target = (const screen_ops_t *)lv_event_get_user_data(e);
    if (target)
        screen_mgr_push(target);
}

static void create_menu_item(lv_obj_t *parent, const char *icon,
                             uint32_t icon_color, const char *text,
                             const screen_ops_t *target)
{
    ui_create_list_row(parent, 300, 36, icon, icon_color,
                       text, &deneb_font_14, true, false,
                       btn_click_cb, (void *)target);
}

static lv_obj_t *home_create(void)
{
    home_screen = ui_create_screen(8, 5, true);
    lv_obj_set_flex_flow(home_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(home_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    create_menu_item(home_screen, LV_SYMBOL_HOME, UI_COLOR_CYAN,
                     locale_get("menu.status"), &screen_status);
#ifdef DENEB_RAM_PREVIEW
    create_menu_item(home_screen, LV_SYMBOL_LOOP, UI_COLOR_CYAN,
                     locale_get("menu.material"), &screen_set_material);
#else
    create_menu_item(home_screen, LV_SYMBOL_SD_CARD, UI_COLOR_OK,
                     locale_get("menu.print"), &screen_print);
    create_menu_item(home_screen, LV_SYMBOL_LOOP, UI_COLOR_CYAN,
                     locale_get("menu.material"), &screen_material);
    create_menu_item(home_screen, LV_SYMBOL_CHARGE, UI_COLOR_GOLD,
                     locale_get("menu.temp"), &screen_temp);
    create_menu_item(home_screen, LV_SYMBOL_GPS, UI_COLOR_CYAN,
                     locale_get("menu.jog"), &screen_jog);
#endif
    create_menu_item(home_screen, LV_SYMBOL_EDIT, UI_COLOR_TEXT_DIM,
                     locale_get("menu.maintenance"), &screen_maintenance);
    create_menu_item(home_screen, LV_SYMBOL_SETTINGS, UI_COLOR_TEXT_DIM,
                     locale_get("menu.settings"), &screen_settings);

    return home_screen;
}

static void home_destroy(void)
{
    home_screen = NULL;
}

const screen_ops_t screen_home = {
    .name = "app.name",
    .create = home_create,
    .destroy = home_destroy,
    .show_back = false,
};
