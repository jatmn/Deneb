/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Manual jog screen - uses Deneb-owned native macros for homing. LVGL v9.
 *
 * Macro files on device:
 *   home_and_center_head.gcode - Home all axes and center head
 *   home_release.gcode         - Home and release motors
 *   move_buildplate_up.gcode   - Move buildplate up
 *   move_buildplate_down.gcode - Move buildplate down
 *
 * Jogging uses shared Deneb G-code format helpers for relative moves and Z
 * homing so web/API and touchscreen motion commands stay aligned.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "backend_comm.h"
#include "command_format.h"
#include "gcode_command.h"
#include "manual_motion.h"
#include "ui_theme.h"
#include "lvgl.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static lv_obj_t *jog_screen = NULL;
static lv_obj_t *x_pos_label = NULL;
static lv_obj_t *y_pos_label = NULL;
static lv_obj_t *z_pos_label = NULL;
static lv_obj_t *step_btns[3] = {NULL, NULL, NULL};
static lv_obj_t *jog_status_label = NULL;

static const int step_sizes[] = {1, 10, 50};
static int current_step_idx = 1;

static int motion_allowed(void)
{
    const printer_state_t *s = backend_get_state();
    if (s && s->plate_id && backend_is_ready()) {
        lv_label_set_text(jog_status_label, locale_get("level.plate"));
        return 0;
    }
    if (backend_manual_action_allowed())
        return 1;
    lv_label_set_text(jog_status_label, locale_get("jog.busy"));
    return 0;
}

static void show_command_result(int rc, char axis)
{
    if (rc > 0)
        lv_label_set_text_fmt(jog_status_label, "%c: %s", axis, locale_get(
            rc == DENEB_COMMAND_HOMES_FIRST ? "jog.homes" :
            rc == DENEB_COMMAND_SHORTENED ? "jog.end" : "jog.homes_end"));
    else
        lv_label_set_text(jog_status_label, rc == 0 ? "" : locale_get("jog.unconfirmed"));
}

static void set_position_label(lv_obj_t *label, const char *axis, float pos)
{
    char text[16];
    snprintf(text, sizeof(text), "%s:%.1f", axis, pos);
    const char *current = lv_label_get_text(label);
    if (!current || strcmp(current, text) != 0)
        lv_label_set_text(label, text);
}

static void update_step_buttons(void)
{
    for (int i = 0; i < 3; i++) {
        if (!step_btns[i])
            continue;
        if (i == current_step_idx)
            lv_obj_add_state(step_btns[i], LV_STATE_CHECKED);
        else
            lv_obj_remove_state(step_btns[i], LV_STATE_CHECKED);
    }
}

static void update_position(void)
{
    const printer_state_t *s = backend_get_state();
    if (x_pos_label)
        set_position_label(x_pos_label, "X", s->pos_x);
    if (y_pos_label)
        set_position_label(y_pos_label, "Y", s->pos_y);
    if (z_pos_label)
        set_position_label(z_pos_label, "Z", s->pos_z);
}

static void jog_btn_cb(lv_event_t *e)
{
    if (!motion_allowed())
        return;

    const char *axis_dir = (const char *)lv_event_get_user_data(e);
    int step = step_sizes[current_step_idx];
    deneb_gcode_jog_sequence_t seq;
    char axis = axis_dir[0];
    int sign = (axis_dir[1] == '+') ? 1 : -1;

    if (deneb_gcode_build_jog_sequence(axis, (float)(step * sign), &seq) < 0)
        return;
    show_command_result(backend_send_gcodes(seq.lines, 3), axis);
}

static void home_xy_btn_cb(lv_event_t *e)
{
    deneb_manual_motion_plan_t plan;

    (void)e;
    if (!motion_allowed())
        return;
    if (deneb_manual_motion_plan_action(DENEB_MANUAL_MOTION_ACTION_HOME,
                                        &plan) == 0 &&
        plan.kind == DENEB_MANUAL_MOTION_MACRO)
        show_command_result(backend_send_macro(plan.command), 'X');
}

static void home_z_btn_cb(lv_event_t *e)
{
    deneb_manual_motion_plan_t plan;

    (void)e;
    if (!motion_allowed())
        return;
    if (deneb_manual_motion_plan_action(DENEB_MANUAL_MOTION_ACTION_Z_HOME,
                                        &plan) == 0 &&
        plan.kind == DENEB_MANUAL_MOTION_GCODE)
        show_command_result(backend_send_gcode(plan.command), 'Z');
}

