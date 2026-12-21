/* SPDX-License-Identifier: MPL-2.0 */
#include "idle_display.h"

#include "backend_comm.h"
#include "print_state_rules.h"
#include "screen_mgr.h"

#include <string.h>

/* The installed board only has an on/off backlight. Shade the content
 * instead, leaving the screen legible and the GPIO untouched. */
static uint32_t last_busy;
static lv_obj_t *shade;
static unsigned level;

static void set_level(unsigned next)
{
    if (level == next) return;
    level = next;
    if (level)
        lv_obj_set_style_bg_opa(shade, LV_OPA_20 * level, 0);
    lv_obj_set_hidden(shade, level == 0);
}

static void wake(lv_event_t *event)
{
    (void)event;
    lv_indev_t *input = lv_indev_active();
    if (input) lv_indev_wait_release(input);
    last_busy = lv_tick_get();
    set_level(0);
}

static bool quiet(void)
{
    const char *page = screen_mgr_current_name();
    if (strcmp(page, "app.name") && strcmp(page, "menu.status")) return false;
    const printer_state_t *s = backend_get_state();
    return s && s->connected && !s->has_error && !s->native_active && !s->native_stop_allowed &&
           !s->nozzle_temp_missing && !s->bed_temp_missing &&
           s->nozzle_temp_set == 0 && s->bed_temp_set == 0 &&
           s->nozzle_temp_cur >= 0 && s->nozzle_temp_cur < 50 &&
           s->bed_temp_cur >= 0 && s->bed_temp_cur < 50 &&
           (!strcmp(s->current_req, DENEB_PRINT_REQ_IDLE) ||
            !strcmp(s->current_req, DENEB_PRINT_REQ_COMPLETE)) && backend_print_start_allowed() &&
           !backend_is_stop_print_inflight() && !backend_has_stoppable_print_context();
}

static void refresh(lv_timer_t *timer)
{
    (void)timer;
    if (!quiet()) {
        last_busy = lv_tick_get();
        set_level(0);
        return;
    }
    uint32_t inactive = lv_display_get_inactive_time(lv_display_get_default());
    uint32_t idle_ms = LV_MIN(inactive, lv_tick_elaps(last_busy));
    set_level(LV_MIN(idle_ms / 60000U, 3U));
}

void idle_display_start(void)
{
    last_busy = lv_tick_get();
    shade = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(shade);
    lv_obj_set_size(shade, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(shade, false);
    lv_obj_set_clickable(shade, true);
    lv_obj_set_hidden(shade, true);
    lv_obj_set_style_bg_color(shade, lv_color_black(), 0);
    lv_obj_add_event_cb(shade, wake, LV_EVENT_PRESSED, NULL);
    lv_timer_create(refresh, 250, NULL);
}
