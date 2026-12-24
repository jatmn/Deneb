/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Build plate leveling guided workflow using Deneb-owned native macro files.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "backend_comm.h"
#include "command_format.h"
#include "buildplate_level.h"
#include "ui_theme.h"
#include "lvgl.h"
#include <stdint.h>

static lv_obj_t *level_screen = NULL;
static lv_obj_t *status_label = NULL;
static lv_obj_t *next_btn = NULL;
static lv_obj_t *next_btn_label = NULL;
static lv_obj_t *cancel_btn = NULL;
static lv_obj_t *level_step_nodes[5] = {NULL, NULL, NULL, NULL, NULL};
static lv_timer_t *level_macro_timer = NULL;
static deneb_buildplate_level_workflow_t level_workflow;
static int level_macro_running = 0;
static uint64_t level_operation_id = 0;
static uint64_t level_previous_id;
static uint32_t level_operation_started;
static int level_macro_rc = 0;
static int level_macro_cancelled = 0;
static int level_cancel_unconfirmed = 0;

static int level_backend_ready(void)
{
    const printer_state_t *state = backend_get_state();
    return state && !state->plate_id && backend_is_ready() && backend_manual_action_allowed();
}

static const char *level_step_locale_key(deneb_buildplate_level_step_t step)
{
    switch (step) {
        case DENEB_BUILDPLATE_LEVEL_STEP_1:
            return "level.step1";
        case DENEB_BUILDPLATE_LEVEL_STEP_2:
            return "level.step2";
        case DENEB_BUILDPLATE_LEVEL_STEP_3:
            return "level.step3";
        case DENEB_BUILDPLATE_LEVEL_STEP_4:
            return "level.step4";
        case DENEB_BUILDPLATE_LEVEL_STEP_FINISH:
        default:
            return "level.finish";
    }
}

/* What to do once the nozzle stands at a point. */
static const char *level_adjust_locale_key(deneb_buildplate_level_step_t step)
{
    switch (step) {
        case DENEB_BUILDPLATE_LEVEL_STEP_2:
            return "level.adjust_right";
        case DENEB_BUILDPLATE_LEVEL_STEP_3:
            return "level.adjust_left";
        case DENEB_BUILDPLATE_LEVEL_STEP_4:
            return "level.check_back";
        case DENEB_BUILDPLATE_LEVEL_STEP_1:
        default:
            return "level.adjust_back";
    }
}

static const char *level_status_text(void)
{
    const printer_state_t *state = backend_get_state();
    if (!level_workflow.moving && state && state->plate_id && backend_is_ready())
        return locale_get("level.plate");
    if (level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_CANCELLED &&
        level_macro_rc != 0)
        return locale_get("level.failed");
    if (!backend_is_ready())
        return locale_get("level.busy");
    switch (level_workflow.state) {
        case DENEB_BUILDPLATE_LEVEL_STATE_MOVING:
            if (level_macro_cancelled)
                return locale_get(level_cancel_unconfirmed ? "level.cancel_unconfirmed" :
                                                             "level.cancelling");
            return locale_get("level.moving");
        case DENEB_BUILDPLATE_LEVEL_STATE_AT_TARGET:
            return locale_get(level_adjust_locale_key(level_workflow.current_step));
        case DENEB_BUILDPLATE_LEVEL_STATE_FINAL:
            return locale_get("level.done");
        case DENEB_BUILDPLATE_LEVEL_STATE_CANCELLED:
            return locale_get("level.cancelled");
        case DENEB_BUILDPLATE_LEVEL_STATE_PREPARED:
        case DENEB_BUILDPLATE_LEVEL_STATE_NONE:
        default:
            return locale_get("level.message");
    }
}

static void set_btn_enabled(lv_obj_t *btn, int enabled)
{
    if (!btn)
        return;
    if (enabled)
        lv_obj_remove_state(btn, LV_STATE_DISABLED);
    else
        lv_obj_add_state(btn, LV_STATE_DISABLED);
}

