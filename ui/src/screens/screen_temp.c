/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Temperature control screen - wired to backend. LVGL v9.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "backend_comm.h"
#include "command_format.h"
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
static lv_obj_t *nozzle_title, *bed_title, *cooldown_title;
/* Retain the receipt and choices if the operator reopens Temperature. */
static uint64_t cooldown_id;
static uint32_t cooldown_started;
static int cooldown_nozzle, cooldown_bed;
static void follow_cooldown(const printer_state_t *s);

static int temp_actions_allowed(void)
{
    return !cooldown_id && deneb_status_state_heater_allowed(backend_get_state());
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
    if (cooldown_id)
        follow_cooldown(s);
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
    lv_obj_set_disabled(nozzle_slider, cooldown_id != 0);
    lv_obj_set_disabled(bed_slider, cooldown_id != 0);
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

/* Keep the result with its control. Setting one heater says nothing
 * about the other one, and a slider value is only a selection. */
static void show_result(lv_obj_t *title, const char *key, int result)
{
    const char *icon = title == cooldown_title ? LV_SYMBOL_POWER "  " : "";
    if (result) {
        lv_label_set_text_fmt(title, "%s%s - %s", icon, locale_get(key),
                              locale_get(result == DENEB_COMMAND_UNCONFIRMED ?
                                         "print.unconfirmed" : "print.failed"));
        lv_obj_set_style_text_color(title, lv_color_hex(UI_COLOR_WARN), LV_STATE_USER_1);
    } else {
        lv_label_set_text_fmt(title, "%s%s", icon, locale_get(key));
    }
    lv_obj_set_state(title, LV_STATE_USER_1, result != 0);
}

static void set_nozzle_btn_cb(lv_event_t *e)
{
    (void)e;
    if (!temp_actions_allowed())
        return;

    int temp = lv_slider_get_value(nozzle_slider);
    char gcode[32];
    int result = deneb_gcode_format_heater_target(DENEB_GCODE_HEATER_NOZZLE,
                                                  (float)temp, gcode, sizeof(gcode));
    show_result(nozzle_title, "temp.nozzle", result ? -1 : backend_send_gcode(gcode));
}

static void set_bed_btn_cb(lv_event_t *e)
{
    (void)e;
    if (!temp_actions_allowed())
        return;

    int temp = lv_slider_get_value(bed_slider);
    char gcode[32];
    int result = deneb_gcode_format_heater_target(DENEB_GCODE_HEATER_BED,
                                                  (float)temp, gcode, sizeof(gcode));
    show_result(bed_title, "temp.bed", result ? -1 : backend_send_gcode(gcode));
}

static void show_cooldown_pending(void)
{
    /* Keep the result legible while the button itself is disabled. */
    lv_obj_set_style_text_color(cooldown_title, lv_color_hex(UI_COLOR_TEXT), LV_STATE_USER_1);
    lv_obj_set_state(cooldown_title, LV_STATE_USER_1, true);
    lv_label_set_text_fmt(cooldown_title, LV_SYMBOL_POWER "  %s...", locale_get("temp.cooldown"));
}

static void follow_cooldown(const printer_state_t *s)
{
    deneb_manual_state_t state = deneb_status_state_manual_result(
        s, cooldown_id, lv_tick_get() - cooldown_started);
    if (state == DENEB_MANUAL_RUNNING || state == DENEB_MANUAL_CANCELLING)
        return;

    /* The service publishes zero targets when it queues the batch. Only
     * completion of this operation confirms the controller finished it. */
    bool failed = s->connected && s->manual_id == cooldown_id &&
                  (s->manual_state == DENEB_MANUAL_ERROR || s->manual_state == DENEB_MANUAL_CANCELLED);
    cooldown_id = 0;
    if (state != DENEB_MANUAL_COMPLETE) {
        show_result(cooldown_title, "temp.cooldown", failed ? -1 : DENEB_COMMAND_UNCONFIRMED);
        return;
    }
    show_result(cooldown_title, "temp.cooldown", 0);
    show_result(nozzle_title, "temp.nozzle", 0);
    show_result(bed_title, "temp.bed", 0);
    nozzle_chosen = bed_chosen = false;
}

static void track_cooldown(void)
{
    cooldown_started = lv_tick_get();
    cooldown_nozzle = lv_slider_get_value(nozzle_slider);
    cooldown_bed = lv_slider_get_value(bed_slider);
    show_cooldown_pending();
    update_temperatures();
}

static void cooldown_btn_cb(lv_event_t *e)
{
    (void)e;
    if (!temp_actions_allowed())
        return;

    deneb_gcode_cooldown_sequence_t seq;
    int result = deneb_gcode_build_cooldown_sequence(&seq) ? -1 :
                 backend_send_tracked_gcodes(seq.lines, 3, &cooldown_id);
    if (result < 0 || !cooldown_id) {
        show_result(cooldown_title, "temp.cooldown", result < 0 ? result : DENEB_COMMAND_UNCONFIRMED);
        return;
    }
    track_cooldown();
}
#endif

/* Return the title label for command feedback. */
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
        return title_lbl;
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

    return title_lbl;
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
    nozzle_title = create_temp_control(
        temp_screen, locale_get("temp.nozzle"), &ic_nozzle_16, UI_COLOR_GOLD, UI_BTN_PRIMARY,
        (int)DENEB_GCODE_MAX_NOZZLE_TEMP_C, nozzle_slider_cb, set_nozzle_btn_cb,
        &nozzle_slider, &nozzle_cur_label, &nozzle_target_label);

    bed_title = create_temp_control(
        temp_screen, locale_get("temp.bed"), &ic_bed_16, UI_COLOR_CYAN, UI_BTN_COOL,
        (int)DENEB_GCODE_MAX_BED_TEMP_C, bed_slider_cb, set_bed_btn_cb,
        &bed_slider, &bed_cur_label, &bed_target_label);

    /* The print service keeps the time, also for the Web UI. */
    lv_obj_t *limit = lv_label_create(temp_screen);
    lv_label_set_text(limit, locale_get("temp.auto_off"));
    lv_obj_set_style_text_color(limit, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(limit, &deneb_font_12, 0);

    /* Cooldown button */
    action_btns[action_btn_count++] =
        ui_create_btn(temp_screen, 304, 32, "", &deneb_font_14,
                      UI_BTN_COOL, cooldown_btn_cb, NULL, &cooldown_title);
    nozzle_chosen = bed_chosen = false;
    if (cooldown_id) {
        show_set_target(nozzle_slider, nozzle_target_label, cooldown_nozzle, &nozzle_chosen);
        show_set_target(bed_slider, bed_target_label, cooldown_bed, &bed_chosen);
        show_cooldown_pending();
    } else {
        show_result(cooldown_title, "temp.cooldown", 0);
    }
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
#else
    nozzle_title = bed_title = cooldown_title = NULL;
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

#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
static lv_obj_t *pending_example(void)
{
    lv_obj_t *page = temp_create();
    cooldown_id = backend_get_state()->manual_id;
    track_cooldown();
    cooldown_id = 0;
    return page;
}

const screen_ops_t screen_temp_pending_example = {
    .name = "menu.temp", .create = pending_example, .destroy = temp_destroy, .show_back = true
};

static lv_obj_t *unconfirmed_example(void)
{
    lv_obj_t *page = temp_create();
    show_result(cooldown_title, "temp.cooldown", DENEB_COMMAND_UNCONFIRMED);
    return page;
}

const screen_ops_t screen_temp_unconfirmed_example = {
    .name = "menu.temp", .create = unconfirmed_example, .destroy = temp_destroy, .show_back = true
};
#endif
