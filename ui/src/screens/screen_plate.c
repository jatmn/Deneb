/* SPDX-License-Identifier: MPL-2.0 */
#include "backend_comm.h"
#include "command_format.h"
#include "locale.h"
#include "screen_mgr.h"
#include "screen_notice.h"
#include "ui_theme.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static uint64_t shown, confirmed;
static lv_obj_t *message, *temperatures, *button;
static bool unconfirmed;

static bool reported(float value)
{
    return value >= 0 && value < 1000;
}

/* The stock cooldown page watches both sensors. This is a display
 * threshold, not proof that the part is safe to handle. */
static bool readings(const printer_state_t *s)
{
    return s && s->connected && s->plate_id == shown && shown &&
           !s->nozzle_temp_missing && !s->bed_temp_missing &&
           reported(s->nozzle_temp_cur) && reported(s->bed_temp_cur);
}

static bool cool(const printer_state_t *s)
{
    return readings(s) && s->nozzle_temp_set == 0 && s->bed_temp_set == 0 &&
           s->nozzle_temp_cur < 60 && s->bed_temp_cur < 60;
}

static bool ready(const printer_state_t *s)
{
    return cool(s) && !s->is_printing && !s->is_paused && !s->native_active &&
           !deneb_status_state_manual_busy(s);
}

static void show_readings(const printer_state_t *s)
{
    bool known = readings(s);
    char values[128] = "";
    if (known)
        snprintf(values, sizeof(values), "%s %.1f °C     %s %.1f °C",
                 locale_get("status.nozzle"), (double)s->nozzle_temp_cur,
                 locale_get("status.bed"), (double)s->bed_temp_cur);
    const char *key = !known ? "status.wait" : !cool(s) ? "plate.cool" :
                      !ready(s) ? "status.wait" :
                      unconfirmed ? "plate.retry" : "plate.inspect";
    if (strcmp(lv_label_get_text(message), locale_get(key)))
        lv_label_set_text(message, locale_get(key));
    if (strcmp(lv_label_get_text(temperatures), values))
        lv_label_set_text(temperatures, values);
    if (ready(s))
        lv_obj_remove_state(button, LV_STATE_DISABLED);
    else
        lv_obj_add_state(button, LV_STATE_DISABLED);
}

static void refresh(void)
{
    show_readings(backend_get_state());
}

static void acknowledge(lv_event_t *event)
{
    (void)event;
    /* LVGL may run before the next poll. Expire stale status so an
     * expired view never clears the marker. */
    backend_poll();
    if (!ready(backend_get_state())) {
        refresh();
        return;
    }
    char payload[48];
    snprintf(payload, sizeof(payload), "{\"id\":\"%" PRIu64 "\"}", shown);
    if (backend_send_command(DENEB_COMMAND_VERB_PLATE_CLEAR, payload)) {
        unconfirmed = true;
        refresh();
        return;
    }
    confirmed = shown;
    screen_mgr_pop();
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font)
{
    lv_obj_t *item = lv_label_create(parent);
    lv_obj_set_width(item, 274);
    lv_obj_set_style_text_font(item, font, 0);
    lv_obj_set_style_text_align(item, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(item, "");
    return item;
}

static lv_obj_t *create(void)
{
    lv_obj_t *page = ui_create_screen(8, 0, false);
    lv_obj_t *card = ui_create_card(page, 304, 188, 10);
    lv_obj_center(card);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_EVENLY,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    temperatures = label(card, &deneb_font_12);
    lv_obj_set_style_text_color(temperatures, lv_color_hex(UI_COLOR_WARN), 0);
    message = label(card, &deneb_font_14);
    unconfirmed = false;
    button = ui_create_btn(card, 268, 38, locale_get("plate.removed"),
                           &deneb_font_14, UI_BTN_DEFAULT, acknowledge, NULL, NULL);
    refresh();
    return page;
}

const screen_ops_t screen_plate = {
    .name = "plate.title", .create = create, .show_back = true,
    .refresh = refresh, .refresh_period_ms = 500
};

#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
static lv_obj_t *plate_example(float nozzle, float bed)
{
    lv_obj_t *page = create();
    uint64_t previous = shown;
    shown = 1;
    show_readings(&(printer_state_t){.connected = true, .plate_id = shown,
                                    .nozzle_temp_cur = nozzle, .bed_temp_cur = bed});
    shown = previous;
    return page;
}

static lv_obj_t *cooling_example(void) { return plate_example(87, 48); }
static lv_obj_t *removal_example(void) { return plate_example(32, 27); }

const screen_ops_t screen_plate_cooling_example = {
    .name = "plate.title", .create = cooling_example, .show_back = true
};
const screen_ops_t screen_plate_example = {
    .name = "plate.title", .create = removal_example, .show_back = true
};
#endif

/* Back defers the question on this page. Opening Status, Print or a
 * material page, where the head has to move, brings it back. Never cover setup, an active wizard, a fault or another notice. */
bool plate_screen_poll(const char *current)
{
    static int previous;
    const printer_state_t *s = backend_get_state();
    uint64_t id = s && s->connected ? s->plate_id : 0;
    if (!strcmp(current, screen_plate.name)) {
        if (s && s->connected && id != shown) {
            screen_mgr_pop();
            return true;
        }
        return false;
    }

    int page = !strcmp(current, "app.name") ? 1 :
               !strcmp(current, "menu.status") ? 2 :
               !strcmp(current, "menu.print") ? 3 :
               !strcmp(current, "print_conflict.title") ? 4 :
               !strcmp(current, "material.change") ? 5 :
               !strcmp(current, "material.move") ? 6 : 0;
    bool entered = previous != page;
    previous = page;
    if (!page || !id || id == confirmed || (id == shown && !entered))
        return false;
    shown = id;
    screen_mgr_push(&screen_plate);
    return true;
}
