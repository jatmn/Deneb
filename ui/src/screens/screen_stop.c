/* SPDX-License-Identifier: MPL-2.0 */
/* The question before Stop ends a job. The job goes on while it is open.
 * Both Stop buttons sit at the right, so the safe answer does too. */
#include "locale.h"
#include "print_controls.h"
#include "screen_mgr.h"
#include "ui_theme.h"

static lv_obj_t *stop_button;

static void refresh(void)
{
    lv_obj_set_state(stop_button, LV_STATE_DISABLED,
                     print_controls_stop_question() != STOP_QUESTION_ASK);
}

static void stop_cb(lv_event_t *event)
{
    (void)event;
    if (print_controls_stop_confirmed())
        screen_mgr_pop();
    else
        refresh();
}

static void back_cb(lv_event_t *event)
{
    (void)event;
    screen_mgr_pop();
}

static lv_obj_t *text(lv_obj_t *parent, const char *value, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_width(label, 276);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(label, &deneb_font_14, 0);
    lv_label_set_text(label, value);
    return label;
}

static lv_obj_t *create(void)
{
    lv_obj_t *page = ui_create_screen(8, 0, false);
    lv_obj_t *card = ui_create_card(page, 304, 134, 10);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_EVENLY,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    const printer_state_t *s = backend_get_state();
    lv_obj_t *name = text(card, s ? s->filename : "", UI_COLOR_CYAN);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(name, lv_font_get_line_height(&deneb_font_14));
    text(card, locale_get("stop.message"), UI_COLOR_TEXT);

    stop_button = ui_create_btn(page, 146, 46, locale_get("print.stop"), &deneb_font_14,
                                UI_BTN_DANGER, stop_cb, NULL, NULL);
    lv_obj_align(stop_button, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t *back = ui_create_btn(page, 146, 46, locale_get("stop.back"), &deneb_font_14,
                                   UI_BTN_PRIMARY, back_cb, NULL, NULL);
    lv_obj_align(back, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    return page;
}

const screen_ops_t screen_stop = {
    .name = "stop.title", .create = create, .show_back = true,
    .refresh = refresh, .refresh_period_ms = 500
};

/* The main loop closes the page, never the page's own timer. */
bool stop_screen_close_if_over(void)
{
    if (print_controls_stop_question() != STOP_QUESTION_OVER)
        return false;
    screen_mgr_pop();
    return true;
}
