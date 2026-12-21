/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Frame lighting controls.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "backend_comm.h"
#include "command_format.h"
#include "frame_light.h"
#include "settings_store.h"
#include "gcode_command.h"
#include "ui_theme.h"
#include "lvgl.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static lv_obj_t *frame_screen = NULL;
static lv_obj_t *status_label = NULL;
static lv_obj_t *brightness_label = NULL;
static lv_obj_t *brightness_slider = NULL;
static lv_obj_t *on_btn = NULL;
static lv_obj_t *off_btn = NULL;
static lv_timer_t *startup_apply_timer = NULL;

static deneb_frame_light_state_t saved_light;
/* An uncertain output cannot be inferred from the stored preference,
 * even after leaving and reopening the page. */
static const char *light_warning;
static int startup_apply_attempts = 0;

#define STARTUP_APPLY_SETTLE_ATTEMPTS 5
#define STARTUP_APPLY_MAX_ATTEMPTS    180

static void load_saved_light_state(void)
{
    deneb_frame_light_read_saved_state(&saved_light);
}

static int save_light_state(const deneb_frame_light_state_t *state)
{
#ifdef DENEB_IMAGE_BOOT
    char enabled[64], brightness[64];
    int value = deneb_frame_light_clamp_brightness(state->brightness);
    snprintf(enabled, sizeof(enabled), DENEB_FRAME_LIGHT_ENABLED_UCI_KEY "=%d",
             state->enabled ? 1 : 0);
    snprintf(brightness, sizeof(brightness), DENEB_FRAME_LIGHT_BRIGHTNESS_UCI_KEY "=%d",
             value ? value : DENEB_FRAME_LIGHT_DEFAULT_BRIGHTNESS);
    char *const changes[] = {"deneb.frame_light=frame_light", enabled, brightness, NULL};
    return deneb_settings_save_group(changes);
#else
    char cmd[320];

    if (deneb_frame_light_format_save_command(state, cmd, sizeof(cmd)) == 0)
        return system(cmd);
    return -1;
#endif
}

static int apply_light_pwm(int brightness)
{
    char gcode[32];

    if (deneb_gcode_format_frame_light(brightness, gcode, sizeof(gcode)) < 0)
        return -1;
    return backend_send_gcode(gcode);
}

static void update_toggle_buttons(void)
{
    if (on_btn)
        ui_style_btn(on_btn, !light_warning && saved_light.enabled ? UI_BTN_PRIMARY : UI_BTN_DEFAULT);
    if (off_btn)
        ui_style_btn(off_btn, !light_warning && !saved_light.enabled ? UI_BTN_SELECTED : UI_BTN_DEFAULT);
}

static void update_brightness_label(int brightness)
{
    if (brightness_label)
        lv_label_set_text_fmt(brightness_label,
                              locale_get("frame_lighting.brightness_fmt"),
                              brightness);
}

static void update_status_label(int result, bool just_saved)
{
    if (!status_label)
        return;

    update_toggle_buttons();
    if (light_warning || result) {
        const char *key = light_warning ? light_warning : deneb_save_error_key(result);
        lv_label_set_text(status_label, locale_get(key));
        return;
    }
    lv_label_set_text_fmt(status_label,
                          locale_get(just_saved ? "frame_lighting.status_fmt"
                                                : "frame_lighting.setting_fmt"),
                          saved_light.enabled ? locale_get("diagnostics.on")
                                        : locale_get("diagnostics.off"),
                          saved_light.brightness);
}

static void change_light(int enabled, bool apply)
{
    deneb_frame_light_state_t next = {
        .enabled = enabled,
        .brightness = deneb_frame_light_clamp_brightness(lv_slider_get_value(brightness_slider))
    };
    int previous = deneb_frame_light_output_brightness(&saved_light);
    int output = deneb_frame_light_output_brightness(&next);
    int command = apply ? apply_light_pwm(output) : 0;
    /* A sent command supersedes delayed startup restoration unless we
     * know it was refused. */
    if (apply && startup_apply_timer && (!command || command == DENEB_COMMAND_UNCONFIRMED)) {
        lv_timer_delete(startup_apply_timer);
        startup_apply_timer = NULL;
    }
    int result = command ? -1 : save_light_state(&next);
    /* Like language and nozzle, advance the saved selection only on
     * confirmed commit. Never replay a command with a missing reply. */
    if (!result) {
        saved_light = next;
        light_warning = NULL;
    } else if (command == DENEB_COMMAND_UNCONFIRMED) {
        light_warning = "frame_lighting.unknown";
    } else if (result == DENEB_SAVE_UNCONFIRMED) {
        light_warning = "frame_lighting.save_unknown";
    } else if (!command && apply) {
        /* Restore only a known prior output. */
        if (light_warning || (output != previous && apply_light_pwm(previous)))
            light_warning = "frame_lighting.unknown";
    }
    lv_slider_set_value(brightness_slider, saved_light.brightness, LV_ANIM_OFF);
    update_brightness_label(saved_light.brightness);
    update_status_label(result, result == 0);
}

