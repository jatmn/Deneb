/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_MAINTENANCE_FIXTURE_H
#define DENEB_TEST_MAINTENANCE_FIXTURE_H

#include "lvgl_fixture.h"
#include "backend_comm.h"
#include "ui_theme.h"

/* Each maintenance executable gets its own backend. */
static bool printing, stopping, disconnected;
int backend_manual_action_allowed(void) { return !disconnected; }
int backend_has_active_print_context(void) { return printing; }
int backend_is_stop_print_inflight(void) { return stopping; }

static bool *const busy_states[] = {&printing, &stopping, &disconnected};

FIXTURE_PROBE(lv_obj_t *home_create(void), ui_create_screen(10, 0, false))

static const screen_ops_t home = {.name = "home", .create = home_create};

FIXTURE_SEQUENCE(inline void start_maintenance_ui(void), !lv_is_initialized(),
    init_graphics(),
    AFTER_OK(locale_init("en"), setup_test_display(lv_display_create(320, 240), finish_frame));
    open_test_screen(&home))

FIXTURE_SEQUENCE(inline void write_fixture(const char *name, const void *bytes, size_t length),
    name && length <= SSIZE_MAX && (bytes || !length),
    int fd = open(name, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600),
    fixture_write_fd(fd, bytes, length))

FIXTURE_SEQUENCE(inline void script(const char *name, const char *body), name && body,
    char *text = fixture_text(1024, "#!/bin/sh\n%s", body),
    EXPECT_AFTER(write_fixture(name, text, strlen(text)), !chmod(name, 0700)))

#ifdef DENEB_SETUP_LOCK
static inline int begin_upload(void)
{
    return checked_fd(deneb_background_action_share(DENEB_SETUP_LOCK));
}
#endif

#ifdef DENEB_RESET_INPUT
FIXTURE_SEQUENCE(inline void button(int value, unsigned elapsed), elapsed % 50 == 0,
    write_fixture(DENEB_RESET_INPUT, value == 1 ? "1\n" : value == 0 ? "0\n" : "?\n", 2),
    RUN_STEPS(elapsed / 50, {
        lv_tick_inc(50);
        sample_reset(NULL);
    }))

FIXTURE_SEQUENCE(inline void hold_and_release(unsigned duration_ms), duration_ms && duration_ms % 50 == 0,
    button(1, duration_ms),
    button(0, 50))
#endif

#endif