static void step_select_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= 3)
        return;
    current_step_idx = idx;
    update_step_buttons();
}

static void bed_up_btn_cb(lv_event_t *e)
{
    deneb_manual_motion_plan_t plan;

    (void)e;
    if (!motion_allowed())
        return;
    if (deneb_manual_motion_plan_action(DENEB_MANUAL_MOTION_ACTION_BED_UP,
                                        &plan) == 0 &&
        plan.kind == DENEB_MANUAL_MOTION_MACRO)
        show_command_result(backend_send_macro(plan.command), 'Z');
}

static void bed_down_btn_cb(lv_event_t *e)
{
    deneb_manual_motion_plan_t plan;

    (void)e;
    if (!motion_allowed())
        return;
    if (deneb_manual_motion_plan_action(DENEB_MANUAL_MOTION_ACTION_BED_DOWN,
                                        &plan) == 0 &&
        plan.kind == DENEB_MANUAL_MOTION_MACRO)
        show_command_result(backend_send_macro(plan.command), 'Z');
}

static lv_obj_t *create_jog_btn(lv_obj_t *parent, int32_t w, int32_t h,
                                const char *symbol, const char *user_data,
                                ui_btn_variant_t variant, lv_event_cb_t cb)
{
    return ui_create_btn(parent, w, h, symbol, &deneb_font_14, variant,
                         cb, (void *)user_data, NULL);
}

