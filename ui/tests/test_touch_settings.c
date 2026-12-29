/* SPDX-License-Identifier: MPL-2.0 */
#include "lvgl_fixture.h"
#include "admin_settings.h"
#include "background_action.h"
#include "ui_theme.h"
#include "../../common/tests/fixture_file.h"

extern const screen_ops_t screen_settings;
const screen_ops_t screen_about, screen_admin, screen_digital_factory, screen_factory_reset,
                   screen_frame_lighting, screen_language, screen_network, screen_nozzle_size;

#define RECORD "etc/deneb/touch-sound"
#define STARTUP "etc/deneb/startup-sound"
#define WARNINGS "etc/deneb/reject-job-warnings"
static atomic_int hold;
static atomic_bool external_change;
static atomic_uint writes;
WRAP_HOST_CALL(bool, deneb_touch_sound_set, bool enabled)
{
    ++writes;
    pause_if_requested(&hold);
    bool ok = __real_deneb_touch_sound_set(enabled);
    EXPECT_WHEN(atomic_exchange(&external_change, false), __real_deneb_touch_sound_set(!enabled));
    return ok;
}

static void wait_readback(int expected, bool warning)
{
    bool jobs = showing("settings.job_warnings");
    lv_obj_t *off = active_button(jobs ? "job_warnings.warn" : "diagnostics.off");
    lv_obj_t *on = active_button(jobs ? "job_warnings.reject" : "diagnostics.on");
    STEP_WHILE(1000, lv_obj_is_disabled(on), tick_after_worker(1000, 1, 101));
    CHECK_THEN(!lv_obj_is_disabled(on) && !lv_obj_is_disabled(off), lv_obj_update_layout(on));
    panel_bounds(off, UI_HEADER_H);
    EXPECT_AFTER(panel_bounds(on, UI_HEADER_H), lv_obj_is_checked(off) == (expected == 0));
    EXPECT_FLAG(lv_obj_is_checked(on), (expected == 1), (find_label(off, LV_SYMBOL_OK) != NULL) == (expected == 0));
    assert((find_label(on, LV_SYMBOL_OK) != NULL) == (expected == 1));
    if (expected >= 0) {
        lv_obj_t *chosen = expected ? on : off;
        lv_area_t mark = widget_bounds(find_label(chosen, LV_SYMBOL_OK));
        lv_area_t text = widget_bounds(lv_obj_get_child(chosen, 0));
        FIXTURE_RESULT(lv_area_t bounds, widget_bounds(chosen), mark.x2 < text.x1 && text.x2 < bounds.x2);
    }
    FIXTURE_RESULT(lv_obj_t *message, active_label("settings.save_unconfirmed"), (message != NULL) == warning);
    if (message)
        panel_bounds(message, UI_HEADER_H);
    EXPECT_WHEN(expected == -1 && !warning, active_label("diagnostics.unknown"));
    /* The page reads the setting by itself, and its text needs no scrolling. */
    assert(!active_label("admin.refresh"));
    assert(!lv_obj_get_scroll_bottom(lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(on)), 0)));
    bool melody = showing("settings.startup_sound");
    assert((jobs ? deneb_reject_job_warnings() :
            melody ? deneb_startup_sound_enabled() : deneb_touch_sound_enabled()) == expected);
}

FIXTURE_SEQUENCE(void choose_and_check(const char *option, int expected, bool warning), option,
    tap_key(option),
    wait_readback(expected, warning))

static void open_page(const char *key)
{
    lv_obj_t *row = laid_out(active_button(key));
    lv_obj_t *list = lv_obj_get_parent(row);
    CHECK_THEN(lv_obj_get_scroll_top(list) > 0 || lv_obj_get_scroll_bottom(list) > 0,
               lv_obj_scroll_to_view(row, LV_ANIM_OFF));
    panel_bounds(laid_out(row), UI_HEADER_H);
    assert(find_label(row, !strcmp(key, "settings.touch_sound") ? LV_SYMBOL_VOLUME_MID :
                           !strcmp(key, "settings.startup_sound") ? LV_SYMBOL_AUDIO : LV_SYMBOL_WARNING));
    EXPECT_SCREEN(tap_enabled(row), showing(key));
}

FIXTURE_SEQUENCE(void open_and_check(const char *key, int expected), key,
    open_page(key),
    wait_readback(expected, false))

FIXTURE_SEQUENCE(void reopen_page(int expected), screen_mgr_depth() > 1,
    const char *key = screen_mgr_current_name(),
    EXPECT_SCREEN(screen_mgr_pop(), showing("menu.settings"));
    open_and_check(key, expected))

FIXTURE_SEQUENCE(void check_record(int expected), expected == 0 || expected == 1,
    int fd = open(WARNINGS, O_RDONLY | O_NOFOLLOW),
    char text[3];
    FIXTURE_OUTPUT(struct stat st, fd >= 0 && !fstat(fd, &st));
    assert(S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_uid == geteuid() && (st.st_mode & 0777) == 0600);
    assert(read(fd, text, sizeof(text)) == 2 && text[0] == '0' + expected && text[1] == '\n');
    assert(!close(fd) && access("etc/deneb/.reject-job-warnings.tmp", F_OK)))

FIXTURE_SEQUENCE(void check_blocked_choice(const char *lock, const char *choice, int unchanged), lock && choice,
    int held = checked_fd(deneb_background_action_exclusive(lock)),
    choose_and_check(choice, unchanged, true);
    CHECK_RETURN(close(held), ==, 0))

/* Each persisted choice must reject a competing action, then save both
 * values. A sound never changes its sibling. Warnings also check the file. */
