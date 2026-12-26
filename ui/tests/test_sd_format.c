/* SPDX-License-Identifier: MPL-2.0 */
/* The touchscreen reformat prompt against a stub of the sd_card.c owner.
 * No card or block device is touched: the stub records each call and the
 * real maintenance lock lives in a private temporary directory. The owner
 * itself, with its single-use token and re-acceptance, is covered by the
 * storage fixture in printsvc/tests/test_sd_card.c. */
#undef NDEBUG
#include "../src/screens/screen_sd_format.c"
#include "app_fonts.h"
#include "background_action.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>

#define LOCK "format.lock"

static bool printing, stopping, disconnected, print_starts_at_lock;
int backend_manual_action_allowed(void) { return !disconnected; }
int backend_has_active_print_context(void) { return printing; }
int backend_is_stop_print_inflight(void) { return stopping; }

static bool supported = true;
static uint64_t replacement_ref;
static uint64_t next_token = 41;
static atomic_int offers, formats, held_during_format;
static atomic_bool hold_format, in_format, hold_offer;
static deneb_sd_state_t format_result = DENEB_SD_READY;

bool deneb_sd_format_supported(void)
{
    return supported;
}

bool deneb_sd_replacement_matches(uint64_t replacement, uint64_t format)
{
    assert(replacement_ref && format == next_token);
    bool matches = replacement_ref == replacement;
    replacement_ref = 0;
    return matches;
}

uint64_t deneb_sd_format_offer(deneb_sd_layout_t *layout)
{
    ++offers;
    while (hold_offer)
        usleep(1000);
    *layout = (deneb_sd_layout_t){.log_start = 2048, .log_sectors = 2097152,
                                  .data_start = 2099200, .data_sectors = 5713300};
    return next_token;
}

int deneb_sd_format_lock(void)
{
    /* A print admitted just before the lock: the check under it refuses. */
    if (print_starts_at_lock)
        printing = true;
    return deneb_background_action_exclusive(LOCK);
}

/* The caller's own descriptor must hold the exclusive lock for the whole
 * call: no job, upload or card worker can take even a shared lock. */
static bool lock_held_by(int lock)
{
    int probe = deneb_background_action_share(LOCK);
    if (probe >= 0) {
        close(probe);
        return false;
    }
    return lock >= 0 && !flock(lock, LOCK_EX | LOCK_NB);
}

deneb_sd_state_t deneb_sd_format(uint64_t token, int lock)
{
    assert(token == next_token);
    ++formats;
    in_format = true;
    if (lock_held_by(lock))
        ++held_during_format;
    while (hold_format)
        usleep(1000);
    if (lock_held_by(lock))
        ++held_during_format;
    in_format = false;
    return format_result;
}

static void tap(lv_obj_t *button)
{
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
}

static bool status_is(const char *key)
{
    return !strcmp(lv_label_get_text(dialog.status), locale_get(key));
}

static void settle(const char *key)
{
    for (int i = 0; i < 2000 && !status_is(key); ++i) {
        usleep(1000);
        refresh();
    }
    assert(status_is(key));
}

static bool confirm_enabled(void)
{
    return !lv_obj_has_state(dialog.confirm, LV_STATE_DISABLED) &&
           !lv_obj_is_hidden(dialog.confirm);
}

static void open_offer(void)
{
    int depth = screen_mgr_depth();
    screen_mgr_push(&screen_sd_format);
    assert(screen_mgr_depth() == depth + 1);
    assert(status_is("format.after") || (status_is("format.checking") && !confirm_enabled()));
    settle("format.after");
    assert(dialog.token == next_token && confirm_enabled());
    assert(strstr(lv_label_get_text(dialog.plan), "2789 MiB  /  1024 MiB"));
}

static void close_prompt_screen(void)
{
    int depth = screen_mgr_depth();
    tap(dialog.cancel);
    assert(screen_mgr_depth() == depth - 1);
}

