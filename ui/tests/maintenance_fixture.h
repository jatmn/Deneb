/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_MAINTENANCE_FIXTURE_H
#define DENEB_TEST_MAINTENANCE_FIXTURE_H

#include "app_fonts.h"
#include "backend_comm.h"
#include "locale.h"
#include "lvgl_fixture.h"
#include "screen_mgr.h"
#include "ui_theme.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

/* Each maintenance executable gets its own backend. */
static bool printing, stopping, disconnected;
int backend_manual_action_allowed(void) { return !disconnected; }
int backend_has_active_print_context(void) { return printing; }
int backend_is_stop_print_inflight(void) { return stopping; }

static bool *const busy_states[] = {&printing, &stopping, &disconnected};

static lv_obj_t *home_create(void)
{
    return ui_create_screen(10, 0, false);
}

static const screen_ops_t home = {.name = "home", .create = home_create};

static inline void start_maintenance_ui(void)
{
    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    setup_test_display(lv_display_create(320, 240), finish_frame);
    screen_mgr_init();
    screen_mgr_push(&home);
}

static inline void write_fixture(const char *name, const void *bytes, size_t length)
{
    int fd = open(name, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    assert(fd >= 0 && write(fd, bytes, length) == (ssize_t)length);
    assert(!close(fd));
}

static inline void script(const char *name, const char *body)
{
    char text[1024];
    snprintf(text, sizeof(text), "#!/bin/sh\n%s", body);
    write_fixture(name, text, strlen(text));
    assert(!chmod(name, 0700));
}

#ifdef DENEB_RESET_INPUT
static inline void button(int value, unsigned elapsed)
{
    const char *text = value == 1 ? "1\n" : value == 0 ? "0\n" : "?\n";
    write_fixture(DENEB_RESET_INPUT, text, 2);
    for (unsigned i = 0; i < elapsed; i += 50) {
        lv_tick_inc(50);
        sample_reset(NULL);
    }
}
#endif

/* Send even queued taps on disabled controls. The screen must reject them. */
static inline void tap(lv_obj_t *button)
{
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
}

#endif