static void level_update_step_nodes(void)
{
    int completed = (int)level_workflow.step_count;
    int active_idx = -1;

    if (level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_FINAL) {
        completed = 5;
    } else if (level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_MOVING ||
               level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_AT_TARGET ||
               level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_PREPARED) {
        active_idx = completed;
        if (active_idx > 4)
            active_idx = 4;
    }

    for (int i = 0; i < 5; i++) {
        if (!level_step_nodes[i])
            continue;
        if (i < completed)
            lv_obj_add_state(level_step_nodes[i], LV_STATE_CHECKED);
        else
            lv_obj_remove_state(level_step_nodes[i], LV_STATE_CHECKED);

        if (i == active_idx)
            lv_obj_add_state(level_step_nodes[i], LV_STATE_USER_1);
        else
            lv_obj_remove_state(level_step_nodes[i], LV_STATE_USER_1);
    }
}

/* Losing the completed point must not turn a tap on Next into a fresh
 * homing command. Drop that tap and offer Step 1 separately. */
static int level_point_lost(void)
{
    if (level_workflow.state != DENEB_BUILDPLATE_LEVEL_STATE_AT_TARGET)
        return 0;
    const printer_state_t *state = backend_get_state();
    bool same_point = level_backend_ready() && level_previous_id &&
                      state->manual_id == level_previous_id;
    if (same_point && state->manual_state == DENEB_MANUAL_COMPLETE)
        return 0;
    /* A drained point that expired did not fail its move. */
    level_macro_rc = same_point && state->manual_state == DENEB_MANUAL_CANCELLED ? 0 : -1;
    level_previous_id = 0;
    deneb_buildplate_level_workflow_cancel(&level_workflow);
    return 1;
}

static void level_update(void)
{
    /* Do not repurpose a pressed Next button. Its click handler checks
     * the original operation before advancing. */
    if (!next_btn || !lv_obj_has_state(next_btn, LV_STATE_PRESSED))
        level_point_lost();
    deneb_buildplate_level_step_t next;
    int can_run_next;
    can_run_next = level_backend_ready() && !level_workflow.moving &&
        !level_macro_running;
    if (level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_PREPARED ||
        level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_AT_TARGET) {
        can_run_next = can_run_next &&
            deneb_buildplate_level_workflow_next_step(&level_workflow,
                                                     &next) == 0;
        if (next_btn_label && can_run_next)
            lv_label_set_text(next_btn_label,
                              locale_get(level_step_locale_key(next)));
    } else if (level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_NONE ||
               level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_FINAL ||
               level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_CANCELLED) {
        if (next_btn_label)
            lv_label_set_text(next_btn_label, locale_get("level.step1"));
    } else {
        can_run_next = 0;
    }

    if (status_label)
        lv_label_set_text(status_label, level_status_text());

    level_update_step_nodes();
    set_btn_enabled(next_btn, can_run_next);
    set_btn_enabled(cancel_btn,
                    (level_workflow.state ==
                         DENEB_BUILDPLATE_LEVEL_STATE_PREPARED ||
                     level_workflow.state ==
                         DENEB_BUILDPLATE_LEVEL_STATE_AT_TARGET ||
                     level_workflow.state ==
                         DENEB_BUILDPLATE_LEVEL_STATE_MOVING) &&
                    (!level_macro_cancelled || level_cancel_unconfirmed));
}


static int level_prepare_if_needed(void)
{
    if (level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_NONE ||
        level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_FINAL ||
        level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_CANCELLED)
        return deneb_buildplate_level_workflow_prepare(&level_workflow);
    return 0;
}

static void level_finish_move(int rc)
{
    level_macro_rc = rc;
    level_macro_running = 0;
    level_previous_id = !level_macro_cancelled && !rc ? level_operation_id : 0;
    level_operation_id = 0;
    if (level_macro_timer) {
        lv_timer_delete(level_macro_timer);
        level_macro_timer = NULL;
    }
    if (level_macro_cancelled || level_macro_rc != 0)
        deneb_buildplate_level_workflow_cancel(&level_workflow);
    else
        deneb_buildplate_level_workflow_complete_move(&level_workflow);
    level_macro_cancelled = 0;
    level_cancel_unconfirmed = 0;
    level_update();
}

