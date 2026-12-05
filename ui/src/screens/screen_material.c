/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Material screen - load/change workflow. LVGL v9.
 * Stock-driver command details are owned by common/print helpers.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "backend_comm.h"
#include "gcode_command.h"
#include "material_workflow.h"
#include "print_state_rules.h"
#include "ui_theme.h"
#include "lvgl.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static lv_obj_t *material_screen = NULL;
static lv_obj_t *workflow_screen = NULL;
static lv_obj_t *workflow_status_label = NULL;
static lv_obj_t *workflow_temp_label = NULL;
static lv_obj_t *workflow_target_label = NULL;
static lv_obj_t *workflow_slider = NULL;
static lv_obj_t *workflow_load_btn = NULL;
static lv_obj_t *workflow_unload_btn = NULL;
static lv_obj_t *workflow_stop_btn = NULL;
static lv_timer_t *workflow_timer = NULL;
static deneb_material_workflow_t workflow_state;
static uint64_t workflow_operation_id = 0;
static uint32_t workflow_operation_started;
static int workflow_cancelling = 0;
static int workflow_move_unconfirmed = 0;
static int workflow_stop_unconfirmed = 0;

extern const screen_ops_t screen_set_material;
extern const screen_ops_t screen_material_workflow;

static int material_backend_ready(void)
{
    return backend_is_ready();
}

static int material_motion_allowed(void)
{
    return backend_manual_action_allowed();
}

static int material_temp_ready(const printer_state_t *s)
{
    return s && deneb_print_material_move_ready(
                    s->nozzle_temp_cur,
                    (float)(workflow_state.target_sent ?
                                workflow_state.accepted_target_temp_c :
                                workflow_state.target_temp_c));
}

static void set_label_if_changed(lv_obj_t *label, const char *text)
{
    const char *current = lv_label_get_text(label);
    if (!current || strcmp(current, text) != 0)
        lv_label_set_text(label, text);
}

static void set_btn_enabled(lv_obj_t *btn, int enabled)
{
    if (!btn || lv_obj_has_state(btn, LV_STATE_DISABLED) == !enabled)
        return;

    if (enabled)
        lv_obj_remove_state(btn, LV_STATE_DISABLED);
    else
        lv_obj_add_state(btn, LV_STATE_DISABLED);
}

static void set_celsius_label(lv_obj_t *label, float temp)
{
    char text[16];
    snprintf(text, sizeof(text), "%.0f\u00b0C", temp);
    set_label_if_changed(label, text);
}

static const char *workflow_status_locale_key(
    deneb_material_workflow_status_t status)
{
    switch (status) {
        case DENEB_MATERIAL_WORKFLOW_STATUS_BUSY:
            return "material.busy";
        case DENEB_MATERIAL_WORKFLOW_STATUS_MOVING:
            return "material.moving";
        case DENEB_MATERIAL_WORKFLOW_STATUS_SET_TARGET:
            return "material.set_target";
        case DENEB_MATERIAL_WORKFLOW_STATUS_COOLING:
            return "material.cooling";
        case DENEB_MATERIAL_WORKFLOW_STATUS_TARGET_TOO_LOW:
            return "material.target_too_low";
        case DENEB_MATERIAL_WORKFLOW_STATUS_READY_TO_MOVE:
            return "material.ready_to_move";
        case DENEB_MATERIAL_WORKFLOW_STATUS_HEATING:
        default:
            return "material.heating";
    }
}

