/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_MAINTENANCE_FIXTURE_H
#define DENEB_TEST_MAINTENANCE_FIXTURE_H

#include "app_fonts.h"
#include "backend_comm.h"
#include "locale.h"
#include "lvgl_fixture.h"
#include "screen_mgr.h"
#include "ui_theme.h"

/* Reset, format and install run as separate executables with their own backend. */
static bool printing, stopping, disconnected;
int backend_manual_action_allowed(void) { return !disconnected; }
int backend_has_active_print_context(void) { return printing; }
int backend_is_stop_print_inflight(void) { return stopping; }

static lv_obj_t *home_create(void)
{
    return ui_create_screen(10, 0, false);
}

static const screen_ops_t home = {.name = "home", .create = home_create};

static void start_maintenance_ui(void)
{
    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    setup_test_display(lv_display_create(320, 240), finish_frame);
    screen_mgr_init();
    screen_mgr_push(&home);
}

/* Send even queued taps on disabled controls. The screen must reject them. */
static inline void tap(lv_obj_t *button)
{
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
}

#endif
