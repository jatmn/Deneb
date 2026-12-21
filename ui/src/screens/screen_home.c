/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Home screen - main menu. LVGL v9.
 * Cygnus Observatory vertical menu for 320x240.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "preview_menu.h"
#include "lvgl.h"
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
#define HOME_SHORTCUTS
#include "printer_identity.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifndef HOME_NAME_CONFIG
#define HOME_NAME_CONFIG "/etc/config/ultimaker"
#endif
#endif

extern const screen_ops_t screen_status;
extern const screen_ops_t screen_print;
extern const screen_ops_t screen_material;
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

#ifdef HOME_SHORTCUTS
extern const screen_ops_t screen_network, screen_digital_factory;
extern bool digital_factory_link_live(void);
static lv_obj_t *printer, *cloud;
static char previous_host[128];
static struct timespec name_changed;
static int previous_link;

static void show_link(int live)
{
    if (previous_link != live) {
        lv_label_set_text(cloud, locale_get(live ? "digital_factory.status_connected" : "home.no_link"));
        lv_obj_set_style_text_color(cloud, lv_color_hex(live ? UI_COLOR_OK : UI_COLOR_TEXT_DIM), 0);
        previous_link = live;
    }
}

static void refresh_home(void)
{
    /* Check the committed name and kernel hostname without spawning uci
     * on every tick. Digital Factory can rename the printer while visible. */
    char host[128];
    deneb_printer_identity_hostname(host, sizeof(host));
    struct stat st;
    struct timespec changed = stat(HOME_NAME_CONFIG, &st) ? (struct timespec){0} : st.st_ctim;
    if (strcmp(previous_host, host) || changed.tv_sec != name_changed.tv_sec ||
        changed.tv_nsec != name_changed.tv_nsec) {
        char name[128];
        deneb_printer_identity_friendly_name(name, sizeof(name));
        lv_label_set_text(printer, name);
        snprintf(previous_host, sizeof(previous_host), "%s", host);
        name_changed = changed;
    }
    show_link(digital_factory_link_live());
}

static lv_obj_t *shortcut(lv_obj_t *row, const screen_ops_t *target)
{
    lv_obj_t *title;
    lv_obj_t *button = ui_create_btn(row, 148, 40, locale_get(target->name), &deneb_font_12,
                                   UI_BTN_DEFAULT, btn_click_cb, (void *)target, &title);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 3);
    lv_obj_t *value = lv_label_create(button);
    lv_obj_set_size(value, 132, 15);
    lv_label_set_long_mode(value, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(value, &deneb_font_12, 0);
    lv_obj_align(value, LV_ALIGN_BOTTOM_MID, 0, -3);
    return value;
}
#endif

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
#ifdef HOME_SHORTCUTS
    home_screen = ui_create_screen(4, 4, true);
#else
    home_screen = ui_create_screen(8, 5, true);
#endif
    lv_obj_set_flex_flow(home_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(home_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

#ifdef HOME_SHORTCUTS
    lv_obj_t *row = ui_create_transparent_box(home_screen, 300, 40);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 4, 0);
    printer = shortcut(row, &screen_network);
    lv_obj_set_style_text_color(printer, lv_color_hex(UI_COLOR_CYAN), 0);
    cloud = shortcut(row, &screen_digital_factory);
    previous_host[0] = '\0';
    previous_link = -1;
#endif

    create_menu_item(home_screen, LV_SYMBOL_HOME, UI_COLOR_CYAN,
                     locale_get("menu.status"), &screen_status);
    create_menu_item(home_screen, LV_SYMBOL_SD_CARD, UI_COLOR_OK,
                     locale_get("menu.print"), &screen_print);
    create_menu_item(home_screen, LV_SYMBOL_LOOP, UI_COLOR_CYAN,
                     locale_get("menu.material"), &screen_material);
    create_menu_item(home_screen, LV_SYMBOL_CHARGE, UI_COLOR_GOLD,
                     locale_get("menu.temp"), &screen_temp);
#ifdef DENEB_RAM_PREVIEW
    preview_locked_row(home_screen, LV_SYMBOL_GPS, "menu.jog");
#else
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
#ifdef HOME_SHORTCUTS
    .refresh = refresh_home,
    .refresh_period_ms = 500,
#endif
};

#if defined(BACKEND_COMM_STUB) && defined(HOME_SHORTCUTS)
/* Capture the installed layout without reading a host name or cloud report,
 * even when another catalog page pops back to Home. */
static lv_obj_t *home_example_create(void)
{
    lv_obj_t *screen = home_create();
    lv_label_set_text(printer, "Studio west");
    show_link(false);
    return screen;
}

const screen_ops_t screen_home_example = {
    .name = "app.name",
    .create = home_example_create,
    .destroy = home_destroy,
};
#endif