static void workflow_update(void)
{
    const printer_state_t *s = backend_get_state();
    int backend_ready = material_backend_ready();
    int motion_allowed = material_motion_allowed();
    int ready = material_temp_ready(s);

    if (workflow_state.moving) {
        deneb_manual_state_t result = deneb_status_state_manual_result(
            s, workflow_operation_id, lv_tick_get() - workflow_operation_started);
        if (result == DENEB_MANUAL_COMPLETE) {
            /* A Stop that lost the race to completion was rejected, so its
             * heater cleanup never ran. Keep the accepted target: Stop retry
             * and exit cooldown still own it. */
            if (workflow_cancelling)
                workflow_stop_unconfirmed = 1;
            deneb_material_workflow_complete_move(&workflow_state);
            workflow_operation_id = 0;
            workflow_cancelling = 0;
        } else if (result == DENEB_MANUAL_CANCELLED || result == DENEB_MANUAL_ERROR) {
            /* Only a confirmed cancellation ran the backend heater cleanup.
             * A backend error retires the move, not the accepted target:
             * Stop and exit cooldown still own it. */
            int owned_target = result == DENEB_MANUAL_ERROR && workflow_state.target_sent ?
                                   workflow_state.accepted_target_temp_c : 0;
            if (result == DENEB_MANUAL_CANCELLED)
                workflow_stop_unconfirmed = 0;
            else
                workflow_move_unconfirmed = 1;
            deneb_material_workflow_cancel(&workflow_state);
            deneb_material_workflow_finalize(&workflow_state);
            deneb_material_workflow_prepare(&workflow_state, DENEB_MATERIAL_WORKFLOW_OP_CHANGE);
            deneb_material_workflow_set_target(&workflow_state, owned_target, owned_target > 0);
            workflow_operation_id = 0;
            workflow_cancelling = 0;
        }
    }

    if (workflow_temp_label && s)
        set_celsius_label(workflow_temp_label, s->nozzle_temp_cur);

    if (workflow_target_label) {
        char target_text[16];
        snprintf(target_text, sizeof(target_text), "%d\u00b0C",
                 workflow_state.target_temp_c);
        set_label_if_changed(workflow_target_label, target_text);
    }

    if (workflow_status_label)
        set_label_if_changed(
            workflow_status_label,
            locale_get(workflow_stop_unconfirmed ? "material.stop_unconfirmed" :
                       workflow_move_unconfirmed ? "material.move_unconfirmed" :
                       workflow_status_locale_key(
                deneb_material_workflow_status_for_state(
                    &workflow_state, backend_ready, ready))));

    set_btn_enabled(workflow_load_btn,
                    motion_allowed && ready && !workflow_state.moving);
    set_btn_enabled(workflow_unload_btn,
                    motion_allowed && ready && !workflow_state.moving);
    set_btn_enabled(workflow_stop_btn,
                    backend_ready &&
                    (workflow_state.moving || workflow_state.target_sent));
}

static void workflow_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    workflow_update();
}

static void send_material_target(void)
{
    char gcode[32];
    if (deneb_gcode_format_nozzle_target((float)workflow_state.target_temp_c, gcode,
                                         sizeof(gcode)) == 0 &&
        backend_send_gcode(gcode) == 0)
        deneb_material_workflow_set_target(&workflow_state,
                                           workflow_state.target_temp_c, 1);
}

static void workflow_slider_cb(lv_event_t *e)
{
    deneb_material_workflow_edit_target(&workflow_state,
                                        lv_slider_get_value(lv_event_get_target(e)));
    workflow_update();
}

static void workflow_set_temp_cb(lv_event_t *e)
{
    (void)e;

    /* Intentionally allow setting a target nozzle temperature during active
     * print flow; only actual filament motion is blocked while printing.
     */
    if (!material_backend_ready()) {
        workflow_update();
        return;
    }

    send_material_target();
    workflow_update();
}

static void workflow_send_move(deneb_material_workflow_op_t op)
{
    const printer_state_t *s = backend_get_state();
    deneb_gcode_material_move_sequence_t seq;
    if (workflow_state.moving || !material_motion_allowed() || !material_temp_ready(s)) {
        workflow_update();
        return;
    }

    uint64_t operation = 0;
    if (deneb_gcode_build_material_move_sequence(
            op == DENEB_MATERIAL_WORKFLOW_OP_UNLOAD, &seq) == 0 &&
        backend_send_gcodes(seq.lines, 2) == 0)
        operation = backend_get_last_operation();
    workflow_move_unconfirmed = operation == 0;
    workflow_stop_unconfirmed = 0;
    if (!workflow_move_unconfirmed) {
        deneb_material_workflow_begin_move(&workflow_state, op);
        workflow_operation_id = operation;
        workflow_operation_started = lv_tick_get();
        workflow_cancelling = 0;
    }
    workflow_update();
}

static void workflow_load_cb(lv_event_t *e)
{
    (void)e;
    workflow_send_move(DENEB_MATERIAL_WORKFLOW_OP_LOAD);
}

static void workflow_unload_cb(lv_event_t *e)
{
    (void)e;
    workflow_send_move(DENEB_MATERIAL_WORKFLOW_OP_UNLOAD);
}

static void workflow_cooldown_nozzle(int update_ui)
{
    deneb_material_workflow_stop_plan_t plan;

    if (deneb_material_workflow_stop_plan(0, &plan) == 0 &&
        backend_send_gcode(plan.cooldown_gcode) == 0)
        deneb_material_workflow_set_target(&workflow_state, 0, 0);
    if (update_ui && workflow_slider)
        lv_slider_set_value(workflow_slider, workflow_state.target_temp_c, LV_ANIM_ON);
    if (update_ui)
        workflow_update();
}

