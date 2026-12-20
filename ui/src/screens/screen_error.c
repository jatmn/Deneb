/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Error / ER code display screen.
 * Shows error code, description, and recommended action.
 */

#include "screen_mgr.h"
#include "backend_comm.h"
#include "locale.h"
#include "ui_theme.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

static lv_obj_t *error_screen = NULL;
static lv_obj_t *er_code_label = NULL;
static lv_obj_t *er_desc_label = NULL;
static lv_obj_t *er_action_label = NULL;

static void dismiss_btn_cb(lv_event_t *e)
{
    (void)e;
    screen_mgr_pop();
}

/* Connect v1 stop markers and their UltiMaker 2+ Connect support codes.
 * Neither the service category nor the numerical stop ID is an ER code.
 * Match the native key and the beginning of a controller error, never a
 * mention buried in a file name, command or unrelated diagnostic. */
static const struct fault_reference {
    const char *key, *marker, *code, *advice;
} references[] = {
    {"thermal_fault", "EXTRUDER_MAXTEMP_ERROR:0", "ER201", "error.nozzle"},
    {"thermal_fault", "EXTRUDER_MINTEMP_ERROR:0", "ER201", "error.nozzle"},
    {"thermal_fault", "HEATER_ERROR:0", "ER202", "error.heater"},
    {"thermal_fault", "BED_MAXTEMP_ERROR", "ER203", "error.bed"},
    {"endstop_fault", "Z_ENDSTOP_ERROR", "ER204", "error.z"},
    {"endstop_fault", "XY_ENDSTOP_ERROR", "ER205", "error.xy"},
    {"marlin_fault", "POSITION_ERROR", "ER206", "error.position"},
    {"serial_fault", "SERIAL_INPUT_TIMEOUT", "ER207", "error.serial"},
    {"marlin_fault", "I2C_COMM_ERROR", "ER208", "error.electronics"},
    {"marlin_fault", "PCB INIT: POWERFAIL", "ER209", "error.electronics"},
    {"marlin_fault", "PCB INIT: HP output voltage", "ER209", "error.electronics"},
    {"marlin_fault", "PCB INIT: Voltage level", "ER209", "error.electronics"},
    {"marlin_fault", "PCB INIT: Unsupported board type", "ER209", "error.electronics"},
    {"marlin_fault", "POWERFAIL line did not signal good", "ER209", "error.electronics"},
    {"marlin_fault", "24V power check failed", "ER210", "error.power"},
    {"marlin_fault", "I2C_BED_COMM_ERROR", "ER211", "error.sensor_link"},
};

static const struct fault_reference *fault_reference(const char *key, const char *detail)
{
    if (strncmp(detail, "Error:", 6))
        return NULL;
    const char *message = detail + 6;
    message += strspn(message, " \t");
    for (size_t i = 0; i < sizeof(references) / sizeof(references[0]); ++i) {
        const struct fault_reference *ref = &references[i];
        size_t n = strlen(ref->marker);
        if (!strcmp(key, ref->key) && !strncmp(message, ref->marker, n) &&
            (!message[n] || strchr(": \t\r\n!", message[n])))
            return ref;
    }
    return NULL;
}

static const char *fault_help(const printer_state_t *s)
{
    if (!strcmp(s->error_key, "controller_unverified"))
        return "error.unverified";
    if (!strcmp(s->error_category, "thermal"))
        return "error.thermal";
    if (!strcmp(s->error_category, "motion"))
        return "error.motion";
    if (!strcmp(s->error_category, "serial"))
        return "error.serial";
    if (!strcmp(s->error_category, "storage"))
        return "error.storage";
    if (!strcmp(s->error_category, "command"))
        return "error.command";
    if (!strcmp(s->error_category, "firmware"))
        return "error.firmware";
    return "error.other";
}

static void show_report(const char *heading, const char *detail, const char *advice)
{
    /* Keep the operator's scroll position until the report changes. */
    const char *action = locale_get(advice);
    if (!strcmp(heading, lv_label_get_text(er_code_label)) &&
        !strcmp(detail, lv_label_get_text(er_desc_label)) &&
        !strcmp(action, lv_label_get_text(er_action_label)))
        return;
    lv_label_set_text(er_code_label, heading);
    lv_label_set_text(er_desc_label, detail);
    lv_label_set_text(er_action_label, action);
    lv_obj_scroll_to_y(lv_obj_get_parent(er_desc_label), 0, LV_ANIM_OFF);
}