static void level_macro_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    deneb_manual_state_t result = deneb_status_state_manual_result(
        backend_get_state(), level_operation_id, lv_tick_get() - level_operation_started);
    if (result == DENEB_MANUAL_RUNNING || result == DENEB_MANUAL_CANCELLING) {
        level_update();
        return;
    }
    level_finish_move(result == DENEB_MANUAL_COMPLETE ||
                      (level_macro_cancelled && result == DENEB_MANUAL_CANCELLED) ? 0 : -1);
}

static void level_next_cb(lv_event_t *e)
{
    deneb_buildplate_level_step_t next;
    int transition_rc;

    (void)e;
    if (level_point_lost() || !level_backend_ready() || level_macro_running) {
        level_update();
        return;
    }
    if (level_prepare_if_needed() != 0 ||
        deneb_buildplate_level_workflow_next_step(&level_workflow,
                                                 &next) != 0) {
        level_update();
        return;
    }

    if (level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_PREPARED)
        transition_rc = deneb_buildplate_level_workflow_start(&level_workflow);
    else
        transition_rc = deneb_buildplate_level_workflow_advance(&level_workflow,
                                                               next);
    if (transition_rc != 0) {
        level_update();
        return;
    }

    /* Do not admit work unless we can observe its outcome. */
    level_macro_timer = lv_timer_create(level_macro_timer_cb, 100, NULL);
    if (!level_macro_timer) {
        level_finish_move(-1);
        return;
    }
    char payload[128];
    level_operation_id = backend_new_manual_request();
    uint64_t previous = next == DENEB_BUILDPLATE_LEVEL_STEP_1 ? 0 : level_previous_id;
    if (deneb_buildplate_level_payload(next, previous, level_operation_id,
                                        payload, sizeof(payload))) {
        level_finish_move(-1);
        return;
    }
    /* A lost admission reply still leaves an operation we can stop by ID. */
    level_macro_rc = backend_send_command(DENEB_COMMAND_VERB_MACRO, payload);
    if (level_macro_rc == DENEB_COMMAND_UNCONFIRMED)
        level_macro_rc = 0;
    level_operation_started = lv_tick_get();
    level_macro_cancelled = 0;
    level_cancel_unconfirmed = 0;
    if (level_macro_rc != 0 || level_operation_id == 0) {
        level_finish_move(-1);
        return;
    }
    level_macro_running = 1;
    level_update();
}

static void level_cancel_cb(lv_event_t *e)
{
    (void)e;
    if (level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_MOVING) {
        /* A failed Cancel RPC is not evidence that the move ended: keep the
         * token, keep observing it and allow a scoped retry. The wizard does
         * not advance once cancellation was requested. */
        if (!level_macro_cancelled || level_cancel_unconfirmed)
            level_cancel_unconfirmed = backend_cancel_manual(level_operation_id) != 0;
        level_macro_cancelled = 1;
        level_update();
        return;
    }
    /* A drained step has no motion left to cancel. Retire its continuation
     * in the service too. A lost reply cannot restore it in this wizard. */
    if (level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_AT_TARGET && level_previous_id)
        backend_cancel_manual(level_previous_id);
    level_previous_id = 0;
    deneb_buildplate_level_workflow_cancel(&level_workflow);
    level_update();
}