static void workflow_stop_material(int update_ui)
{
    deneb_material_workflow_stop_plan_t plan;
    int cooldown_sent = 0;

    if (workflow_state.moving) {
        if (!workflow_cancelling || workflow_stop_unconfirmed) {
            workflow_stop_unconfirmed = backend_cancel_manual(workflow_operation_id) != 0;
            workflow_cancelling = 1;
        }
        if (update_ui)
            workflow_update();
        return;
    }

    if (deneb_material_workflow_stop_plan(workflow_state.moving, &plan) == 0) {
        if (plan.stop_gcode)
            backend_send_gcode(plan.stop_gcode);
        cooldown_sent = backend_send_gcode(plan.cooldown_gcode) == 0;
    }
    if (cooldown_sent) {
        workflow_stop_unconfirmed = 0;
        deneb_material_workflow_set_target(&workflow_state, 0, 0);
        if (workflow_state.state != DENEB_MATERIAL_WORKFLOW_STATE_CANCELLED)
            deneb_material_workflow_cancel(&workflow_state);
        deneb_material_workflow_finalize(&workflow_state);
        deneb_material_workflow_prepare(&workflow_state,
                                        DENEB_MATERIAL_WORKFLOW_OP_CHANGE);
        deneb_material_workflow_set_target(&workflow_state, 0, 0);
        workflow_operation_id = 0;
    }
    if (update_ui && workflow_slider)
        lv_slider_set_value(workflow_slider, workflow_state.target_temp_c, LV_ANIM_ON);
    if (update_ui)
        workflow_update();
}

static void workflow_stop_cb(lv_event_t *e)
{
    (void)e;
    workflow_stop_material(1);
}

static void load_change_btn_cb(lv_event_t *e)
{
    (void)e;
    screen_mgr_push(&screen_material_workflow);
}

static void set_material_btn_cb(lv_event_t *e)
{
    (void)e;
    screen_mgr_push(&screen_set_material);
}

