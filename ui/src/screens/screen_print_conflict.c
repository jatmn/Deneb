/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Network print configuration conflict prompt.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "lvgl.h"
#include "backend_comm.h"
#include "command_format.h"
#include "pending_job_file.h"
#include "print_state_rules.h"

#include <stdio.h>
#include <string.h>

static lv_obj_t *conflict_screen = NULL;
static lv_obj_t *message_label = NULL;
static lv_obj_t *detail_label = NULL;
static lv_obj_t *status_label = NULL;
static int current_pending = 0;

int print_conflict_has_pending(void)
{
    return deneb_pending_job_file_has_conflict_default();
}

static void finish_prompt(const char *status_key)
{
    if (status_label)
        lv_label_set_text(status_label, locale_get(status_key));
    screen_mgr_pop();
}

static void continue_btn_cb(lv_event_t *e)
{
    (void)e;
    if (status_label)
        lv_label_set_text(status_label, locale_get("print_conflict.continuing"));
    if (backend_send_pending_instruction(DENEB_PRINT_REQ_PREPARE) == 0) {
        finish_prompt("print_conflict.continuing");
    } else if (status_label)
        lv_label_set_text(status_label, locale_get("print_conflict.action_failed"));
}

static void cancel_btn_cb(lv_event_t *e)
{
    (void)e;
    if (status_label)
        lv_label_set_text(status_label, locale_get("print_conflict.cancelled"));
    if (backend_send_pending_instruction(DENEB_COMMAND_VERB_ABORT) == 0)
        finish_prompt("print_conflict.cancelled");
    else if (status_label)
        lv_label_set_text(status_label, locale_get("print_conflict.action_failed"));
}

static void load_prompt_text(void)
{
    deneb_pending_job_conflict_prompt_t prompt;
    char msg[256];
    char detail[160];

    current_pending = 0;
    deneb_pending_job_file_conflict_prompt_default(&prompt);
    current_pending = prompt.is_pending;

    locale_format_ss(msg, sizeof(msg), "print_conflict.message_fmt",
                     prompt.target_name, prompt.loaded_name);
    locale_format_s(detail, sizeof(detail), "print_conflict.job_fmt",
                    prompt.job_name);

    lv_label_set_text(message_label, msg);
    lv_label_set_text(detail_label, detail);
    lv_label_set_text(status_label, current_pending ? "" :
                      locale_get("print_conflict.action_failed"));
}

static lv_obj_t *conflict_create(void)
{
    conflict_screen = ui_create_screen(8, 0, false);
    lv_obj_set_flex_flow(conflict_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(conflict_screen, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *card = ui_create_card(conflict_screen, 304, 192, 10);
    ui_card_set_accent(card, UI_COLOR_WARN);
    lv_obj_set_style_pad_left(card, 12, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *icon_badge = lv_obj_create(card);
    lv_obj_set_size(icon_badge, 32, 32);
    lv_obj_set_style_bg_color(icon_badge, lv_color_hex(UI_COLOR_WARN_SOFT), 0);
    lv_obj_set_style_border_color(icon_badge, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_set_style_border_width(icon_badge, 1, 0);
    lv_obj_set_style_radius(icon_badge, 16, 0);
    lv_obj_set_style_pad_all(icon_badge, 0, 0);
    lv_obj_remove_flag(icon_badge, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *icon = lv_label_create(icon_badge);
    lv_label_set_text(icon, LV_SYMBOL_WARNING);
    lv_obj_set_style_text_color(icon, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_set_style_text_font(icon, &deneb_font_14, 0);
    lv_obj_center(icon);

    message_label = lv_label_create(card);
    lv_obj_set_width(message_label, 276);
    lv_label_set_long_mode(message_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(message_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(message_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(message_label, &deneb_font_12, 0);

    detail_label = lv_label_create(card);
    lv_obj_set_width(detail_label, 276);
    lv_label_set_long_mode(detail_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(detail_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(detail_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(detail_label, &deneb_font_12, 0);

    lv_obj_t *actions = ui_create_transparent_box(card, 276, 36);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    ui_create_btn(actions, 132, 34, locale_get("print_conflict.cancel"),
                  &deneb_font_12, UI_BTN_DEFAULT, cancel_btn_cb, NULL, NULL);
    ui_create_btn(actions, 136, 34, locale_get("print_conflict.continue"),
                  &deneb_font_12, UI_BTN_PRIMARY, continue_btn_cb, NULL, NULL);

    status_label = lv_label_create(card);
    lv_obj_set_width(status_label, 276);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_12, 0);

    load_prompt_text();
    return conflict_screen;
}

static void conflict_destroy(void)
{
    conflict_screen = NULL;
    message_label = NULL;
    detail_label = NULL;
    status_label = NULL;
    current_pending = 0;
}

const screen_ops_t screen_print_conflict = {
    .name = "print_conflict.title",
    .create = conflict_create,
    .destroy = conflict_destroy,
    .show_back = false,
};
