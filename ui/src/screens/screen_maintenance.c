/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Maintenance menu. Restores stock maintenance entry points in native LVGL.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "preview_menu.h"
#include "lvgl.h"

extern const screen_ops_t screen_temp;
extern const screen_ops_t screen_update;
extern const screen_ops_t screen_jog;
extern const screen_ops_t screen_level;
extern const screen_ops_t screen_diagnostics;

static lv_obj_t *maintenance_screen = NULL;

static void nav_btn_cb(lv_event_t *e)
{
    const screen_ops_t *target = (const screen_ops_t *)lv_event_get_user_data(e);
    if (target)
        screen_mgr_push(target);
}

static void create_item(lv_obj_t *parent, const char *icon, uint32_t icon_color,
                        const char *label, const screen_ops_t *target)
{
    ui_create_list_row(parent, 300, 36, icon, icon_color, label,
                       &deneb_font_12, true, false, nav_btn_cb, (void *)target);
}

static lv_obj_t *maintenance_create(void)
{
    maintenance_screen = ui_create_screen(8, 5, true);
    lv_obj_set_flex_flow(maintenance_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(maintenance_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

#ifdef DENEB_RAM_PREVIEW
    create_item(maintenance_screen, LV_SYMBOL_CHARGE, UI_COLOR_GOLD,
                locale_get("menu.temp"), &screen_temp);
#else
    create_item(maintenance_screen, LV_SYMBOL_CHARGE, UI_COLOR_GOLD,
                locale_get("maintenance.temperature"), &screen_temp);
#endif
    create_item(maintenance_screen, LV_SYMBOL_DOWNLOAD, UI_COLOR_CYAN,
                locale_get("maintenance.update_firmware"), &screen_update);
#ifdef DENEB_RAM_PREVIEW
    preview_locked_row(maintenance_screen, LV_SYMBOL_GPS, "maintenance.move_buildplate");
    preview_locked_row(maintenance_screen, LV_SYMBOL_EDIT, "maintenance.level_buildplate");
#else
    create_item(maintenance_screen, LV_SYMBOL_GPS, UI_COLOR_CYAN,
                locale_get("maintenance.move_buildplate"), &screen_jog);
    create_item(maintenance_screen, LV_SYMBOL_EDIT, UI_COLOR_CYAN,
                locale_get("maintenance.level_buildplate"), &screen_level);
#endif
    create_item(maintenance_screen, LV_SYMBOL_LIST, UI_COLOR_OK,
                locale_get("maintenance.diagnostics"), &screen_diagnostics);

    return maintenance_screen;
}

static void maintenance_destroy(void)
{
    maintenance_screen = NULL;
}

const screen_ops_t screen_maintenance = {
    .name = "menu.maintenance",
    .create = maintenance_create,
    .destroy = maintenance_destroy,
    .show_back = true,
};
