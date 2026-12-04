/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Factory reset entry point.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "background_action.h"
#include "ui_theme.h"
#include "lvgl.h"

#include <stdlib.h>

static lv_obj_t *reset_screen = NULL;
static lv_obj_t *status_label = NULL;
static int reset_armed = 0;
static pid_t reset_pid;
static lv_timer_t *reset_timer;
#define RESET_LOCK "/tmp/deneb-maintenance.lock"

static void reset_poll(lv_timer_t *timer)
{
    (void)timer;
    int owned = reset_pid > 0;
    int rc = reset_pid > 0 ? deneb_background_action_poll(&reset_pid) :
                            (deneb_background_action_running(RESET_LOCK) ? 0 : -1);
    if (rc == 0)
        return;
    if (status_label)
        lv_label_set_text(status_label, locale_get(!owned ? "maintenance.ended" :
                         rc > 0 ? "factory_reset.complete" : "factory_reset.failed"));
    lv_timer_delete(reset_timer);
    reset_timer = NULL;
}

static void reset_cb(lv_event_t *e)
{
    (void)e;
    if (reset_timer || deneb_background_action_running(RESET_LOCK))
        return;
    if (!reset_armed) {
        reset_armed = 1;
        lv_label_set_text(status_label, locale_get("factory_reset.tap_again"));
        return;
    }

    lv_label_set_text(status_label, locale_get("factory_reset.started"));
    reset_armed = 0;
    if (deneb_background_action_start(RESET_LOCK,
            "sleep 3; yes | /sbin/firstboot && /sbin/reboot now",
            "/tmp/deneb-factory-reset.log", &reset_pid) == 0)
        reset_timer = lv_timer_create(reset_poll, 250, NULL);
    else
        lv_label_set_text(status_label, locale_get("factory_reset.failed"));
}

static lv_obj_t *reset_create(void)
{
    reset_screen = ui_create_screen(10, 0, false);
    lv_obj_set_flex_flow(reset_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(reset_screen, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *card = ui_create_card(reset_screen, 300, 186, 12);
    ui_card_set_accent(card, UI_COLOR_DANGER);
    lv_obj_set_style_pad_left(card, 14, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *icon_badge = lv_obj_create(card);
    lv_obj_set_size(icon_badge, 36, 36);
    lv_obj_set_style_bg_color(icon_badge, lv_color_hex(UI_COLOR_DANGER_SOFT), 0);
    lv_obj_set_style_border_color(icon_badge, lv_color_hex(UI_COLOR_DANGER), 0);
    lv_obj_set_style_border_width(icon_badge, 1, 0);
    lv_obj_set_style_radius(icon_badge, 18, 0);
    lv_obj_set_style_pad_all(icon_badge, 0, 0);
    lv_obj_remove_flag(icon_badge, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *icon = lv_label_create(icon_badge);
    lv_label_set_text(icon, LV_SYMBOL_WARNING);
    lv_obj_set_style_text_color(icon, lv_color_hex(UI_COLOR_DANGER), 0);
    lv_obj_set_style_text_font(icon, &deneb_font_16, 0);
    lv_obj_center(icon);

    lv_obj_t *msg = lv_label_create(card);
    lv_label_set_text(msg, locale_get("factory_reset.warning"));
    lv_obj_set_width(msg, 266);
    lv_label_set_long_mode(msg, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(msg, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(msg, &deneb_font_12, 0);

    ui_create_btn(card, 260, 40, locale_get("settings.factory_reset"),
                  &deneb_font_14, UI_BTN_DANGER, reset_cb, NULL, NULL);

    status_label = lv_label_create(card);
    lv_obj_set_width(status_label, 266);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(status_label, "");
    lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_12, 0);

    if (reset_timer || deneb_background_action_running(RESET_LOCK)) {
        lv_label_set_text(status_label, locale_get(reset_pid > 0 ?
                         "factory_reset.started" : "maintenance.running"));
        if (!reset_timer)
            reset_timer = lv_timer_create(reset_poll, 250, NULL);
    }
    return reset_screen;
}

static void reset_destroy(void)
{
    reset_screen = NULL;
    status_label = NULL;
    reset_armed = 0;
}

const screen_ops_t screen_factory_reset = {
    .name = "settings.factory_reset",
    .create = reset_create,
    .destroy = reset_destroy,
    .show_back = true,
};