static void check_preference(const char *key, const char *hint, const char *lock,
                             int (*other_sound_enabled)(void))
{
    const char *on = other_sound_enabled ? "diagnostics.on" : "job_warnings.reject";
    const char *off = other_sound_enabled ? "diagnostics.off" : "job_warnings.warn";
    open_and_check(key, 0);
    panel_bounds(active_label(hint), UI_HEADER_H);
    check_blocked_choice(lock, on, 0);
    choose_and_check(on, 1, false);
    if (other_sound_enabled)
        assert(other_sound_enabled() == 0);
    else
        check_record(1);
    choose_and_check(off, 0, false);
    if (!other_sound_enabled)
        check_record(0);
    screen_mgr_pop();
}

int main(int argc, char **argv)
{
    char *dir = fixture_workdir("sound-settings");
    assert(argc == 2 && !symlink(argv[1], "locales"));
    assert(!mkdir("tmp", 0700) && !mkdir("etc", 0700) && !mkdir("etc/deneb", 0700));
    lv_display_t *display = setup_test_display(create_panel(), finish_frame);
    AFTER_OK(locale_init("en"), open_test_screen(&screen_settings));
    EXPECT_AND_POP(open_and_check("settings.startup_sound", 0), access(STARTUP, F_OK));
    EXPECT_SCREEN(open_and_check("settings.touch_sound", 0), !writes && access(RECORD, F_OK));

    EXPECT_SCREEN_WITH(hold, WORK_REQUESTED, tap_key("diagnostics.on"), key_disabled("diagnostics.off"));
    EXPECT_AFTER(STEP_WHILE(1000, hold != WORK_PAUSED, usleep(1000)), hold == WORK_PAUSED && writes == 1);
    send_click(active_button("diagnostics.off"));
    screen_mgr_pop();
    /* The pending sound write must not block or populate the other page. */
    EXPECT_SCREEN(open_and_check("settings.job_warnings", 0), access(WARNINGS, F_OK));
    choose_and_check("job_warnings.reject", 1, false);
    EXPECT_AND_POP(check_record(1), access(RECORD, F_OK));
    open_page("settings.touch_sound");
    EXPECT_SCREEN(INPUT_STEP(hold, WORK_FREE, wait_readback(1, false)), writes == 1);

    check_blocked_choice("tmp/deneb-maintenance.lock", "diagnostics.off", 1);
    external_change = true;
    EXPECT_SCREEN(choose_and_check("diagnostics.off", 1, true), __real_deneb_touch_sound_set(false));
    reopen_page(0);
    put(RECORD, "invalid");
    reopen_page(-1);
    EXPECT_AND_POP(choose_and_check("diagnostics.off", 0, false), writes == 4);

    /* Neither a damaged preference nor a link to Touch sounds grants consent. */
    put(STARTUP, "1\nX");
    open_and_check("settings.startup_sound", -1);
    choose_and_check("diagnostics.off", 0, false);
    CHECK_THEN(!unlink(STARTUP) && !symlink("touch-sound", STARTUP), choose_and_check("diagnostics.on", -1, true));
    CHECK_AND_POP(!unlink(STARTUP) && deneb_touch_sound_enabled() == 0);

    open_and_check("settings.job_warnings", 1);
    check_blocked_choice("tmp/deneb-maintenance.lock", "job_warnings.warn", 1);
    CHECK_THEN(deneb_set_reject_job_warnings(false), reopen_page(0));
    check_record(0);
    FOR_EACH_TEXT(rejected, "", "1", "0\nx", "2\n", "invalid") {
        put(WARNINGS, rejected);
        reopen_page(-1);
    }
    choose_and_check("job_warnings.reject", 1, false);
    check_record(1);
    assert(!unlink(WARNINGS) && !symlink("touch-sound", WARNINGS));
    EXPECT_SCREEN(choose_and_check("job_warnings.reject", -1, true), deneb_touch_sound_enabled() == 0);
    assert(!unlink(WARNINGS) && !link(RECORD, WARNINGS));
    assert(deneb_reject_job_warnings() == -1 && !deneb_set_reject_job_warnings(true));
    assert(!unlink(WARNINGS) && !mkfifo(WARNINGS, 0600));
    CHECK_AND_UNLINK(WARNINGS, deneb_reject_job_warnings() == -1 && !deneb_set_reject_job_warnings(true));
    screen_mgr_pop();

    FOR_FIXTURE_ROWS(i, languages, (const char *), "en", "de", "fr", "nl", "zh-Hans", "en-pirate", "en-1337") {
        assert(!locale_set(languages[i]));
        assert(!strcmp(locale_get("settings.touch_sound"), "Touch sounds") == (i == 0));
        assert(!strcmp(locale_get("settings.startup_sound"), "Startup melody") == (i == 0));
        assert(!strcmp(locale_get("settings.job_warnings"), "G-code warnings") == (i == 0));
        screen_mgr_rebuild_stack();
        check_preference("settings.touch_sound", "touch_sound.hint", "tmp/deneb-admin.lock",
                         deneb_startup_sound_enabled);
        check_preference("settings.startup_sound", "startup_sound.hint", "tmp/deneb-maintenance.lock",
                         deneb_touch_sound_enabled);
        check_preference("settings.job_warnings", "job_warnings.hint", "tmp/deneb-admin.lock", NULL);
    }
    close_panel(display);
    CLEAN_PATHS({unlink, RECORD}, {unlink, STARTUP}, {unlink, WARNINGS}, {rmdir, "etc/deneb"}, {rmdir, "etc"},
                {unlink, "tmp/deneb-maintenance.lock"}, {unlink, "tmp/deneb-admin.lock"}, {rmdir, "tmp"},
                {unlink, "locales"}, {chdir, ".."}, {rmdir, dir});
}
