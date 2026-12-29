/* SPDX-License-Identifier: MPL-2.0 */
/* The touchscreen reformat prompt against a stub of the sd_card.c owner.
 * No card or block device is touched: the stub records each call and the
 * real maintenance lock lives in a private temporary directory. The owner
 * itself, with its single-use token and re-acceptance, is covered by the
 * storage fixture in printsvc/tests/test_sd_card.c. */
#include "maintenance_fixture.h"
#include "../../common/tests/fixture_fd.h"
#include "../src/screens/screen_sd_format.c"
#include "../../common/tests/sd_format_fixture.h"

static uint64_t replacement_ref;
static atomic_int held_during_format;
static atomic_int hold_format;

bool deneb_sd_replacement_matches(uint64_t replacement, uint64_t format)
{
    bool matches = FIXTURE_REPLY(replacement_ref && format == next_token, replacement_ref == replacement);
    DRIVE_VALUE(replacement_ref, 0, return matches);
}

deneb_sd_state_t deneb_sd_format(uint64_t token, int lock)
{
    CHECK_THEN(token == next_token, ++formats);
    STEP_WHEN(lock_held_by(lock), ++held_during_format);
    pause_if_requested(&hold_format);
    STEP_WHEN(lock_held_by(lock), ++held_during_format);
    return format_result;
}

FIXTURE_PROBE(bool status_is(const char *key), label_reads(dialog.status, locale_get(key)))

FIXTURE_ACTION(void settle(const char *key), key,
    EXPECT_AFTER(STEP_WHILE(2000, !status_is(key), poll_screen_worker(refresh)), status_is(key)))

FIXTURE_PROBE(bool confirm_enabled(void),
    !lv_obj_is_disabled(dialog.confirm) &&
    !lv_obj_is_hidden(dialog.confirm))

FIXTURE_PROBE(bool offer_unavailable(void), status_is("format.unavailable") && !confirm_enabled())

FIXTURE_SEQUENCE(void open_offer(void), !dialog.token && !dialog.awaiting_offer,
    int depth = screen_mgr_depth(),
    EXPECT_OPEN(screen_sd_format, screen_mgr_depth() == depth + 1);
    assert(status_is("format.after") || (status_is("format.checking") && !confirm_enabled()));
    EXPECT_SCREEN(settle("format.after"), dialog.token == next_token && confirm_enabled());
    assert(strstr(lv_label_get_text(dialog.plan), "2789 MiB  /  1024 MiB")))

FIXTURE_SEQUENCE(void close_prompt_screen(void), dialog.cancel,
    int depth = screen_mgr_depth(),
    EXPECT_CLICK(dialog.cancel, screen_mgr_depth() == depth - 1))

FIXTURE_SEQUENCE(void check_replacement(const screen_ops_t *origin), origin && origin->name,
    int depth = screen_mgr_depth(),
    DRIVE_VALUE(replacement_ref, 71, sd_format_replacement(70, origin));
    settle("format.unavailable");
    EXPECT_CLICK(dialog.confirm, !confirm_enabled() && !formats && !replacement_ref);
    EXPECT_CLICK(dialog.cancel, screen_mgr_depth() == depth && showing(origin->name));

    DRIVE_VALUE(replacement_ref, 72, sd_format_replacement(replacement_ref, origin));
    EXPECT_SCREEN(settle("format.after"), !formats && !replacement_ref && confirm_enabled());
    send_click(dialog.confirm);
    settle("format.done");
    EXPECT_AFTER(EXPECT_CLICK(dialog.cancel, formats == 1 && screen_mgr_depth() == depth), showing(origin->name));
    formats = 0)

/* The warning is red, names what is lost, and no build without a
 * backend can offer Confirm. */
FIXTURE_SEQUENCE(void check_warning_and_disabled(void), !offers && !formats,
    DRIVE_VALUE(supported, false, screen_mgr_push(&screen_sd_format)),
    lv_color_t red = lv_obj_get_style_text_color(dialog.warning, LV_PART_MAIN);
    assert(lv_color_to_u32(red) == lv_color_to_u32(lv_color_hex(UI_COLOR_DANGER)));
    FIXTURE_RESULT(const char *scope, lv_label_get_text(dialog.warning), !strcmp(scope, locale_get("format.scope")));
    EXPECT_FRAGMENTS(scope, "Print files", "print history", "material catalog", "logs", "other files");
    CHECK_THEN(status_is("format.disabled") && !confirm_enabled() && !offers, EXPECT_CLICK(dialog.confirm, !formats));
    close_prompt_screen();
    supported = true)

/* Cancel before or after the offer erases nothing. */
FIXTURE_SEQUENCE(void check_cancel(void), !formats,
    open_offer(),
    EXPECT_SCREEN(close_prompt_screen(), !formats && !dialog.token);
    assert(!deneb_background_action_running(LOCK)))

/* Let a worker finish without running the display refresh callback. */
static void finish_offer(void)
{
    bool done = false;
    hold_offer = false;
    STEP_WHILE(2000, !done, {
        WITH_FIXTURE_LOCK(mutex, done = work.job == OFFER && work.done);
        if (!done)
            usleep(1000);
    });
    assert(done && "offer worker did not finish");
}

