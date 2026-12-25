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
#include "pending_job_dispatch.h"
#include "print_conflict_card.h"
#include "print_state_rules.h"

#include <string.h>

static deneb_pending_job_file_t shown;
static lv_obj_t *status_label;
static lv_obj_t *cancel_label;
static lv_obj_t *continue_button;
static bool expired;

int print_conflict_has_pending(void)
{
    return deneb_pending_job_file_has_conflict_default();
}

static void expire_prompt(void)
{
    expired = true;
    lv_obj_add_state(continue_button, LV_STATE_DISABLED);
    lv_label_set_text(cancel_label, locale_get("print_conflict.close"));
    lv_label_set_text(status_label, locale_get("print_conflict.expired"));
}

static void decision_cb(lv_event_t *e)
{
    if (expired) {
        screen_mgr_pop();
        return;
    }

    const char *instruction = lv_event_get_user_data(e);
    if (shown.invalid_changes && strcmp(instruction, DENEB_COMMAND_VERB_ABORT) != 0)
        return;
    int rc = backend_send_pending_instruction(&shown, instruction);
    if (rc == 0)
        screen_mgr_pop();
    else if (rc == DENEB_PENDING_CONFLICT_CLEANUP_FAILED || rc == DENEB_COMMAND_UNCONFIRMED) {
        expire_prompt();
        lv_label_set_text(status_label, locale_get(rc == DENEB_COMMAND_UNCONFIRMED ?
            "print_conflict.unconfirmed" : "print_conflict.cleanup_failed"));
    } else if (rc == DENEB_PENDING_CONFLICT_STALE)
        expire_prompt();
    else
        lv_label_set_text(status_label, locale_get("print_conflict.action_failed"));
}

static lv_obj_t *cell(lv_obj_t *parent, int width, const char *text, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_width(label, width);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(label, &deneb_font_12, 0);
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t *row(lv_obj_t *card, int height)
{
    lv_obj_t *line = ui_create_transparent_box(card, 280, height);
    lv_obj_set_style_pad_gap(line, 0, 0);
    lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(line, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return line;
}

static void show_change(lv_obj_t *card, const char *key, const deneb_pending_change_t *change)
{
    if (!change->required)
        return;

    const char *unknown = locale_get("material.current_unknown");
    lv_obj_t *line = row(card, 24);
    lv_obj_set_style_bg_color(line, lv_color_hex(UI_COLOR_CARD_ALT), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    cell(line, 68, locale_get(key), UI_COLOR_TEXT_DIM);
    cell(line, 100, change->loaded[0] ? change->loaded : unknown, UI_COLOR_TEXT);
    cell(line, 100, change->target[0] ? change->target : unknown, UI_COLOR_WARN);
}

lv_obj_t *print_conflict_card(lv_obj_t *screen, const char *name,
                              const deneb_pending_change_t *material,
                              const deneb_pending_change_t *nozzle,
                              lv_obj_t **status)
{
    lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(screen, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *card = ui_create_card(screen, 304, 192, 10);
    lv_obj_set_style_border_color(card, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_set_style_pad_gap(card, 0, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    cell(card, 280, name, UI_COLOR_TEXT);
    lv_obj_t *heading = row(card, 20);
    cell(heading, 68, LV_SYMBOL_WARNING, UI_COLOR_WARN);
    cell(heading, 100, locale_get("print_conflict.loaded"), UI_COLOR_TEXT_DIM);
    cell(heading, 100, locale_get("print_conflict.required"), UI_COLOR_WARN);
    show_change(card, "menu.material", material);
    show_change(card, "status.nozzle", nozzle);

    *status = cell(card, 280, "", UI_COLOR_WARN);
    /* Continue also confirms a selected material that nobody has loaded yet
     * as far as the printer knows. */
    if (material->required && !material->loaded[0]) {
        lv_label_set_long_mode(*status, LV_LABEL_LONG_MODE_WRAP);
        lv_label_set_text(*status, locale_get("print_conflict.check_loaded"));
    }
    return row(card, 38);
}

static lv_obj_t *render_prompt(void)
{
    deneb_pending_job_conflict_prompt_t prompt;
    deneb_pending_job_file_conflict_prompt(&shown, &prompt);
    expired = false;

    lv_obj_t *screen = ui_create_screen(8, 0, false);
    lv_obj_t *actions = print_conflict_card(screen, prompt.job_name, &prompt.material,
                                            &prompt.nozzle, &status_label);
    ui_create_btn(actions, 132, 38, locale_get("print_conflict.cancel"),
                  &deneb_font_12, UI_BTN_DEFAULT, decision_cb,
                  DENEB_COMMAND_VERB_ABORT, &cancel_label);
    continue_button = ui_create_btn(actions, 140, 38, locale_get("print_conflict.continue"),
                                    &deneb_font_12, UI_BTN_PRIMARY, decision_cb,
                                    DENEB_PRINT_REQ_PREPARE, NULL);
    if (!prompt.has_conflict)
        expire_prompt();
    else if (prompt.invalid_changes) {
        lv_obj_add_state(continue_button, LV_STATE_DISABLED);
        lv_label_set_text(status_label, locale_get("print_conflict.invalid"));
    }
    return screen;
}

static lv_obj_t *conflict_create(void)
{
    deneb_pending_job_file_load_default(&shown);
    return render_prompt();
}

static void conflict_destroy(void)
{
    status_label = NULL;
    cancel_label = NULL;
    continue_button = NULL;
    expired = false;
    deneb_pending_job_file_init(&shown);
}

const screen_ops_t screen_print_conflict = {
    .name = "print_conflict.title",
    .create = conflict_create,
    .destroy = conflict_destroy,
    .show_back = false,
};

#ifdef BACKEND_COMM_STUB
/* Keep real queued filenames out of the public screenshot catalog. */
static lv_obj_t *example_create(void)
{
    shown = (deneb_pending_job_file_t){
        .name = "Bracket.gcode",
        .material = { .loaded = "PLA", .target = "PETG", .required = 1 },
        .nozzle = { .loaded = "0.4 mm", .target = "0.6 mm", .required = 1 },
    };
    return render_prompt();
}

const screen_ops_t screen_print_conflict_example = {
    .name = "print_conflict.title",
    .create = example_create,
    .destroy = conflict_destroy,
};
#endif
