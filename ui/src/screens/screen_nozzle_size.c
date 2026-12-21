/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Nozzle size setting. Shared with the print profile used for job comparison.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "lvgl.h"
#include "print_profile.h"
#include "settings_store.h"
#include "profile_review.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_obj_t *nozzle_screen = NULL;
static lv_obj_t *status_label = NULL;
static lv_obj_t *size_buttons[4] = {NULL, NULL, NULL, NULL};
static char selected_size[8] = "0.4";

static void load_selected_size(void)
{
    deneb_print_profile_read_loaded_nozzle_size(selected_size,
                                                sizeof(selected_size));
    deneb_print_profile_normalize_nozzle_size(selected_size, selected_size,
                                              sizeof(selected_size));
}

static void style_size_button(lv_obj_t *btn, int selected)
{
    ui_style_btn(btn, selected ? UI_BTN_SELECTED : UI_BTN_DEFAULT);
    if (!selected)
        lv_obj_set_style_bg_color(btn, lv_color_hex(UI_COLOR_CARD), 0);
}

static void update_button_highlights(void)
{
    for (size_t i = 0; i < deneb_print_profile_nozzle_choice_count(); i++) {
        const deneb_print_profile_nozzle_choice_t *choice =
            deneb_print_profile_nozzle_choice(i);
        if (size_buttons[i])
            style_size_button(size_buttons[i],
                              choice &&
                                  strcmp(selected_size, choice->size) == 0);
    }
}

static int save_size(const char *size)
{
#ifdef DENEB_IMAGE_BOOT
    char normalized[16], assignment[64];
    if (deneb_print_profile_normalize_nozzle_size(size, normalized, sizeof(normalized)) < 0)
        return -1;
    int n = snprintf(assignment, sizeof(assignment), DENEB_PROFILE_SECTION "nozzle_size=%s",
                     normalized);
    if (n < 0 || (size_t)n >= sizeof(assignment))
        return -1;
    return deneb_settings_save(DENEB_PROFILE_SECTION "nozzle_size", assignment);
#else
    char cmd[128];
    if (deneb_print_profile_format_set_nozzle_command(size, cmd,
                                                      sizeof(cmd)) < 0)
        return -1;
    return system(cmd);
#endif
}

static const char *pending_size; /* Immutable profile choice. */

static void apply_size(lv_event_t *e)
{
    (void)e;
    screen_mgr_pop();
    const char *size = pending_size;
    char previous[sizeof(selected_size)];
    snprintf(previous, sizeof(previous), "%s", selected_size);
    load_selected_size();
    if (strcmp(previous, selected_size)) {
        update_button_highlights();
        lv_label_set_text(status_label, locale_get("settings.save_failed"));
        return;
    }
    int result = save_size(size);
    if (result == 0) {
        snprintf(selected_size, sizeof(selected_size), "%s", size);
        update_button_highlights();
        lv_label_set_text(status_label,
                          deneb_print_profile_nozzle_label_from_size(size));
    } else {
        lv_label_set_text(status_label, locale_get(deneb_save_error_key(result)));
    }
}

static lv_obj_t *nozzle_review_create(void)
{
    return profile_review("settings.nozzle_size",
                          deneb_print_profile_nozzle_label_from_size(pending_size), apply_size);
}

static void size_cb(lv_event_t *e)
{
    static const screen_ops_t review = {
        .name = "confirm.title", .create = nozzle_review_create, .show_back = true
    };
    pending_size = lv_event_get_user_data(e);
    screen_mgr_push(&review);
}

static void make_btn(lv_obj_t *parent, size_t index)
{
    const deneb_print_profile_nozzle_choice_t *choice =
        deneb_print_profile_nozzle_choice(index);

    if (!choice)
        return;

    lv_obj_t *btn = ui_create_btn(parent, 146, 46, choice->label,
                                  &deneb_font_14, UI_BTN_DEFAULT, size_cb,
                                  (void *)choice->size, NULL);
    size_buttons[index] = btn;
    style_size_button(btn, strcmp(selected_size, choice->size) == 0);
}

static lv_obj_t *nozzle_layout(void)
{
    nozzle_screen = ui_create_screen(10, 10, false);
    lv_obj_set_flex_flow(nozzle_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(nozzle_screen, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *hint = lv_label_create(nozzle_screen);
    lv_label_set_text(hint, locale_get("settings.nozzle_size_hint"));
    lv_obj_set_width(hint, 300);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(hint, &deneb_font_12, 0);

    lv_obj_t *grid = ui_create_transparent_box(nozzle_screen, 300, 102);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_SPACE_BETWEEN);
    lv_obj_set_style_pad_gap(grid, 8, 0);

    for (size_t i = 0; i < deneb_print_profile_nozzle_choice_count(); i++)
        make_btn(grid, i);

    lv_obj_t *status_card = ui_create_card(nozzle_screen, 300, 32, 6);
    status_label = lv_label_create(status_card);
    lv_obj_set_width(status_label, 280);
    lv_label_set_text(status_label,
                      deneb_print_profile_nozzle_label_from_size(selected_size));
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_12, 0);
    lv_obj_center(status_label);

    return nozzle_screen;
}

static lv_obj_t *nozzle_create(void)
{
    load_selected_size();
    return nozzle_layout();
}

static void nozzle_destroy(void)
{
    nozzle_screen = NULL;
    status_label = NULL;
    for (size_t i = 0; i < sizeof(size_buttons) / sizeof(size_buttons[0]); i++)
        size_buttons[i] = NULL;
}

const screen_ops_t screen_nozzle_size = {
    .name = "settings.nozzle_size",
    .create = nozzle_create,
    .destroy = nozzle_destroy,
    .show_back = true,
};

#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
/* The catalog starts at the default size without consulting host UCI. */
static lv_obj_t *nozzle_example(void)
{
    strcpy(selected_size, DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_SIZE);
    return nozzle_layout();
}

static lv_obj_t *nozzle_confirm_example(void)
{
    return profile_review("settings.nozzle_size",
                          deneb_print_profile_nozzle_label_from_size("0.6"), NULL);
}

const screen_ops_t screen_nozzle_size_example = {
    .name = "settings.nozzle_size", .create = nozzle_example, .destroy = nozzle_destroy, .show_back = true
};
const screen_ops_t screen_nozzle_confirm_example = {
    .name = "confirm.title", .create = nozzle_confirm_example, .show_back = true
};
#endif
