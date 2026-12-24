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
#include "print_state_rules.h"
#include <string.h>
#ifdef DENEB_IMAGE_BOOT
#include "image_platform.h"
#endif

static lv_obj_t *about_screen = NULL;

#ifndef DENEB_VERSION
#define DENEB_VERSION "0.1.0-dev"
#endif

#ifndef DENEB_STOCK_BASE_VERSION
#define DENEB_STOCK_BASE_VERSION "UM2C 1.5.3 / UM2C_00100503"
#endif

static lv_obj_t *about_page(const char *printer_id, const char *version, const char *base,
                            bool show_code)
{
    about_screen = ui_create_screen(8, 8, true);
    lv_obj_set_flex_flow(about_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(about_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* Project card */
    lv_obj_t *hero_card = ui_create_card(about_screen, 300, LV_SIZE_CONTENT, 10);
    lv_obj_set_flex_flow(hero_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(hero_card, 4, 0);

    lv_obj_t *top_line = ui_create_transparent_box(hero_card, 278, LV_SIZE_CONTENT);
#ifdef DENEB_IMAGE_BOOT
    /* Give a long build name its own line so the full version stays visible. */
    lv_obj_set_flex_flow(top_line, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(top_line, 4, 0);
#else
    lv_obj_set_flex_flow(top_line, LV_FLEX_FLOW_ROW);
#endif
    lv_obj_set_flex_align(top_line, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *name_lbl = lv_label_create(top_line);
#ifdef DENEB_RAM_PREVIEW
    lv_label_set_text(name_lbl, "Deneb RAM");
#else
    lv_label_set_text(name_lbl, "Deneb");
#endif
    lv_obj_set_style_text_color(name_lbl, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(name_lbl, &deneb_font_16, 0);

    lv_obj_t *ver_lbl = lv_label_create(top_line);
#ifdef DENEB_IMAGE_BOOT
    lv_obj_set_style_max_width(ver_lbl, lv_pct(100), 0);
    lv_label_set_text(ver_lbl, version);
#else
    lv_label_set_text_fmt(ver_lbl, "v%s", version);
#endif
    lv_obj_set_style_text_color(ver_lbl, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_set_style_text_font(ver_lbl, &deneb_font_12, 0);

    lv_obj_t *base_lbl = lv_label_create(hero_card);
#ifdef DENEB_IMAGE_BOOT
    lv_label_set_text(base_lbl, base);
#else
    lv_label_set_text_fmt(base_lbl, locale_get("about.stock_base_fmt"), base);
#endif
    lv_obj_set_width(base_lbl, 278);
    lv_label_set_long_mode(base_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(base_lbl, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(base_lbl, &deneb_font_12, 0);

    ui_create_divider(hero_card, 278);

    lv_obj_t *desc_lbl = lv_label_create(hero_card);
    lv_label_set_text(desc_lbl, locale_get("about.description"));
    lv_obj_set_style_text_color(desc_lbl, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(desc_lbl, &deneb_font_12, 0);
    lv_obj_set_width(desc_lbl, 278);
    lv_label_set_long_mode(desc_lbl, LV_LABEL_LONG_MODE_WRAP);

    lv_obj_t *license_lbl = lv_label_create(hero_card);
    lv_label_set_text(license_lbl, locale_get("about.license"));
    lv_obj_set_style_text_color(license_lbl, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(license_lbl, &deneb_font_12, 0);

#ifdef DENEB_IMAGE_ADMIN
    /* The Web UI of this image serves /usr/share/doc/deneb. */
    lv_obj_t *notices_lbl = lv_label_create(hero_card);
    lv_label_set_text(notices_lbl, locale_get("about.notices"));
    lv_obj_set_style_text_color(notices_lbl, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(notices_lbl, &deneb_font_12, 0);
#endif

    lv_obj_t *gh_lbl = lv_label_create(hero_card);
    lv_label_set_text(gh_lbl, "github.com/jatmn/Deneb");
    lv_obj_set_style_text_color(gh_lbl, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_set_style_text_font(gh_lbl, &deneb_font_12, 0);

    /* Device identity & compliance card */
    lv_obj_t *id_card = ui_create_card(about_screen, 300, LV_SIZE_CONTENT, 10);
    lv_obj_set_flex_flow(id_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(id_card, 4, 0);

    lv_obj_t *id_title = lv_label_create(id_card);
    lv_label_set_text(id_title, locale_get("about.printer_id"));
    lv_obj_set_style_text_color(id_title, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(id_title, &deneb_font_12, 0);

    lv_obj_t *id_lbl = lv_label_create(id_card);
    lv_label_set_text(id_lbl, printer_id);
    lv_obj_set_width(id_lbl, 278);
    lv_label_set_long_mode(id_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(id_lbl, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(id_lbl, &deneb_font_14, 0);

    /* Only the same host UUID as the label. The fallback can be a MAC. */
    if (deneb_print_is_cluster_guid(printer_id) &&
        strcmp(printer_id, DENEB_PRINTER_DEFAULT_GUID)) {
        /* A 36-byte UUID uses version 3 (29 modules). Leave four modules
         * of white on each side at four pixels per module. */
        lv_obj_t *frame = ui_create_transparent_box(id_card, 148, 148);
        lv_obj_set_style_margin_left(frame, (278 - 148) / 2, 0);
        lv_obj_set_style_bg_color(frame, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(frame, LV_OPA_COVER, 0);
        lv_obj_t *qr = lv_qrcode_create(frame);
        lv_qrcode_set_size(qr, 116);
        lv_obj_center(qr);
        if (lv_qrcode_update(qr, printer_id, strlen(printer_id)) != LV_RESULT_OK)
            lv_obj_delete(frame);
        else if (show_code) {
            lv_obj_scroll_to_view_recursive(frame, LV_ANIM_OFF);
            /* Split the eight pixels of padding between title and code. */
            lv_obj_scroll_by(about_screen, 0, 4, LV_ANIM_OFF);
        }
    }

    ui_create_divider(id_card, 278);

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

static lv_obj_t *about_create(void)
{
    char printer_id[80];
    deneb_printer_identity_display_id(printer_id, sizeof(printer_id));
#ifdef DENEB_IMAGE_BOOT
    char base[80];
    deneb_image_platform(base, sizeof(base));
#else
    const char *base = DENEB_STOCK_BASE_VERSION;
#endif
    return about_page(printer_id, DENEB_VERSION, base, false);
}

static void about_destroy(void) { about_screen = NULL; }

const screen_ops_t screen_about = {
    .name = "settings.about",
    .create = about_create,
    .destroy = about_destroy,
    .show_back = true,
};

#ifdef BACKEND_COMM_STUB
/* Never capture the host's network identity, kernel or checkout revision. */
static lv_obj_t *sample_page(bool show_code)
{
#ifdef DENEB_IMAGE_BOOT
    const char *base = "OpenWrt 25.12.6  /  Linux 6.12";
#else
    const char *base = DENEB_STOCK_BASE_VERSION;
#endif
    return about_page("12345678-1234-4567-89ab-123456789abc", "0.0.0-test+000000000000", base,
                      show_code);
}

static lv_obj_t *about_example(void) { return sample_page(false); }
const screen_ops_t screen_about_example = {
    .name = "settings.about", .create = about_example, .destroy = about_destroy, .show_back = true
};

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
static lv_obj_t *printer_id_example(void) { return sample_page(true); }
const screen_ops_t screen_printer_id_example = {
    .name = "settings.about", .create = printer_id_example, .destroy = about_destroy, .show_back = true
};
#endif
#endif