static lv_obj_t *level_create_step_node(lv_obj_t *parent, const char *text)
{
    lv_obj_t *node = lv_obj_create(parent);
    lv_obj_set_size(node, 30, 30);
    lv_obj_set_style_bg_color(node, lv_color_hex(UI_COLOR_CARD_ALT), 0);
    lv_obj_set_style_bg_opa(node, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(node, lv_color_hex(UI_COLOR_BORDER), 0);
    lv_obj_set_style_border_width(node, 1, 0);
    lv_obj_set_style_text_color(node, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_radius(node, 15, 0);
    lv_obj_set_style_pad_all(node, 0, 0);
    lv_obj_remove_flag(node, LV_OBJ_FLAG_SCROLLABLE);

    /* Active step (USER_1) */
    lv_obj_set_style_bg_color(node, lv_color_hex(UI_COLOR_PRIMARY), LV_STATE_USER_1);
    lv_obj_set_style_border_color(node, lv_color_hex(UI_COLOR_PRIMARY_BDR), LV_STATE_USER_1);
    lv_obj_set_style_text_color(node, lv_color_hex(UI_COLOR_TEXT_ON_ACCENT), LV_STATE_USER_1);

    /* Completed step (CHECKED) */
    lv_obj_set_style_bg_color(node, lv_color_hex(UI_COLOR_OK_SOFT), LV_STATE_CHECKED);
    lv_obj_set_style_border_color(node, lv_color_hex(UI_COLOR_OK), LV_STATE_CHECKED);
    lv_obj_set_style_text_color(node, lv_color_hex(UI_COLOR_OK), LV_STATE_CHECKED);

    lv_obj_t *lbl = lv_label_create(node);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, &deneb_font_12, 0);
    lv_obj_center(lbl);
    return node;
}

static lv_obj_t *level_create(void)
{
    if (level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_NONE) {
        deneb_buildplate_level_workflow_init(&level_workflow);
        deneb_buildplate_level_workflow_prepare(&level_workflow);
    }

    level_screen = ui_create_screen(8, 10, false);
    lv_obj_set_flex_flow(level_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(level_screen, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* 5-step visual progress bar */
    lv_obj_t *steps_card = ui_create_card(level_screen, 304, 48, 8);
    lv_obj_set_flex_flow(steps_card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(steps_card, LV_FLEX_ALIGN_SPACE_EVENLY,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    static const char *const step_labels[5] = {"1", "2", "3", "4", LV_SYMBOL_OK};
    for (int i = 0; i < 5; i++)
        level_step_nodes[i] = level_create_step_node(steps_card, step_labels[i]);

    /* Instruction / status card */
    lv_obj_t *info_card = ui_create_card(level_screen, 304, 82, 10);

    status_label = lv_label_create(info_card);
    lv_label_set_text(status_label, locale_get("level.message"));
    lv_obj_set_width(status_label, 276);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_14, 0);
    lv_obj_center(status_label);

    /* Primary Next + Cancel actions */
    lv_obj_t *actions = ui_create_transparent_box(level_screen, 304, 40);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    next_btn = ui_create_btn(actions, 178, 38, locale_get("level.step1"),
                             &deneb_font_12, UI_BTN_PRIMARY, level_next_cb,
                             NULL, &next_btn_label);

    cancel_btn = ui_create_btn(actions, 118, 38, locale_get("print.cancel"),
                               &deneb_font_12, UI_BTN_DANGER, level_cancel_cb,
                               NULL, NULL);

    level_update();

    return level_screen;
}

static void level_destroy(void)
{
    level_screen = NULL;
    status_label = NULL;
    next_btn = NULL;
    next_btn_label = NULL;
    cancel_btn = NULL;
    for (int i = 0; i < 5; i++)
        level_step_nodes[i] = NULL;
    if (level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_AT_TARGET ||
        (level_macro_running && (!level_macro_cancelled || level_cancel_unconfirmed)))
        level_cancel_cb(NULL);
}

#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
/* The nozzle stands at the front right wheel. */
static lv_obj_t *level_wheel_example(void)
{
    backend_example_state(&(printer_state_t){
        .connected = true, .manual_id = 1, .manual_state = DENEB_MANUAL_COMPLETE});
    deneb_buildplate_level_workflow_init(&level_workflow);
    deneb_buildplate_level_workflow_prepare(&level_workflow);
    deneb_buildplate_level_workflow_start(&level_workflow);
    deneb_buildplate_level_workflow_complete_move(&level_workflow);
    deneb_buildplate_level_workflow_advance(&level_workflow, DENEB_BUILDPLATE_LEVEL_STEP_2);
    deneb_buildplate_level_workflow_complete_move(&level_workflow);
    level_previous_id = 1;
    return level_create();
}

static void level_wheel_example_destroy(void)
{
    level_previous_id = 0;
    deneb_buildplate_level_workflow_init(&level_workflow);
    level_destroy();
}

const screen_ops_t screen_level_wheel_example = {
    .name = "maintenance.level_buildplate", .create = level_wheel_example,
    .destroy = level_wheel_example_destroy, .show_back = true
};
#endif

const screen_ops_t screen_level = {
    .name = "maintenance.level_buildplate",
    .create = level_create,
    .destroy = level_destroy,
    .show_back = true,
    .refresh = level_update,
    .refresh_period_ms = 500,
};
