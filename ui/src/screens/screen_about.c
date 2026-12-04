/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * About screen. LVGL v9.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "lvgl.h"
#include "printer_identity.h"

static lv_obj_t *about_screen = NULL;

#ifndef DENEB_VERSION
#define DENEB_VERSION "0.1.0-dev"
#endif

#ifndef DENEB_STOCK_BASE_VERSION
#define DENEB_STOCK_BASE_VERSION "UM2C 1.5.3 / UM2C_00100503"
#endif

static lv_obj_t *about_create(void)
{
    char printer_id[80];
    deneb_printer_identity_display_id(printer_id, sizeof(printer_id));

    about_screen = ui_create_screen(8, 8, true);
    lv_obj_set_flex_flow(about_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(about_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* Project card */
    lv_obj_t *hero_card = ui_create_card(about_screen, 300, LV_SIZE_CONTENT, 10);
    ui_card_set_accent(hero_card, UI_COLOR_GOLD);
    lv_obj_set_style_pad_left(hero_card, 12, 0);
    lv_obj_set_flex_flow(hero_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(hero_card, 4, 0);

    lv_obj_t *top_line = ui_create_transparent_box(hero_card, 274, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top_line, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top_line, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *name_lbl = lv_label_create(top_line);
    lv_label_set_text(name_lbl, "Deneb");
    lv_obj_set_style_text_color(name_lbl, lv_color_hex(UI_COLOR_GOLD), 0);
    lv_obj_set_style_text_font(name_lbl, &deneb_font_16, 0);

    lv_obj_t *ver_lbl = lv_label_create(top_line);
    lv_label_set_text_fmt(ver_lbl, "v%s", DENEB_VERSION);
    lv_obj_set_style_text_color(ver_lbl, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_set_style_text_font(ver_lbl, &deneb_font_12, 0);

    lv_obj_t *base_lbl = lv_label_create(hero_card);
    lv_label_set_text_fmt(base_lbl, locale_get("about.stock_base_fmt"),
                          DENEB_STOCK_BASE_VERSION);
    lv_obj_set_width(base_lbl, 274);
    lv_label_set_long_mode(base_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(base_lbl, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(base_lbl, &deneb_font_12, 0);

    ui_create_divider(hero_card, 274);

    lv_obj_t *desc_lbl = lv_label_create(hero_card);
    lv_label_set_text(desc_lbl, locale_get("about.description"));
    lv_obj_set_style_text_color(desc_lbl, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(desc_lbl, &deneb_font_12, 0);
    lv_obj_set_width(desc_lbl, 274);
    lv_label_set_long_mode(desc_lbl, LV_LABEL_LONG_MODE_WRAP);

    lv_obj_t *license_lbl = lv_label_create(hero_card);
    lv_label_set_text(license_lbl, locale_get("about.license"));
    lv_obj_set_style_text_color(license_lbl, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(license_lbl, &deneb_font_12, 0);

    lv_obj_t *gh_lbl = lv_label_create(hero_card);
    lv_label_set_text(gh_lbl, "github.com/jatmn/Deneb");
    lv_obj_set_style_text_color(gh_lbl, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_set_style_text_font(gh_lbl, &deneb_font_12, 0);

    /* Device identity & compliance card */
    lv_obj_t *id_card = ui_create_card(about_screen, 300, LV_SIZE_CONTENT, 10);
    ui_card_set_accent(id_card, UI_COLOR_CYAN);
    lv_obj_set_style_pad_left(id_card, 12, 0);
    lv_obj_set_flex_flow(id_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(id_card, 4, 0);

    lv_obj_t *id_title = lv_label_create(id_card);
    lv_label_set_text(id_title, locale_get("about.printer_id"));
    lv_obj_set_style_text_color(id_title, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(id_title, &deneb_font_12, 0);

    lv_obj_t *id_lbl = lv_label_create(id_card);
    lv_label_set_text(id_lbl, printer_id);
    lv_obj_set_width(id_lbl, 274);
    lv_label_set_long_mode(id_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(id_lbl, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(id_lbl, &deneb_font_14, 0);

    ui_create_divider(id_card, 274);

    lv_obj_t *cert_title = lv_label_create(id_card);
    lv_label_set_text(cert_title, locale_get("about.certifications"));
    lv_obj_set_style_text_color(cert_title, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(cert_title, &deneb_font_12, 0);

    lv_obj_t *cert_lbl = lv_label_create(id_card);
    lv_label_set_text(cert_lbl, "South Korea\nR-R-UVB-2PC");
    lv_obj_set_width(cert_lbl, 274);
    lv_label_set_long_mode(cert_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(cert_lbl, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(cert_lbl, &deneb_font_12, 0);

    return about_screen;
}

static void about_destroy(void) { about_screen = NULL; }

const screen_ops_t screen_about = {
    .name = "settings.about",
    .create = about_create,
    .destroy = about_destroy,
    .show_back = true,
};