static void refresh_fault(void)
{
    const printer_state_t *s = backend_get_state();
    if (!s->connected) {
        show_report(locale_get("status.lost"), "", "error.lost");
    } else if (!s->has_error) {
        show_report(locale_get("error.cleared"), "", "error.recheck");
    } else {
        const struct fault_reference *ref = fault_reference(s->error_key, s->error_detail);
        if (ref) {
            char heading[sizeof(s->error_key) + 7];
            snprintf(heading, sizeof(heading), "%s  %s", ref->code, ref->key);
            show_report(heading, s->error_detail, ref->advice);
        } else {
            const char *key = s->error_key[0] && strcmp(s->error_key, "none") ?
                              s->error_key : locale_get("status.error");
            show_report(key, s->error_detail, fault_help(s));
        }
    }
}

static lv_obj_t *error_create(void)
{
    error_screen = ui_create_screen(8, 0, false);
    lv_obj_set_flex_flow(error_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(error_screen, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *card = ui_create_card(error_screen, 304, 192, 10);
    lv_obj_set_style_border_color(card, lv_color_hex(UI_COLOR_DANGER), 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(card, 4, 0);

    /* Top severity row: danger icon pill + ER code */
    lv_obj_t *badge = lv_obj_create(card);
    lv_obj_set_size(badge, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_pad_hor(badge, 12, 0);
    lv_obj_set_style_pad_ver(badge, 0, 0);
    lv_obj_set_flex_flow(badge, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(badge, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(badge, 8, 0);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *icon = lv_label_create(badge);
    lv_label_set_text(icon, LV_SYMBOL_WARNING);
    lv_obj_set_style_text_color(icon, lv_color_hex(UI_COLOR_DANGER), 0);
    lv_obj_set_style_text_font(icon, &deneb_font_16, 0);

    er_code_label = lv_label_create(badge);
    lv_obj_set_style_max_width(er_code_label, 220, 0);
    lv_label_set_long_mode(er_code_label, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_label_set_text(er_code_label, "ER???");
    lv_obj_set_style_text_font(er_code_label, &deneb_font_16, 0);
    ui_style_badge(badge, er_code_label, UI_COLOR_DANGER_SOFT, UI_COLOR_DANGER);

    /* Keep dismissal visible even for a full controller report. */
    lv_obj_t *body = ui_create_transparent_box(card, 280, 1);
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(body, true);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);

    /* Keep the recommended action above even a full-length raw report. */
    er_action_label = lv_label_create(body);
    lv_label_set_text(er_action_label, "");
    lv_obj_set_style_text_color(er_action_label, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_set_style_text_font(er_action_label, &deneb_font_12, 0);
    lv_obj_set_width(er_action_label, 276);
    lv_label_set_long_mode(er_action_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(er_action_label, LV_TEXT_ALIGN_CENTER, 0);

    er_desc_label = lv_label_create(body);
    lv_label_set_text(er_desc_label, "");
    lv_obj_set_style_text_color(er_desc_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(er_desc_label, &deneb_font_12, 0);
    lv_obj_set_width(er_desc_label, 276);
    lv_label_set_long_mode(er_desc_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(er_desc_label, LV_TEXT_ALIGN_CENTER, 0);

    /* Dismiss button */
    ui_create_btn(card, 144, 34, locale_get("error.ok"), &deneb_font_14,
                  UI_BTN_DEFAULT, dismiss_btn_cb, NULL, NULL);

    return error_screen;
}

static void error_destroy(void)
{
    error_screen = NULL;
    er_code_label = NULL;
    er_desc_label = NULL;
    er_action_label = NULL;
}

const screen_ops_t screen_error = {
    .name = "error.title",
    .create = error_create,
    .destroy = error_destroy,
    .refresh = refresh_fault,
    .refresh_period_ms = 250,
    .show_back = false, /* Must dismiss via OK, not back */
};

#ifdef BACKEND_COMM_STUB
/* Keep the catalog independent of the live status timer. */
const screen_ops_t screen_error_example = {
    .name = "error.title", .create = error_create, .destroy = error_destroy,
};

void error_screen_show(const char *heading, const char *detail, const char *advice)
{
    show_report(heading, detail, advice);
}
#endif
