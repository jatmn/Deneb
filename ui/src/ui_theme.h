/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Cygnus Observatory design tokens and shared LVGL v9 styling helpers
 * for the Deneb 320x240 RGB565 touchscreen UI.
 */

#ifndef UI_THEME_H
#define UI_THEME_H

#include "lvgl.h"
#include "app_fonts.h"
#include <stdbool.h>
#include <stdint.h>

/* Viewport geometry */
#define UI_SCREEN_W            320
#define UI_SCREEN_H            208
#define UI_HEADER_H            32

/* Cygnus Observatory palette */
#define UI_COLOR_BG            0x0B0E14
#define UI_COLOR_HEADER        0x111620
#define UI_COLOR_HEADER_BORDER 0x232C3D
#define UI_COLOR_CARD          0x131924
#define UI_COLOR_CARD_ALT      0x1A2232
#define UI_COLOR_BORDER        0x263042
#define UI_COLOR_DIVIDER       0x1E2738

#define UI_COLOR_BTN           0x182030
#define UI_COLOR_BTN_PRESSED   0x233047
#define UI_COLOR_BTN_BORDER    0x29354B
#define UI_COLOR_BTN_DISABLED  0x141923
#define UI_COLOR_BTN_DIS_BDR   0x1F2736

#define UI_COLOR_TEXT          0xEDF2F7
#define UI_COLOR_TEXT_DIM      0x8A96AC
#define UI_COLOR_TEXT_DISABLED 0x4F5B70
#define UI_COLOR_TEXT_ON_ACCENT 0xF8FAFC

/* Primary celestial blue for CTAs & selected states */
#define UI_COLOR_PRIMARY       0x1D4E89
#define UI_COLOR_PRIMARY_PR    0x2762AA
#define UI_COLOR_PRIMARY_BDR   0x3B82F6
#define UI_COLOR_SELECT_BG     0x12263F

/* Subtle starlight gold reserved for brand accent, nozzle heat, and caution */
#define UI_COLOR_GOLD          0xE5A93B
#define UI_COLOR_GOLD_PRESSED  0xC99028
#define UI_COLOR_GOLD_SOFT     0x261F12

#define UI_COLOR_CYAN          0x38BDF8
#define UI_COLOR_CYAN_PRESSED  0x229ED9
#define UI_COLOR_CYAN_SOFT     0x102636

#define UI_COLOR_OK            0x34D399
#define UI_COLOR_OK_PRESSED    0x22B57E
#define UI_COLOR_OK_SOFT       0x0F2B24

#define UI_COLOR_WARN          0xFBBF24
#define UI_COLOR_WARN_PRESSED  0xD99E11
#define UI_COLOR_WARN_SOFT     0x2E2410

#define UI_COLOR_DANGER        0xE5484D
#define UI_COLOR_DANGER_PRESSED 0xC6363B
#define UI_COLOR_DANGER_SOFT   0x311419

#define UI_COLOR_TRACK         0x242E40
#define UI_COLOR_KNOB          0xF8FAFC
#define UI_COLOR_SCROLLBAR     0x33415A

/* Radii */
#define UI_RADIUS_SM           4
#define UI_RADIUS_BTN          6
#define UI_RADIUS_CARD         6
#define UI_RADIUS_PILL         12

typedef enum {
    UI_BTN_DEFAULT = 0,
    UI_BTN_PRIMARY,
    UI_BTN_COOL,
    UI_BTN_SUCCESS,
    UI_BTN_WARN,
    UI_BTN_DANGER,
    UI_BTN_SELECTED,
} ui_btn_variant_t;

