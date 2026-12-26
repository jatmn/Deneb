/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Temperature control screen - wired to backend. LVGL v9.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "backend_comm.h"
#include "gcode_command.h"
#include "ui_theme.h"
#include "preview_menu.h"
#include "lvgl.h"
#include <stdio.h>
#include <math.h>
#include <string.h>

LV_IMAGE_DECLARE(ic_nozzle_16);
LV_IMAGE_DECLARE(ic_bed_16);

static lv_obj_t *temp_screen = NULL;
static lv_obj_t *nozzle_cur_label = NULL;
static lv_obj_t *nozzle_target_label = NULL;
static lv_obj_t *bed_cur_label = NULL;
static lv_obj_t *bed_target_label = NULL;
static lv_obj_t *nozzle_slider = NULL;
static lv_obj_t *bed_slider = NULL;
static lv_obj_t *action_btns[3];
static size_t action_btn_count;

#ifdef DENEB_RAM_PREVIEW
static lv_obj_t *preview_status;
#else
static bool nozzle_chosen;
static bool bed_chosen;

static int temp_actions_allowed(void)
{
    return deneb_status_state_heater_allowed(backend_get_state());
}
#endif

static void set_celsius_label(lv_obj_t *label, float temp, bool available)
{
    char text[16] = "--";
    if (available)
        snprintf(text, sizeof(text), "%.0f\u00b0C", temp);
    const char *current = lv_label_get_text(label);
    if (!current || strcmp(current, text) != 0)
        lv_label_set_text(label, text);
}

#ifdef DENEB_RAM_PREVIEW
static void show_reading(lv_obj_t *current, lv_obj_t *target, lv_obj_t *bar,
                         bool available, float measured, float requested)
{
    if (!available || !isfinite(measured) || !isfinite(requested)) {
        lv_label_set_text_static(current, "--");
        lv_label_set_text_static(target, "--");
        lv_obj_set_hidden(bar, true);
        return;
    }
    set_celsius_label(current, measured, true);
    set_celsius_label(target, requested, true);
    lv_obj_set_hidden(bar, false);
    int max = lv_bar_get_max_value(bar);
    lv_bar_set_value(bar, measured <= 0 ? 0 : measured >= max ? max : (int)measured, LV_ANIM_OFF);
}

static void update_temperatures(void)
{
    const printer_state_t *s = backend_get_state();
    /* The monitor latches the last sample on a controller fault. Never
     * present that snapshot as live or show it after losing the link. */
    bool available = s && s->connected &&
                     !(s->has_error && !strcmp(s->error_key, "controller_unavailable"));
    const char *message = !available ? "status.lost" :
                          s->has_error ? "preview.fault" : "preview.read_only";
    lv_label_set_text(preview_status, locale_get(message));
    lv_obj_set_style_text_color(preview_status, lv_color_hex(!available || s->has_error
                                ? UI_COLOR_DANGER : UI_COLOR_WARN), 0);
    show_reading(nozzle_cur_label, nozzle_target_label, nozzle_slider,
                 available && !s->nozzle_temp_missing, available ? s->nozzle_temp_cur : 0,
                 available ? s->nozzle_temp_set : 0);
    show_reading(bed_cur_label, bed_target_label, bed_slider,
                 available && !s->bed_temp_missing, available ? s->bed_temp_cur : 0,
                 available ? s->bed_temp_set : 0);
}
#else
/* Start from what is set, or Set could turn off a heated nozzle. */
static void show_set_target(lv_obj_t *slider, lv_obj_t *label, float target, bool *chosen)
{
    if (*chosen)
        return;
    lv_slider_set_value(slider, (int)lroundf(target), LV_ANIM_OFF);
    lv_label_set_text_fmt(label, "%d\u00b0C", (int)lv_slider_get_value(slider));
    *chosen = true;
}

/* The slider targets come from the service once. After that they are local
 * selections and must survive a missed reading. */
static void update_temperatures(void)
{
    const printer_state_t *s = backend_get_state();
    if (nozzle_cur_label)
        set_celsius_label(nozzle_cur_label, s->nozzle_temp_cur,
                          s->connected && !s->nozzle_temp_missing);
    if (bed_cur_label)
        set_celsius_label(bed_cur_label, s->bed_temp_cur,
                          s->connected && !s->bed_temp_missing);
    if (s->connected) {
        show_set_target(nozzle_slider, nozzle_target_label, s->nozzle_temp_set, &nozzle_chosen);
        show_set_target(bed_slider, bed_target_label, s->bed_temp_set, &bed_chosen);
    }
    bool allowed = temp_actions_allowed();
    for (size_t i = 0; i < action_btn_count; i++)
        lv_obj_set_disabled(action_btns[i], !allowed);
}

