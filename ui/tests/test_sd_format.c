/* SPDX-License-Identifier: MPL-2.0 */
/* The touchscreen reformat prompt against a stub of the sd_card.c owner.
 * No card or block device is touched: the stub records each call and the
 * real maintenance lock lives in a private temporary directory. The owner
 * itself, with its single-use token and re-acceptance, is covered by the
 * storage fixture in printsvc/tests/test_sd_card.c. */
#include "../../common/tests/fixture_host.h"
#include "../src/screens/screen_sd_format.c"
#include "maintenance_fixture.h"
#include "background_action.h"

#include <stdatomic.h>

#define LOCK "format.lock"

static bool print_starts_at_lock;
static bool supported = true;
static uint64_t replacement_ref;
static uint64_t next_token = 41;
static atomic_int offers, formats, held_during_format;
static atomic_bool hold_format, in_format, hold_offer;
static deneb_sd_state_t format_result = DENEB_SD_READY;

FIXTURE_REPLY(bool deneb_sd_format_supported(void), supported)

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
    SLEEP_WHILE(hold_offer, 1000);
    *layout = (deneb_sd_layout_t){.log_start = 2048, .log_sectors = 2097152,
                                  .data_start = 2099200, .data_sectors = 5713300};
    return next_token;
}

int deneb_sd_format_lock(void)
{
    /* A print admitted just before the lock: the check under it refuses. */
    INJECT_WHEN(print_starts_at_lock, printing = true);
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
    SLEEP_WHILE(hold_format, 1000);
    if (lock_held_by(lock))
        ++held_during_format;
    in_format = false;
    return format_result;
}

FIXTURE_REPLY(static bool status_is(const char *key), !strcmp(lv_label_get_text(dialog.status), locale_get(key)))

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
    EXPECT_SCREEN(screen_mgr_push(&screen_sd_format), screen_mgr_depth() == depth + 1);
    assert(status_is("format.after") || (status_is("format.checking") && !confirm_enabled()));
    EXPECT_SCREEN(settle("format.after"), dialog.token == next_token && confirm_enabled());
    assert(strstr(lv_label_get_text(dialog.plan), "2789 MiB  /  1024 MiB"));
}

static void close_prompt_screen(void)
{
    int depth = screen_mgr_depth();
    EXPECT_CLICK(dialog.cancel, screen_mgr_depth() == depth - 1);
}

static void check_replacement(const screen_ops_t *origin)
{
    int depth = screen_mgr_depth();
    INPUT_STEP(replacement_ref, 71, sd_format_replacement(70, origin));
    settle("format.unavailable");
    EXPECT_CLICK(dialog.confirm, !confirm_enabled() && !formats && !replacement_ref);
    EXPECT_CLICK(dialog.cancel, screen_mgr_depth() == depth && !strcmp(screen_mgr_current_name(), origin->name));

    INPUT_STEP(replacement_ref, 72, sd_format_replacement(replacement_ref, origin));
    EXPECT_SCREEN(settle("format.after"), !formats && !replacement_ref && confirm_enabled());
    send_click(dialog.confirm);
    settle("format.done");
    EXPECT_CLICK(dialog.cancel, formats == 1 && screen_mgr_depth() == depth);
    assert(!strcmp(screen_mgr_current_name(), origin->name));
    formats = 0;
}

/* The warning is red, names what is lost, and no build without a
 * backend can offer Confirm. */
static void check_warning_and_disabled(void)
{
    INPUT_STEP(supported, false, screen_mgr_push(&screen_sd_format));
    lv_color_t red = lv_obj_get_style_text_color(dialog.warning, LV_PART_MAIN);
    assert(lv_color_to_u32(red) == lv_color_to_u32(lv_color_hex(UI_COLOR_DANGER)));
    FIXTURE_RESULT(const char *scope, lv_label_get_text(dialog.warning), !strcmp(scope, locale_get("format.scope")));
    for (const char *word = "Print files\0print history\0material catalog\0logs\0other files\0";
         *word; word += strlen(word) + 1)
        assert(strstr(scope, word));
    assert(status_is("format.disabled") && !confirm_enabled() && !offers);
    EXPECT_CLICK(dialog.confirm, !formats);
    close_prompt_screen();
    supported = true;
}

/* Cancel before or after the offer erases nothing. */
static void check_cancel(void)
{
    open_offer();
    EXPECT_SCREEN(close_prompt_screen(), !formats && !dialog.token);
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
    EXPECT_SCREEN(INPUT_STEP(hold_offer, true, screen_mgr_push(&screen_sd_format)), !confirm_enabled());
    EXPECT_SCREEN(close_prompt_screen(), !dialog.awaiting_offer);
    EXPECT_SCREEN(screen_mgr_push(&screen_sd_format), status_is("format.unavailable") && !confirm_enabled());
    finish_offer();
    EXPECT_SCREEN(refresh(), !confirm_enabled() && !dialog.token && status_is("format.unavailable"));
    close_prompt_screen();

    /* If the old check finished while closed, reopening requests new details. */
    hold_offer = true;
    EXPECT_SCREEN(screen_mgr_push(&screen_sd_format), dialog.awaiting_offer && !confirm_enabled());
    close_prompt_screen();
    finish_offer();
    int before = offers;
    ++next_token;
    EXPECT_AFTER(open_offer(), offers == before + 1 && !formats);
    close_prompt_screen();

    /* A click queued before the details were displayed cannot confirm. */
    INPUT_STEP(hold_offer, true, screen_mgr_push(&screen_sd_format));
    EXPECT_AFTER(finish_offer(), !confirm_enabled());
    EXPECT_CLICK(dialog.confirm, !dialog.formatting && !formats);
    EXPECT_SCREEN(refresh(), confirm_enabled() && status_is("format.after"));
    close_prompt_screen();
}