static inline void ui_style_scrollbar(lv_obj_t *obj)
{
    lv_obj_set_style_bg_color(obj, lv_color_hex(UI_COLOR_SCROLLBAR), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(obj, LV_OPA_70, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(obj, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(obj, 2, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(obj, 2, LV_PART_SCROLLBAR);
}

static inline lv_obj_t *ui_create_screen(int32_t pad, int32_t gap, bool scrollable)
{
    lv_obj_t *scr = lv_obj_create(lv_screen_active());
    lv_obj_set_size(scr, UI_SCREEN_W, UI_SCREEN_H);
    lv_obj_align(scr, LV_ALIGN_TOP_LEFT, 0, UI_HEADER_H);
    lv_obj_set_style_bg_color(scr, lv_color_hex(UI_COLOR_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(scr, 0, 0);
    lv_obj_set_style_border_width(scr, 0, 0);
    lv_obj_set_style_pad_all(scr, pad, 0);
    lv_obj_set_style_pad_gap(scr, gap, 0);
    lv_obj_set_style_text_color(scr, lv_color_hex(UI_COLOR_TEXT), 0);

    if (scrollable) {
        lv_obj_set_scroll_dir(scr, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_AUTO);
        lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLL_ELASTIC);
        lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLL_MOMENTUM);
        ui_style_scrollbar(scr);
    } else {
        lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    }

    return scr;
}

static inline lv_obj_t *ui_create_card(lv_obj_t *parent, int32_t w, int32_t h,
                                       int32_t pad)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, w, h);
    lv_obj_set_style_bg_color(card, lv_color_hex(UI_COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(UI_COLOR_BORDER), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, UI_RADIUS_CARD, 0);
    lv_obj_set_style_pad_all(card, pad, 0);
    lv_obj_set_style_shadow_width(card, 0, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

static inline lv_obj_t *ui_create_transparent_box(lv_obj_t *parent, int32_t w, int32_t h)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_size(box, w, h);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_pad_all(box, 0, 0);
    lv_obj_set_style_radius(box, 0, 0);
    lv_obj_set_style_shadow_width(box, 0, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    return box;
}

/* A card for the text of a page. In a column it takes the height that the
 * page's buttons leave. Labels go into the returned box. They stay in the
 * middle, and longer text scrolls. */
static inline lv_obj_t *ui_create_text_card(lv_obj_t *page)
{
    lv_obj_t *card = ui_create_card(page, lv_pct(100), 0, 8);
    lv_obj_set_flex_grow(card, 1);
    lv_obj_add_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(card, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(card, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    ui_style_scrollbar(card);
    lv_obj_t *box = ui_create_transparent_box(card, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(box, lv_pct(100), 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(box, 10, 0);
    return box;
}

/* One centered paragraph of a text card. */
static inline lv_obj_t *ui_create_card_text(lv_obj_t *box, const char *text, uint32_t color)
{
    lv_obj_t *label = lv_label_create(box);
    lv_obj_set_width(label, lv_pct(100));
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(label, &deneb_font_14, 0);
    lv_label_set_text(label, text);
    return label;
}

/* A page that is a column of parts. Give one part flex_grow, so that the
 * page always uses the full height. */
static inline lv_obj_t *ui_create_column_page(void)
{
    lv_obj_t *page = ui_create_screen(8, 8, false);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return page;
}

/* A row for two buttons of 148 px side by side. */
static inline lv_obj_t *ui_create_button_row(lv_obj_t *page, int32_t h)
{
    lv_obj_t *row = ui_create_transparent_box(page, 304, h);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return row;
}

static inline lv_obj_t *ui_create_divider(lv_obj_t *parent, int32_t w)
{
    lv_obj_t *line = lv_obj_create(parent);
    lv_obj_set_size(line, w, 1);
    lv_obj_set_style_bg_color(line, lv_color_hex(UI_COLOR_DIVIDER), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(line, 0, 0);
    lv_obj_set_style_pad_all(line, 0, 0);
    lv_obj_set_style_radius(line, 0, 0);
    lv_obj_remove_flag(line, LV_OBJ_FLAG_SCROLLABLE);
    return line;
}

static inline void ui_style_btn(lv_obj_t *btn, ui_btn_variant_t variant)
{
    uint32_t bg = UI_COLOR_BTN;
    uint32_t bg_pr = UI_COLOR_BTN_PRESSED;
    uint32_t bdr = UI_COLOR_BTN_BORDER;
    uint32_t fg = UI_COLOR_TEXT;
    int32_t bdr_w = 1;

    switch (variant) {
        case UI_BTN_PRIMARY:
            bg = UI_COLOR_PRIMARY;
            bg_pr = UI_COLOR_PRIMARY_PR;
            bdr = UI_COLOR_PRIMARY_BDR;
            fg = UI_COLOR_TEXT_ON_ACCENT;
            break;
        case UI_BTN_COOL:
            bg = UI_COLOR_CYAN_SOFT;
            bg_pr = UI_COLOR_CARD_ALT;
            bdr = UI_COLOR_CYAN;
            fg = UI_COLOR_CYAN;
            break;
        case UI_BTN_SUCCESS:
            bg = UI_COLOR_OK_SOFT;
            bg_pr = UI_COLOR_CARD_ALT;
            bdr = UI_COLOR_OK;
            fg = UI_COLOR_OK;
            break;
        case UI_BTN_WARN:
            bg = UI_COLOR_WARN_SOFT;
            bg_pr = UI_COLOR_CARD_ALT;
            bdr = UI_COLOR_WARN;
            fg = UI_COLOR_WARN;
            break;
        case UI_BTN_DANGER:
            bg = UI_COLOR_DANGER;
            bg_pr = UI_COLOR_DANGER_PRESSED;
            bdr = UI_COLOR_DANGER;
            fg = 0xFFFFFF;
            break;
        case UI_BTN_SELECTED:
            bg = UI_COLOR_SELECT_BG;
            bg_pr = UI_COLOR_CARD_ALT;
            bdr = UI_COLOR_CYAN;
            fg = UI_COLOR_TEXT;
            break;
        case UI_BTN_DEFAULT:
        default:
            break;
    }

    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_pr), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn, lv_color_hex(bdr), 0);
    lv_obj_set_style_border_width(btn, bdr_w, 0);
    lv_obj_set_style_text_color(btn, lv_color_hex(fg), 0);
    lv_obj_set_style_radius(btn, UI_RADIUS_BTN, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_outline_width(btn, 0, 0);

    lv_obj_set_style_bg_color(btn, lv_color_hex(UI_COLOR_BTN_DISABLED), LV_STATE_DISABLED);
    lv_obj_set_style_border_color(btn, lv_color_hex(UI_COLOR_BTN_DIS_BDR), LV_STATE_DISABLED);
    lv_obj_set_style_text_color(btn, lv_color_hex(UI_COLOR_TEXT_DISABLED), LV_STATE_DISABLED);
    lv_obj_set_style_opa(btn, LV_OPA_COVER, LV_STATE_DISABLED);
    lv_obj_set_style_recolor_opa(btn, LV_OPA_TRANSP, LV_STATE_DISABLED);
}

static inline lv_obj_t *ui_create_btn(lv_obj_t *parent, int32_t w, int32_t h,
                                      const char *text, const lv_font_t *font,
                                      ui_btn_variant_t variant,
                                      lv_event_cb_t cb, void *user_data,
                                      lv_obj_t **label_out)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    ui_style_btn(btn, variant);
    lv_obj_set_style_pad_hor(btn, 6, 0);
    lv_obj_set_style_pad_ver(btn, 0, 0);
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_PRESS_LOCK);
    if (cb)
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text ? text : "");
    if (font)
        lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_center(lbl);
    if (label_out)
        *label_out = lbl;
    return btn;
}

static inline lv_obj_t *ui_create_list_row(lv_obj_t *parent, int32_t w, int32_t h,
                                           const char *icon, uint32_t icon_color,
                                           const char *text, const lv_font_t *font,
                                           bool chevron, bool selected,
                                           lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    ui_style_btn(btn, selected ? UI_BTN_SELECTED : UI_BTN_DEFAULT);
    if (!selected)
        lv_obj_set_style_bg_color(btn, lv_color_hex(UI_COLOR_CARD), 0);
    lv_obj_set_style_pad_hor(btn, 10, 0);
    lv_obj_set_style_pad_ver(btn, 0, 0);
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_PRESS_LOCK);
    if (cb)
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    int32_t text_x = 0;
    if (icon) {
        lv_obj_t *ic = lv_label_create(btn);
        lv_label_set_text(ic, icon);
        lv_obj_set_style_text_color(ic, lv_color_hex(icon_color), 0);
        lv_obj_set_style_text_font(ic, &deneb_font_14, 0);
        lv_obj_align(ic, LV_ALIGN_LEFT_MID, 0, 0);
        text_x = 24;
    }

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text ? text : "");
    if (font)
        lv_obj_set_style_text_font(lbl, font, 0);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(lbl, w - 24 - text_x - (chevron ? 18 : 0));
    lv_obj_align(lbl, LV_ALIGN_LEFT_MID, text_x, 0);

    if (chevron) {
        lv_obj_t *chev = lv_label_create(btn);
        lv_label_set_text(chev, LV_SYMBOL_RIGHT);
        lv_obj_set_style_text_color(chev, lv_color_hex(selected ? UI_COLOR_CYAN : UI_COLOR_TEXT_DIM), 0);
        lv_obj_set_style_text_font(chev, &deneb_font_12, 0);
        lv_obj_align(chev, LV_ALIGN_RIGHT_MID, 0, 0);
    }

    return btn;
}

static inline void ui_style_slider(lv_obj_t *slider, uint32_t accent_hex)
{
    lv_obj_set_style_bg_color(slider, lv_color_hex(UI_COLOR_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(slider, 5, LV_PART_MAIN);

    lv_obj_set_style_bg_color(slider, lv_color_hex(accent_hex), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(slider, 5, LV_PART_INDICATOR);

    lv_obj_set_style_bg_color(slider, lv_color_hex(UI_COLOR_KNOB), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_border_color(slider, lv_color_hex(accent_hex), LV_PART_KNOB);
    lv_obj_set_style_border_width(slider, 2, LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, 4, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(slider, 0, LV_PART_KNOB);
}

static inline void ui_style_switch(lv_obj_t *sw)
{
    lv_obj_set_style_bg_color(sw, lv_color_hex(UI_COLOR_TRACK), LV_PART_MAIN);
    lv_obj_set_style_border_color(sw, lv_color_hex(UI_COLOR_BTN_BORDER), LV_PART_MAIN);
    lv_obj_set_style_border_width(sw, 1, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, lv_color_hex(UI_COLOR_OK), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, lv_color_hex(UI_COLOR_KNOB), LV_PART_KNOB);
    lv_obj_set_style_pad_all(sw, -2, LV_PART_KNOB);
}

static inline lv_obj_t *ui_create_switch_row(lv_obj_t *parent, const char *text)
{
    lv_obj_t *card = ui_create_card(parent, 300, 36, 6);
    lv_obj_set_style_pad_hor(card, 10, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *lbl = lv_label_create(card);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(lbl, &deneb_font_12, 0);

    lv_obj_t *sw = lv_switch_create(card);
    lv_obj_set_size(sw, 46, 24);
    ui_style_switch(sw);
    return sw;
}

static inline void ui_style_badge(lv_obj_t *badge, lv_obj_t *lbl,
                                  uint32_t bg_hex, uint32_t fg_hex)
{
    lv_obj_set_style_bg_color(badge, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(badge, lv_color_hex(fg_hex), 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_radius(badge, UI_RADIUS_PILL, 0);
    if (lbl)
        lv_obj_set_style_text_color(lbl, lv_color_hex(fg_hex), 0);
}

#endif /* UI_THEME_H */