static void nozzle_slider_cb(lv_event_t *e)
{
    nozzle_chosen = true;
    int temp = lv_slider_get_value(lv_event_get_target(e));
    lv_label_set_text_fmt(nozzle_target_label, "%d\u00b0C", temp);
}

static void bed_slider_cb(lv_event_t *e)
{
    bed_chosen = true;
    int temp = lv_slider_get_value(lv_event_get_target(e));
    lv_label_set_text_fmt(bed_target_label, "%d\u00b0C", temp);
}

static void set_nozzle_btn_cb(lv_event_t *e)
{
    (void)e;
    if (!temp_actions_allowed())
        return;

    int temp = lv_slider_get_value(nozzle_slider);
    char gcode[32];
    if (deneb_gcode_format_heater_target(DENEB_GCODE_HEATER_NOZZLE,
                                         (float)temp, gcode,
                                         sizeof(gcode)) == 0)
        backend_send_gcode(gcode);
}

static void set_bed_btn_cb(lv_event_t *e)
{
    (void)e;
    if (!temp_actions_allowed())
        return;

    int temp = lv_slider_get_value(bed_slider);
    char gcode[32];
    if (deneb_gcode_format_heater_target(DENEB_GCODE_HEATER_BED,
                                         (float)temp, gcode,
                                         sizeof(gcode)) == 0)
        backend_send_gcode(gcode);
}

static void cooldown_btn_cb(lv_event_t *e)
{
    (void)e;
    if (!temp_actions_allowed())
        return;

    deneb_gcode_cooldown_sequence_t seq;
    if (deneb_gcode_build_cooldown_sequence(&seq) != 0 ||
        backend_send_gcodes(seq.lines, 3) != 0)
        return;
    lv_slider_set_value(nozzle_slider, 0, LV_ANIM_ON);
    lv_slider_set_value(bed_slider, 0, LV_ANIM_ON);
    lv_label_set_text(nozzle_target_label, "0\u00b0C");
    lv_label_set_text(bed_target_label, "0\u00b0C");
}
#endif