static void check_replacement(const screen_ops_t *origin)
{
    int depth = screen_mgr_depth();
    replacement_ref = 71;
    sd_format_replacement(70, origin);
    settle("format.unavailable");
    tap(dialog.confirm);
    assert(!confirm_enabled() && !formats && !replacement_ref);
    tap(dialog.cancel);
    assert(screen_mgr_depth() == depth && !strcmp(screen_mgr_current_name(), origin->name));

    replacement_ref = 72;
    sd_format_replacement(replacement_ref, origin);
    settle("format.after");
    assert(!formats && !replacement_ref && confirm_enabled());
    tap(dialog.confirm);
    settle("format.done");
    tap(dialog.cancel);
    assert(formats == 1 && screen_mgr_depth() == depth);
    assert(!strcmp(screen_mgr_current_name(), origin->name));
    formats = 0;
}

/* The warning is red, names what is lost, and no build without a
 * backend can offer Confirm. */
static void check_warning_and_disabled(void)
{
    supported = false;
    screen_mgr_push(&screen_sd_format);
    lv_color_t red = lv_obj_get_style_text_color(dialog.warning, LV_PART_MAIN);
    assert(lv_color_to_u32(red) == lv_color_to_u32(lv_color_hex(UI_COLOR_DANGER)));
    const char *scope = lv_label_get_text(dialog.warning);
    assert(!strcmp(scope, locale_get("format.scope")));
    for (const char *word = "Print files\0print history\0material catalog\0logs\0other files\0";
         *word; word += strlen(word) + 1)
        assert(strstr(scope, word));
    assert(status_is("format.disabled") && !confirm_enabled() && !offers);
    tap(dialog.confirm);
    assert(!formats);
    close_prompt_screen();
    supported = true;
}

/* Cancel before or after the offer erases nothing. */
static void check_cancel(void)
{
    open_offer();
    close_prompt_screen();
    assert(!formats && !dialog.token);
    assert(!deneb_background_action_running(LOCK));
}

/* Let a worker finish without running the display refresh callback. */
static void finish_offer(void)
{
    hold_offer = false;
    for (int i = 0; i < 2000; ++i) {
        pthread_mutex_lock(&mutex);
        bool done = work.job == OFFER && work.done;
        pthread_mutex_unlock(&mutex);
        if (done)
            return;
        usleep(1000);
    }
    assert(0 && "offer worker did not finish");
}

static void check_late_offer(void)
{
    hold_offer = true;
    screen_mgr_push(&screen_sd_format);
    assert(!confirm_enabled());
    close_prompt_screen();
    assert(!dialog.awaiting_offer);
    screen_mgr_push(&screen_sd_format);
    assert(status_is("format.unavailable") && !confirm_enabled());
    finish_offer();
    refresh();
    assert(!confirm_enabled() && !dialog.token && status_is("format.unavailable"));
    close_prompt_screen();

    /* If the old check finished while closed, reopening requests new details. */
    hold_offer = true;
    screen_mgr_push(&screen_sd_format);
    assert(dialog.awaiting_offer && !confirm_enabled());
    close_prompt_screen();
    finish_offer();
    int before = offers;
    ++next_token;
    open_offer();
    assert(offers == before + 1 && !formats);
    close_prompt_screen();

    /* A click queued before the details were displayed cannot confirm. */
    hold_offer = true;
    screen_mgr_push(&screen_sd_format);
    finish_offer();
    assert(!confirm_enabled());
    tap(dialog.confirm);
    assert(!dialog.formatting && !formats);
    refresh();
    assert(confirm_enabled() && status_is("format.after"));
    close_prompt_screen();
}

/* A print, a pending Stop, a lost controller link or an upload holding the
 * shared card lock refuses before the owner is called. */