static void light_cb(lv_event_t *e)
{
    change_light((int)(intptr_t)lv_event_get_user_data(e), true);
}

static void brightness_slider_cb(lv_event_t *e)
{
    update_brightness_label(lv_slider_get_value(lv_event_get_target(e)));
}

static void brightness_slider_release_cb(lv_event_t *e)
{
    (void)e;
    /* While uncertain the slider stages a value for an explicit On/Off. */
    if (!light_warning)
        change_light(saved_light.enabled, saved_light.enabled);
}

static lv_obj_t *frame_layout(void)
{
    frame_screen = ui_create_screen(10, 10, false);
    lv_obj_set_flex_flow(frame_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(frame_screen, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *slider_card = ui_create_card(frame_screen, 300, 80, 10);
    lv_obj_set_style_pad_hor(slider_card, 14, 0);

    brightness_label = lv_label_create(slider_card);
    lv_obj_set_width(brightness_label, 270);
    lv_obj_set_style_text_color(brightness_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(brightness_label, &deneb_font_14, 0);
    lv_obj_set_style_text_align(brightness_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(brightness_label, LV_ALIGN_TOP_MID, 0, 0);
    update_brightness_label(saved_light.brightness);

    brightness_slider = lv_slider_create(slider_card);
    lv_obj_set_size(brightness_slider, 256, 10);
    lv_obj_align(brightness_slider, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_slider_set_range(brightness_slider, 1, 100);
    lv_slider_set_value(brightness_slider, saved_light.brightness, LV_ANIM_OFF);
    ui_style_slider(brightness_slider, UI_COLOR_CYAN);
    lv_obj_add_event_cb(brightness_slider, brightness_slider_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(brightness_slider, brightness_slider_release_cb,
                        LV_EVENT_RELEASED, NULL);

    lv_obj_t *actions = ui_create_transparent_box(frame_screen, 300, 40);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    on_btn = ui_create_btn(actions, 145, 38, locale_get("frame_lighting.on"),
                           &deneb_font_12, UI_BTN_DEFAULT, light_cb,
                           (void *)(intptr_t)1, NULL);
    off_btn = ui_create_btn(actions, 145, 38, locale_get("frame_lighting.off"),
                            &deneb_font_12, UI_BTN_DEFAULT, light_cb,
                            (void *)(intptr_t)0, NULL);

    lv_obj_t *status_card = ui_create_card(frame_screen, 300, 36, 6);
    status_label = lv_label_create(status_card);
    lv_obj_set_width(status_label, 280);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_12, 0);
    lv_obj_center(status_label);
    update_status_label(0, false);

    return frame_screen;
}

static lv_obj_t *frame_create(void)
{
    load_saved_light_state();
    return frame_layout();
}

static void frame_destroy(void)
{
    frame_screen = NULL;
    status_label = NULL;
    brightness_label = NULL;
    brightness_slider = NULL;
    on_btn = NULL;
    off_btn = NULL;
}

static void startup_apply_timer_cb(lv_timer_t *timer)
{
    startup_apply_attempts++;
    if (startup_apply_attempts < STARTUP_APPLY_SETTLE_ATTEMPTS)
        return;

    if (!backend_manual_action_allowed()) {
        if (startup_apply_attempts < STARTUP_APPLY_MAX_ATTEMPTS)
            return;

        lv_timer_delete(timer);
        startup_apply_timer = NULL;
        return;
    }

    load_saved_light_state();
    int result = apply_light_pwm(deneb_frame_light_output_brightness(&saved_light));
    if (result == DENEB_COMMAND_UNCONFIRMED) {
        light_warning = "frame_lighting.unknown";
        update_status_label(0, false);
    }
    if (!result || result == DENEB_COMMAND_UNCONFIRMED ||
        startup_apply_attempts >= STARTUP_APPLY_MAX_ATTEMPTS) {
        lv_timer_delete(timer);
        startup_apply_timer = NULL;
    }
}

void frame_lighting_schedule_saved_apply(void)
{
    if (startup_apply_timer)
        return;

    startup_apply_attempts = 0;
    startup_apply_timer = lv_timer_create(startup_apply_timer_cb, 1000, NULL);
}

#ifdef BACKEND_COMM_STUB
static lv_obj_t *frame_example(void)
{
    deneb_frame_light_state_init(&saved_light);
    return frame_layout();
}

const screen_ops_t screen_frame_example = {
    .name = "settings.frame_lighting", .create = frame_example, .destroy = frame_destroy, .show_back = true
};
#endif

const screen_ops_t screen_frame_lighting = {
    .name = "settings.frame_lighting",
    .create = frame_create,
    .destroy = frame_destroy,
    .show_back = true,
};