/* A print, a pending Stop, a lost controller link or an upload holding the
 * shared card lock refuses before the owner is called. */
static void check_busy(void)
{
    int before = offers;
    INPUT_STEP(printing, true, screen_mgr_push(&screen_sd_format));
    assert(status_is("format.unavailable") && !confirm_enabled() && offers == before);
    close_prompt_screen();
    printing = false;

    for (size_t i = 0; i < sizeof(busy_states) / sizeof(busy_states[0]); ++i) {
        open_offer();
        *busy_states[i] = true;
        EXPECT_CLICK(dialog.confirm, status_is("format.unavailable") && !confirm_enabled() && !formats);
        /* The capacity preview stays visible when a busy printer invalidates the offer. */
        lv_obj_t *card = lv_obj_get_parent(lv_obj_get_parent(dialog.plan));
        lv_obj_update_layout(card);
        assert(!lv_obj_get_scroll_bottom(card) && lv_obj_get_y2(card) < lv_obj_get_y(dialog.status));
        assert(lv_obj_get_y2(dialog.warning) < lv_obj_get_y(dialog.plan));
        INPUT_STEP(*busy_states[i], false, EXPECT_CLICK(dialog.confirm, !formats));
        close_prompt_screen();
    }

    open_offer();
    INPUT_STEP(print_starts_at_lock, true, EXPECT_CLICK(dialog.confirm, status_is("format.unavailable") && !formats));
    assert(!deneb_background_action_running(LOCK));
    print_starts_at_lock = printing = false;
    close_prompt_screen();

    open_offer();
    int upload = checked_fd(deneb_background_action_share(LOCK));
    EXPECT_CLICK(dialog.confirm, status_is("format.unavailable") && !formats);
    assert(!close(upload));
    EXPECT_CLICK(dialog.confirm, !formats);
    close_prompt_screen();

    open_offer();
    lv_tick_inc(FORMAT_CONFIRM_MS);
    EXPECT_CLICK(dialog.confirm, status_is("format.expired") && !formats);
    close_prompt_screen();

    /* The owner found no eligible card. */
    uint64_t saved = next_token;
    INPUT_STEP(next_token, 0, screen_mgr_push(&screen_sd_format));
    EXPECT_SCREEN(settle("format.unavailable"), !confirm_enabled());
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
    INPUT_STEP(hold_format, true, send_click(dialog.confirm));
    EXPECT_CLICK(dialog.confirm, status_is("format.running"));
    EXPECT_AFTER(STEP_WHILE(2000, !in_format, usleep(1000)), in_format && formats == 1);
    EXPECT_FLAG(deneb_background_action_running(LOCK), true, deneb_background_action_share(LOCK) < 0); /* no job or upload starts */
    int depth = screen_mgr_depth();
    EXPECT_CLICK(dialog.cancel, screen_mgr_depth() == depth && lv_obj_has_state(dialog.cancel, LV_STATE_DISABLED));
    EXPECT_SCREEN(refresh(), status_is("format.running"));

    /* Leaving and returning while formatting keeps the running state. */
    EXPECT_SCREEN(screen_mgr_pop(), screen_mgr_depth() == depth - 1);
    EXPECT_SCREEN(screen_mgr_push(&screen_sd_format), status_is("format.running") && !confirm_enabled());
    assert(lv_obj_has_state(dialog.cancel, LV_STATE_DISABLED) && offers == offered);
    EXPECT_SCREEN(INPUT_STEP(hold_format, false, settle(outcome)), formats == 1 && held_during_format == 2);
    EXPECT_RESULT(deneb_background_action_running(LOCK), 0, lv_obj_is_hidden(dialog.confirm));
    EXPECT_CLICK(dialog.confirm, formats == 1);
    close_prompt_screen();
}

int main(void)
{
    char *root = fixture_workdir("./sd-format");
    start_maintenance_ui();

    check_warning_and_disabled();
    check_cancel();
    check_late_offer();
    check_busy();
    check_replacement(&home);
    check_confirm(DENEB_SD_READY, "format.done");
    check_confirm(DENEB_SD_NO_VOLUME, "format.failed");

    locale_deinit();
    lv_deinit();
    return CHECKED_VALUE(!unlink(LOCK) && !chdir("..") && !rmdir(root), 0);
}