static lv_obj_t *create_temp_control(lv_obj_t *parent, const char *title,
                                     const lv_image_dsc_t *icon,
                                     uint32_t accent_hex,
                                     ui_btn_variant_t set_variant,
                                     int max_temp, lv_event_cb_t slider_cb,
                                     lv_event_cb_t set_cb,
                                     lv_obj_t **out_slider,
                                     lv_obj_t **out_cur,
                                     lv_obj_t **out_target)
{
    lv_obj_t *panel = ui_create_card(parent, 304, 62, 7);
    lv_obj_set_flex_grow(panel, 1);
    lv_obj_set_style_pad_hor(panel, 9, 0);

    lv_obj_t *icon_img = lv_image_create(panel);
    lv_image_set_src(icon_img, icon);
    lv_obj_set_style_image_recolor(icon_img, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_image_recolor_opa(icon_img, LV_OPA_COVER, 0);
    lv_obj_align(icon_img, LV_ALIGN_TOP_LEFT, 0, -2);

    lv_obj_t *title_lbl = lv_label_create(panel);
    lv_label_set_text(title_lbl, title);
    lv_obj_set_style_text_color(title_lbl, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_text_font(title_lbl, &deneb_font_12, 0);
    lv_obj_align(title_lbl, LV_ALIGN_TOP_LEFT, 24, 1);

    lv_obj_t *nums = ui_create_transparent_box(panel, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(nums, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(nums, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(nums, 6, 0);
    lv_obj_align(nums, LV_ALIGN_TOP_RIGHT, 0, -1);

    *out_cur = lv_label_create(nums);
    lv_label_set_text(*out_cur, "---\u00b0C");
    lv_obj_set_style_text_color(*out_cur, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(*out_cur, &deneb_font_14, 0);

    lv_obj_t *sep_lbl = lv_label_create(nums);
    lv_label_set_text(sep_lbl, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(sep_lbl, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(sep_lbl, &deneb_font_12, 0);

    *out_target = lv_label_create(nums);
    lv_label_set_text(*out_target, "0\u00b0C");
    lv_obj_set_style_text_color(*out_target, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_text_font(*out_target, &deneb_font_14, 0);

    if (!set_cb) {
        *out_slider = lv_bar_create(panel);
        lv_obj_set_size(*out_slider, 282, 10);
        lv_obj_align(*out_slider, LV_ALIGN_BOTTOM_MID, 0, -8);
        lv_bar_set_range(*out_slider, 0, max_temp);
        lv_obj_set_style_bg_color(*out_slider, lv_color_hex(UI_COLOR_TRACK), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(*out_slider, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(*out_slider, 5, LV_PART_MAIN);
        lv_obj_set_style_bg_color(*out_slider, lv_color_hex(accent_hex), LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(*out_slider, LV_OPA_COVER, LV_PART_INDICATOR);
        lv_obj_set_style_radius(*out_slider, 5, LV_PART_INDICATOR);
        return panel;
    }

    *out_slider = lv_slider_create(panel);
    lv_obj_set_size(*out_slider, 206, 10);
    lv_obj_align(*out_slider, LV_ALIGN_BOTTOM_LEFT, 6, -8);
    lv_slider_set_range(*out_slider, 0, max_temp);
    lv_slider_set_value(*out_slider, 0, LV_ANIM_OFF);
    ui_style_slider(*out_slider, accent_hex);
    lv_obj_add_event_cb(*out_slider, slider_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *set_btn = ui_create_btn(panel, 58, 28, locale_get("temp.set"),
                                      &deneb_font_12, set_variant, set_cb,
                                      NULL, NULL);
    lv_obj_align(set_btn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    action_btns[action_btn_count++] = set_btn;

    return panel;
}

static lv_obj_t *temp_create(void)
{
    temp_screen = ui_create_screen(8, 6, false);
    lv_obj_set_flex_flow(temp_screen, LV_FLEX_FLOW_COLUMN);

#ifdef DENEB_RAM_PREVIEW
    create_temp_control(temp_screen, locale_get("temp.nozzle"),
                        &ic_nozzle_16, UI_COLOR_GOLD, UI_BTN_DEFAULT,
                        (int)DENEB_GCODE_MAX_NOZZLE_TEMP_C, NULL, NULL,
                        &nozzle_slider, &nozzle_cur_label, &nozzle_target_label);
    create_temp_control(temp_screen, locale_get("temp.bed"),
                        &ic_bed_16, UI_COLOR_CYAN, UI_BTN_DEFAULT,
                        (int)DENEB_GCODE_MAX_BED_TEMP_C, NULL, NULL,
                        &bed_slider, &bed_cur_label, &bed_target_label);
    preview_status = preview_notice(temp_screen);
    update_temperatures();
#else
    create_temp_control(temp_screen, locale_get("temp.nozzle"),
                        &ic_nozzle_16, UI_COLOR_GOLD, UI_BTN_PRIMARY,
                        (int)DENEB_GCODE_MAX_NOZZLE_TEMP_C, nozzle_slider_cb,
                        set_nozzle_btn_cb, &nozzle_slider, &nozzle_cur_label,
                        &nozzle_target_label);

    create_temp_control(temp_screen, locale_get("temp.bed"),
                        &ic_bed_16, UI_COLOR_CYAN, UI_BTN_COOL,
                        (int)DENEB_GCODE_MAX_BED_TEMP_C, bed_slider_cb,
                        set_bed_btn_cb, &bed_slider, &bed_cur_label,
                        &bed_target_label);

    /* The print service keeps the time, also for the Web UI. */
    lv_obj_t *limit = lv_label_create(temp_screen);
    lv_label_set_text(limit, locale_get("temp.auto_off"));
    lv_obj_set_style_text_color(limit, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(limit, &deneb_font_12, 0);

    /* Cooldown button */
    lv_obj_t *cd_lbl = NULL;
    action_btns[action_btn_count++] =
        ui_create_btn(temp_screen, 304, 32, "", &deneb_font_14,
                      UI_BTN_COOL, cooldown_btn_cb, NULL, &cd_lbl);
    lv_label_set_text_fmt(cd_lbl, "%s  %s", LV_SYMBOL_POWER,
                          locale_get("temp.cooldown"));

    nozzle_chosen = bed_chosen = false;
    update_temperatures();
#endif

    return temp_screen;
}

static void temp_destroy(void)
{
    temp_screen = NULL;
    nozzle_cur_label = NULL;
    nozzle_target_label = NULL;
    bed_cur_label = NULL;
    bed_target_label = NULL;
    nozzle_slider = NULL;
    bed_slider = NULL;
    action_btn_count = 0;
#ifdef DENEB_RAM_PREVIEW
    preview_status = NULL;
#endif
}

const screen_ops_t screen_temp = {
    .name = "menu.temp",
    .create = temp_create,
    .destroy = temp_destroy,
    .show_back = true,
    .refresh = update_temperatures,
    .refresh_period_ms = 500,
};