static void check_late_offer(void)
{
    EXPECT_SCREEN(INPUT_STEP(hold_offer, true, screen_mgr_push(&screen_sd_format)), !confirm_enabled());
    EXPECT_SCREEN(close_prompt_screen(), !dialog.awaiting_offer);
    EXPECT_OPEN(screen_sd_format, offer_unavailable());
    finish_offer();
    EXPECT_SCREEN(refresh(), !confirm_enabled() && !dialog.token && status_is("format.unavailable"));
    close_prompt_screen();

    /* If the old check finished while closed, reopening requests new details. */
    DRIVE_VALUE(hold_offer, true, EXPECT_OPEN(screen_sd_format, dialog.awaiting_offer && !confirm_enabled()));
    close_prompt_screen();
    finish_offer();
    SNAPSHOT_BEFORE(before, offers, COUNT_EVENT(next_token, EXPECT_AFTER(open_offer(), offers == before + 1 && !formats)));
    close_prompt_screen();

    /* A click queued before the details were displayed cannot confirm. */
    DRIVE_VALUE(hold_offer, true, screen_mgr_push(&screen_sd_format));
    EXPECT_AFTER(finish_offer(), !confirm_enabled());
    EXPECT_CLICK(dialog.confirm, !dialog.formatting && !formats);
    EXPECT_SCREEN(refresh(), confirm_enabled() && status_is("format.after"));
    close_prompt_screen();
}

/* A print, a pending Stop, a lost controller link or an upload holding the
 * shared card lock refuses before the owner is called. */
static void check_busy(void)
{
    for (size_t i = 0; i < sizeof(busy_states) / sizeof(busy_states[0]); ++i) {
        SNAPSHOT_BEFORE(before, offers, *busy_states[i] = true);
        EXPECT_OPEN(screen_sd_format, offer_unavailable() && offers == before);
        close_prompt_screen();

        DRIVE_VALUE(*busy_states[i], false, open_offer());
        EXPECT_CLICK_WITH(dialog.confirm, *busy_states[i], true, offer_unavailable() && !formats);
        /* The capacity preview stays visible when a busy printer invalidates the offer. */
        lv_obj_t *card = lv_obj_get_parent(lv_obj_get_parent(dialog.plan));
        EXPECT_LAYOUT(card, !lv_obj_get_scroll_bottom(card) && lv_obj_get_y2(card) < lv_obj_get_y(dialog.status));
        assert(lv_obj_get_y2(dialog.warning) < lv_obj_get_y(dialog.plan));
        EXPECT_CLICK_WITH(dialog.confirm, *busy_states[i], false, !formats);
        close_prompt_screen();
    }

    open_offer();
    EXPECT_CLICK_WITH(dialog.confirm, print_starts_at_lock, true, status_is("format.unavailable") && !formats);
    CHECK_THEN(!deneb_background_action_running(LOCK), print_starts_at_lock = printing = false);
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
    SNAPSHOT_BEFORE(saved, next_token, DRIVE_VALUE(next_token, 0, screen_mgr_push(&screen_sd_format)));
    EXPECT_SCREEN(settle("format.unavailable"), !confirm_enabled());
    close_prompt_screen();
    DRIVE_VALUE(next_token, saved, assert(!deneb_background_action_running(LOCK)));
}

/* One Confirm calls the owner once, with the lock held from before the
 * call until after it returns. The screen cannot be left meanwhile. */
static void check_confirm(deneb_sd_state_t result, const char *outcome)
{
    format_result = result;
    formats = held_during_format = 0;
    open_offer();
    int offered = offers;
    DRIVE_VALUE(hold_format, WORK_REQUESTED, send_click(dialog.confirm));
    EXPECT_CLICK(dialog.confirm, status_is("format.running"));
    EXPECT_AFTER(STEP_WHILE(2000, hold_format != WORK_PAUSED, usleep(1000)),
                 hold_format == WORK_PAUSED && formats == 1 && held_during_format == 1);
    EXPECT_FLAG(deneb_background_action_running(LOCK), true, deneb_background_action_share(LOCK) < 0); /* no job or upload starts */
    int depth = screen_mgr_depth();
    EXPECT_CLICK(dialog.cancel, screen_mgr_depth() == depth && lv_obj_is_disabled(dialog.cancel));
    EXPECT_SCREEN(refresh(), status_is("format.running"));

    /* Leaving and returning while formatting keeps the running state. */
    EXPECT_SCREEN(screen_mgr_pop(), screen_mgr_depth() == depth - 1);
    EXPECT_OPEN(screen_sd_format, status_is("format.running") && !confirm_enabled());
    assert(lv_obj_is_disabled(dialog.cancel) && offers == offered);
    EXPECT_SCREEN(INPUT_STEP(hold_format, WORK_FREE, settle(outcome)), formats == 1 && held_during_format == 2);
    EXPECT_RESULT(deneb_background_action_running(LOCK), 0, lv_obj_is_hidden(dialog.confirm));
    EXPECT_CLICK(dialog.confirm, formats == 1);
    close_prompt_screen();
}

int main(void)
{
    char *root = fixture_workdir("./sd-format");
    DRIVE_VALUE(next_token, 41, start_maintenance_ui());

    CHECK_FD_CASES(check_warning_and_disabled, check_cancel, check_late_offer, check_busy);
    check_replacement(&home);
    check_confirm(DENEB_SD_READY, "format.done");
    check_confirm(DENEB_SD_NO_VOLUME, "format.failed");

    stop_graphics();
    return finish_workdir("..", root, LOCK);
}