static lv_obj_t *jog_create(void)
{
    jog_screen = ui_create_screen(6, 4, false);
    lv_obj_set_flex_flow(jog_screen, LV_FLEX_FLOW_COLUMN);

    /* Main split area: XY D-pad + step strip on left, Z & Bed cards on right */
    lv_obj_t *main_row = ui_create_transparent_box(jog_screen, 308, 150);
    lv_obj_set_flex_flow(main_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(main_row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    /* Left column */
    lv_obj_t *left_col = ui_create_transparent_box(main_row, 166, 150);
    lv_obj_set_flex_flow(left_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(left_col, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    /* XY D-pad */
    lv_obj_t *dpad = ui_create_transparent_box(left_col, 166, 116);

    lv_obj_t *y_up = create_jog_btn(dpad, 52, 36, LV_SYMBOL_UP, "Y+",
                                    UI_BTN_DEFAULT, jog_btn_cb);
    lv_obj_align(y_up, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t *x_left = create_jog_btn(dpad, 52, 36, LV_SYMBOL_LEFT, "X-",
                                      UI_BTN_DEFAULT, jog_btn_cb);
    lv_obj_align(x_left, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *home_btn = create_jog_btn(dpad, 52, 36, LV_SYMBOL_HOME, NULL,
                                        UI_BTN_PRIMARY, home_xy_btn_cb);
    lv_obj_align(home_btn, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t *x_right = create_jog_btn(dpad, 52, 36, LV_SYMBOL_RIGHT, "X+",
                                       UI_BTN_DEFAULT, jog_btn_cb);
    lv_obj_align(x_right, LV_ALIGN_RIGHT_MID, 0, 0);

    lv_obj_t *y_down = create_jog_btn(dpad, 52, 36, LV_SYMBOL_DOWN, "Y-",
                                      UI_BTN_DEFAULT, jog_btn_cb);
    lv_obj_align(y_down, LV_ALIGN_BOTTOM_MID, 0, 0);

    /* Step size selector (1 / 10 / 50 mm) */
    lv_obj_t *step_row = ui_create_transparent_box(left_col, 166, 28);
    lv_obj_set_flex_flow(step_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(step_row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    for (int i = 0; i < 3; i++) {
        char label_buf[12];
        snprintf(label_buf, sizeof(label_buf), "%dmm", step_sizes[i]);
        step_btns[i] = ui_create_btn(step_row, 52, 26, label_buf, &deneb_font_12,
                                     UI_BTN_DEFAULT, step_select_cb,
                                     (void *)(intptr_t)i, NULL);
        lv_obj_set_style_bg_color(step_btns[i], lv_color_hex(UI_COLOR_SELECT_BG), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(step_btns[i], lv_color_hex(UI_COLOR_CYAN), LV_STATE_CHECKED);
        lv_obj_set_style_text_color(step_btns[i], lv_color_hex(UI_COLOR_TEXT), LV_STATE_CHECKED);
    }
    update_step_buttons();

    /* Right column: Z card + Bed card */
    lv_obj_t *right_col = ui_create_transparent_box(main_row, 134, 150);
    lv_obj_set_flex_flow(right_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(right_col, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *z_card = ui_create_card(right_col, 134, 82, 5);
    lv_obj_set_style_pad_hor(z_card, 7, 0);
    lv_obj_set_flex_flow(z_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(z_card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *z_title = lv_label_create(z_card);
    lv_label_set_text(z_title, locale_get("jog.z"));
    lv_obj_set_style_text_color(z_title, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_set_style_text_font(z_title, &deneb_font_12, 0);

    lv_obj_t *z_btn_row = ui_create_transparent_box(z_card, 118, 28);
    lv_obj_set_flex_flow(z_btn_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(z_btn_row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    create_jog_btn(z_btn_row, 56, 28, LV_SYMBOL_UP, "Z-", UI_BTN_DEFAULT, jog_btn_cb);
    create_jog_btn(z_btn_row, 56, 28, LV_SYMBOL_DOWN, "Z+", UI_BTN_DEFAULT, jog_btn_cb);

    ui_create_btn(z_card, 118, 24, locale_get("jog.z_home"), &deneb_font_12,
                  UI_BTN_COOL, home_z_btn_cb, NULL, NULL);

    lv_obj_t *bed_card = ui_create_card(right_col, 134, 62, 5);
    lv_obj_set_style_pad_hor(bed_card, 7, 0);
    lv_obj_set_flex_flow(bed_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(bed_card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *bed_title = lv_label_create(bed_card);
    lv_label_set_text(bed_title, locale_get("status.bed"));
    lv_obj_set_style_text_color(bed_title, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(bed_title, &deneb_font_12, 0);

    lv_obj_t *bed_btn_row = ui_create_transparent_box(bed_card, 118, 30);
    lv_obj_set_flex_flow(bed_btn_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bed_btn_row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    create_jog_btn(bed_btn_row, 56, 30, LV_SYMBOL_UP, NULL, UI_BTN_DEFAULT, bed_up_btn_cb);
    create_jog_btn(bed_btn_row, 56, 30, LV_SYMBOL_DOWN, NULL, UI_BTN_DEFAULT, bed_down_btn_cb);

    /* Status message */
    jog_status_label = lv_label_create(jog_screen);
    lv_label_set_text(jog_status_label, "");
    lv_obj_set_width(jog_status_label, 308);
    lv_label_set_long_mode(jog_status_label, LV_LABEL_LONG_MODE_SCROLL);
    lv_obj_set_style_text_align(jog_status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(jog_status_label, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_set_style_text_font(jog_status_label, &deneb_font_12, 0);

    /* Position display bar */
    lv_obj_t *pos_bar = ui_create_card(jog_screen, 308, 24, 3);
    lv_obj_set_style_pad_hor(pos_bar, 10, 0);

    x_pos_label = lv_label_create(pos_bar);
    lv_label_set_text(x_pos_label, "X:---");
    lv_obj_set_style_text_color(x_pos_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(x_pos_label, &deneb_font_12, 0);
    lv_obj_align(x_pos_label, LV_ALIGN_LEFT_MID, 0, 0);

    y_pos_label = lv_label_create(pos_bar);
    lv_label_set_text(y_pos_label, "Y:---");
    lv_obj_set_style_text_color(y_pos_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(y_pos_label, &deneb_font_12, 0);
    lv_obj_align(y_pos_label, LV_ALIGN_CENTER, 0, 0);

    z_pos_label = lv_label_create(pos_bar);
    lv_label_set_text(z_pos_label, "Z:---");
    lv_obj_set_style_text_color(z_pos_label, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_set_style_text_font(z_pos_label, &deneb_font_12, 0);
    lv_obj_align(z_pos_label, LV_ALIGN_RIGHT_MID, 0, 0);

    return jog_screen;
}

static void jog_destroy(void)
{
    jog_screen = NULL;
    x_pos_label = NULL;
    y_pos_label = NULL;
    z_pos_label = NULL;
    for (int i = 0; i < 3; i++)
        step_btns[i] = NULL;
    jog_status_label = NULL;
}

#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
static lv_obj_t *blocked_example(void)
{
    lv_obj_t *page = jog_create();
    motion_allowed();
    return page;
}

const screen_ops_t screen_jog_blocked_example = {
    .name = "menu.jog", .create = blocked_example, .destroy = jog_destroy,
    .show_back = true, .refresh = update_position, .refresh_period_ms = 250
};
#endif

const screen_ops_t screen_jog = {
    .name = "menu.jog",
    .create = jog_create,
    .destroy = jog_destroy,
    .show_back = true,
    .refresh = update_position,
    .refresh_period_ms = 250,
};