static lv_obj_t *material_create(void)
{
    material_screen = ui_create_screen(8, 8, true);
    lv_obj_set_flex_flow(material_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(material_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *info_card = ui_create_card(material_screen, 300, LV_SIZE_CONTENT, 10);

    lv_obj_t *info_label = lv_label_create(info_card);
    lv_label_set_text(info_label, locale_get("material.insert_material"));
    lv_obj_set_style_text_color(info_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(info_label, &deneb_font_14, 0);
    lv_obj_set_width(info_label, 276);
    lv_label_set_long_mode(info_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(info_label, LV_TEXT_ALIGN_LEFT, 0);

    ui_create_list_row(material_screen, 300, 42, LV_SYMBOL_LOOP, UI_COLOR_CYAN,
                       locale_get("material.load_change"), &deneb_font_14,
                       true, false, load_change_btn_cb, NULL);
    ui_create_list_row(material_screen, 300, 42, LV_SYMBOL_LIST, UI_COLOR_CYAN,
                       locale_get("material.set"), &deneb_font_14,
                       true, false, set_material_btn_cb, NULL);

    return material_screen;
}

static void material_destroy(void)
{
    material_screen = NULL;
}

const screen_ops_t screen_material = {
    .name = "menu.material",
    .create = material_create,
    .destroy = material_destroy,
    .show_back = true,
};

static lv_obj_t *material_workflow_create(void)
{
    deneb_material_workflow_init(&workflow_state);
    deneb_material_workflow_prepare(&workflow_state,
                                    DENEB_MATERIAL_WORKFLOW_OP_CHANGE);
    workflow_operation_id = 0;
    workflow_move_unconfirmed = 0;
    workflow_stop_unconfirmed = 0;

    workflow_screen = ui_create_screen(8, 8, false);
    lv_obj_set_flex_flow(workflow_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(workflow_screen, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *panel = ui_create_card(workflow_screen, 304, 82, 8);
    lv_obj_set_style_pad_hor(panel, 9, 0);

    lv_obj_t *nozzle_lbl = lv_label_create(panel);
    lv_label_set_text(nozzle_lbl, locale_get("temp.nozzle"));
    lv_obj_set_style_text_color(nozzle_lbl, lv_color_hex(UI_COLOR_GOLD), 0);
    lv_obj_set_style_text_font(nozzle_lbl, &deneb_font_12, 0);
    lv_obj_align(nozzle_lbl, LV_ALIGN_TOP_LEFT, 0, 1);

    lv_obj_t *nums = ui_create_transparent_box(panel, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(nums, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(nums, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(nums, 6, 0);
    lv_obj_align(nums, LV_ALIGN_TOP_RIGHT, 0, -1);

    workflow_temp_label = lv_label_create(nums);
    lv_label_set_text(workflow_temp_label, "---\u00b0C");
    lv_obj_set_style_text_color(workflow_temp_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(workflow_temp_label, &deneb_font_14, 0);

    lv_obj_t *sep_lbl = lv_label_create(nums);
    lv_label_set_text(sep_lbl, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(sep_lbl, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(sep_lbl, &deneb_font_12, 0);

    workflow_target_label = lv_label_create(nums);
    lv_label_set_text_fmt(workflow_target_label, "%d\u00b0C",
                          workflow_state.target_temp_c);
    lv_obj_set_style_text_color(workflow_target_label, lv_color_hex(UI_COLOR_GOLD), 0);
    lv_obj_set_style_text_font(workflow_target_label, &deneb_font_14, 0);

    workflow_slider = lv_slider_create(panel);
    lv_obj_set_size(workflow_slider, 206, 10);
    lv_obj_align(workflow_slider, LV_ALIGN_BOTTOM_LEFT, 6, -9);
    lv_slider_set_range(workflow_slider, 0,
                        (int)DENEB_GCODE_MAX_NOZZLE_TEMP_C);
    lv_slider_set_value(workflow_slider, workflow_state.target_temp_c,
                        LV_ANIM_OFF);
    ui_style_slider(workflow_slider, UI_COLOR_GOLD);
    lv_obj_add_event_cb(workflow_slider, workflow_slider_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *set_btn = ui_create_btn(panel, 58, 28, locale_get("temp.set"),
                                      &deneb_font_12, UI_BTN_PRIMARY,
                                      workflow_set_temp_cb, NULL, NULL);
    lv_obj_align(set_btn, LV_ALIGN_BOTTOM_RIGHT, 0, -1);

    lv_obj_t *status_card = ui_create_card(workflow_screen, 304, 48, 6);
    workflow_status_label = lv_label_create(status_card);
    lv_label_set_text(workflow_status_label, "");
    lv_obj_set_width(workflow_status_label, 286);
    lv_label_set_long_mode(workflow_status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(workflow_status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(workflow_status_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(workflow_status_label, &deneb_font_12, 0);
    lv_obj_center(workflow_status_label);

    lv_obj_t *actions = ui_create_transparent_box(workflow_screen, 304, 38);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    workflow_load_btn = ui_create_btn(actions, 96, 36,
                                      locale_get("material.load_short"),
                                      &deneb_font_12, UI_BTN_SUCCESS,
                                      workflow_load_cb, NULL, NULL);
    workflow_unload_btn = ui_create_btn(actions, 96, 36,
                                        locale_get("material.unload_short"),
                                        &deneb_font_12, UI_BTN_WARN,
                                        workflow_unload_cb, NULL, NULL);
    workflow_stop_btn = ui_create_btn(actions, 96, 36,
                                      locale_get("material.stop"),
                                      &deneb_font_12, UI_BTN_DANGER,
                                      workflow_stop_cb, NULL, NULL);

    workflow_update();
    workflow_timer = lv_timer_create(workflow_timer_cb, 500, NULL);

    return workflow_screen;
}

static void material_workflow_destroy(void)
{
    if (workflow_state.moving)
        workflow_stop_material(0);
    /* An unconfirmed Stop carried no heater cleanup, and this screen is the
     * last owner of its accepted target. */
    if (workflow_state.target_sent &&
        (!workflow_state.moving || workflow_stop_unconfirmed))
        workflow_cooldown_nozzle(0);

    if (workflow_timer) {
        lv_timer_delete(workflow_timer);
        workflow_timer = NULL;
    }

    workflow_screen = NULL;
    workflow_status_label = NULL;
    workflow_temp_label = NULL;
    workflow_target_label = NULL;
    workflow_slider = NULL;
    workflow_load_btn = NULL;
    workflow_unload_btn = NULL;
    workflow_stop_btn = NULL;
}

const screen_ops_t screen_material_workflow = {
    .name = "material.change",
    .create = material_workflow_create,
    .destroy = material_workflow_destroy,
    .show_back = true,
};