static void check_busy(void)
{
    int before = offers;
    printing = true;
    screen_mgr_push(&screen_sd_format);
    assert(status_is("format.unavailable") && !confirm_enabled() && offers == before);
    close_prompt_screen();
    printing = false;

    bool *flags[] = {&printing, &stopping, &disconnected};
    for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); ++i) {
        open_offer();
        *flags[i] = true;
        tap(dialog.confirm);
        assert(status_is("format.unavailable") && !confirm_enabled() && !formats);
        /* The capacity preview stays visible when a busy printer invalidates the offer. */
        lv_obj_t *card = lv_obj_get_parent(lv_obj_get_parent(dialog.plan));
        lv_obj_update_layout(card);
        assert(!lv_obj_get_scroll_bottom(card) && lv_obj_get_y2(card) < lv_obj_get_y(dialog.status));
        assert(lv_obj_get_y2(dialog.warning) < lv_obj_get_y(dialog.plan));
        *flags[i] = false;
        tap(dialog.confirm);
        assert(!formats);
        close_prompt_screen();
    }

    open_offer();
    print_starts_at_lock = true;
    tap(dialog.confirm);
    assert(status_is("format.unavailable") && !formats);
    assert(!deneb_background_action_running(LOCK));
    print_starts_at_lock = printing = false;
    close_prompt_screen();

    open_offer();
    int upload = deneb_background_action_share(LOCK);
    assert(upload >= 0);
    tap(dialog.confirm);
    assert(status_is("format.unavailable") && !formats);
    assert(!close(upload));
    tap(dialog.confirm);
    assert(!formats);
    close_prompt_screen();

    open_offer();
    lv_tick_inc(FORMAT_CONFIRM_MS);
    tap(dialog.confirm);
    assert(status_is("format.expired") && !formats);
    close_prompt_screen();

    /* The owner found no eligible card. */
    uint64_t saved = next_token;
    next_token = 0;
    screen_mgr_push(&screen_sd_format);
    settle("format.unavailable");
    assert(!confirm_enabled());
    close_prompt_screen();
    next_token = saved;
    assert(!deneb_background_action_running(LOCK));
}

/* One Confirm calls the owner once, with the lock held from before the
 * call until after it returns. The screen cannot be left meanwhile. */
static void check_confirm(deneb_sd_state_t result, const char *outcome)
{
    format_result = result;
    formats = held_during_format = 0;
    open_offer();
    int offered = offers;
    hold_format = true;
    tap(dialog.confirm);
    tap(dialog.confirm);
    assert(status_is("format.running"));
    for (int i = 0; i < 2000 && !in_format; ++i)
        usleep(1000);
    assert(in_format && formats == 1);
    assert(deneb_background_action_running(LOCK));
    assert(deneb_background_action_share(LOCK) < 0); /* no job or upload starts */
    int depth = screen_mgr_depth();
    tap(dialog.cancel);
    assert(screen_mgr_depth() == depth && lv_obj_has_state(dialog.cancel, LV_STATE_DISABLED));
    refresh();
    assert(status_is("format.running"));

    /* Leaving and returning while formatting keeps the running state. */
    screen_mgr_pop();
    assert(screen_mgr_depth() == depth - 1);
    screen_mgr_push(&screen_sd_format);
    assert(status_is("format.running") && !confirm_enabled());
    assert(lv_obj_has_state(dialog.cancel, LV_STATE_DISABLED) && offers == offered);
    hold_format = false;
    settle(outcome);
    assert(formats == 1 && held_during_format == 2);
    assert(!deneb_background_action_running(LOCK));
    assert(lv_obj_is_hidden(dialog.confirm));
    tap(dialog.confirm);
    assert(formats == 1);
    close_prompt_screen();
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}

static lv_obj_t *home_create(void)
{
    return ui_create_screen(10, 0, false);
}

int main(void)
{
    static uint16_t draw_buffer[320 * 40];
    char root[] = "./sd-format-XXXXXX";
    assert(mkdtemp(root) && !chdir(root));
    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    lv_display_t *display = lv_display_create(320, 240);
    assert(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    screen_mgr_init();
    static const screen_ops_t home = {.name = "home", .create = home_create};
    screen_mgr_push(&home);

    check_warning_and_disabled();
    check_cancel();
    check_late_offer();
    check_busy();
    check_replacement(&home);
    check_confirm(DENEB_SD_READY, "format.done");
    check_confirm(DENEB_SD_NO_VOLUME, "format.failed");

    locale_deinit();
    lv_deinit();
    assert(!unlink(LOCK) && !chdir("..") && !rmdir(root));
    return 0;
}
