/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Stock material selection/import entry points.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "lvgl.h"
#include "material_catalog.h"
#include "print_profile.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_obj_t *screen = NULL;
static lv_obj_t *status_label = NULL;
static lv_obj_t *material_list = NULL;
static char current_guid[64];

static int import_usb_material_profiles(void)
{
    int imported = 0;

    if (deneb_material_catalog_import_tree(DENEB_MATERIAL_IMPORT_USB_ROOT,
                                           DENEB_MATERIAL_CATALOG_DIR,
                                           DENEB_MATERIAL_IMPORT_MAX_DEPTH,
                                           &imported) < 0)
        return -1;
    return imported;
}

static void update_material_highlights(void)
{
    if (!material_list)
        return;

    uint32_t child_count = lv_obj_get_child_count(material_list);
    for (uint32_t i = 0; i < child_count; i++) {
        lv_obj_t *btn = lv_obj_get_child(material_list, (int32_t)i);
        const deneb_print_profile_material_choice_t *choice =
            deneb_print_profile_material_choice((size_t)i);
        if (!btn || !choice)
            continue;
        bool active = current_guid[0] && strcmp(current_guid, choice->guid) == 0;
        ui_style_btn(btn, active ? UI_BTN_SELECTED : UI_BTN_DEFAULT);
        if (!active)
            lv_obj_set_style_bg_color(btn, lv_color_hex(UI_COLOR_CARD), 0);
    }
}

static void update_current_material_status(void)
{
    const char *label = NULL;

    current_guid[0] = '\0';
    deneb_print_profile_read_loaded_material_guid(current_guid, sizeof(current_guid));
    label = deneb_print_profile_material_label_from_guid(current_guid);

    lv_label_set_text_fmt(status_label, locale_get("material.current_fmt"),
                          label ? label
                                : locale_get("material.current_unknown"));
    update_material_highlights();
}

static void set_material_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    const deneb_print_profile_material_choice_t *choice;
    char cmd[256];

    if (idx < 0)
        return;
    choice = deneb_print_profile_material_choice((size_t)idx);
    if (!choice)
        return;

    if (deneb_print_profile_format_set_material_command(choice->guid, cmd,
                                                        sizeof(cmd)) < 0)
        return;

    if (system(cmd) == 0) {
        snprintf(current_guid, sizeof(current_guid), "%s", choice->guid);
        update_material_highlights();
        lv_label_set_text_fmt(status_label, locale_get("material.set_fmt"),
                              choice->label);
    } else {
        lv_label_set_text(status_label, locale_get("settings.save_failed"));
    }
}

static void import_material_cb(lv_event_t *e)
{
    int imported;

    (void)e;
    lv_label_set_text(status_label, locale_get("material.importing"));
    imported = import_usb_material_profiles();
    if (imported >= 0) {
        lv_label_set_text_fmt(status_label, "Imported %d material profile%s",
                              imported, imported == 1 ? "" : "s");
    } else {
        lv_label_set_text(status_label, locale_get("settings.save_failed"));
    }
}

static lv_obj_t *set_material_create(void)
{
    screen = ui_create_screen(8, 5, true);
    lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *status_card = ui_create_card(screen, 300, LV_SIZE_CONTENT, 7);
    lv_obj_set_style_pad_hor(status_card, 10, 0);

    status_label = lv_label_create(status_card);
    lv_label_set_text(status_label, "");
    lv_obj_set_width(status_label, 276);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_12, 0);

    material_list = ui_create_transparent_box(screen, 300, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(material_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(material_list, 5, 0);

    size_t count = deneb_print_profile_material_choice_count();
    for (size_t i = 0; i < count; i++) {
        const deneb_print_profile_material_choice_t *choice =
            deneb_print_profile_material_choice(i);
        if (!choice)
            continue;
        ui_create_list_row(material_list, 300, 34, NULL, 0,
                           choice->label, &deneb_font_12,
                           false, false, set_material_cb,
                           (void *)(intptr_t)i);
    }

    ui_create_list_row(screen, 300, 36, LV_SYMBOL_DOWNLOAD, UI_COLOR_CYAN,
                       locale_get("material.import"), &deneb_font_12,
                       false, false, import_material_cb, NULL);

    update_current_material_status();

    return screen;
}

static void set_material_destroy(void)
{
    screen = NULL;
    status_label = NULL;
    material_list = NULL;
}

const screen_ops_t screen_set_material = {
    .name = "material.set",
    .create = set_material_create,
    .destroy = set_material_destroy,
    .show_back = true,
};
