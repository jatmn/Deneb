/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "admin_settings.h"
#include "background_action.h"
#include "locale.h"
#include "screen_mgr.h"
#include "ui_theme.h"
#include <assert.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern const screen_ops_t screen_settings;
const screen_ops_t screen_about, screen_admin, screen_digital_factory, screen_factory_reset,
                   screen_frame_lighting, screen_language, screen_network, screen_nozzle_size;

#define RECORD "etc/deneb/touch-sound"
#define STARTUP "etc/deneb/startup-sound"
#define WARNINGS "etc/deneb/reject-job-warnings"
static atomic_bool hold, external_change;
static atomic_uint writes;
bool __real_deneb_touch_sound_set(bool enabled);
bool __wrap_deneb_touch_sound_set(bool enabled)
{
    ++writes;
    while (atomic_load(&hold))
        usleep(1000);
    bool ok = __real_deneb_touch_sound_set(enabled);
    if (atomic_exchange(&external_change, false))
        assert(__real_deneb_touch_sound_set(!enabled));
    return ok;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    lv_display_flush_ready(display);
}

static lv_obj_t *find(lv_obj_t *parent, const char *text)
{
    if (lv_obj_is_hidden(parent))
        return NULL;
    if (lv_obj_check_type(parent, &lv_label_class) && !strcmp(lv_label_get_text(parent), text))
        return parent;
    for (int i = 0; i < (int)lv_obj_get_child_count(parent); i++) {
        lv_obj_t *label = find(lv_obj_get_child(parent, i), text);
        if (label)
            return label;
    }
    return NULL;
}

static lv_obj_t *button(const char *key)
{
    lv_obj_t *label = find(lv_screen_active(), locale_get(key));
    assert(label);
    lv_obj_t *btn = lv_obj_get_parent(label);
    assert(lv_obj_check_type(btn, &lv_button_class));
    return btn;
}

static void click(lv_obj_t *btn)
{
    assert(!lv_obj_is_disabled(btn));
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
}

static void visible(lv_obj_t *obj)
{
    lv_area_t rect;
    lv_obj_get_coords(obj, &rect);
    assert(rect.x1 >= 0 && rect.x2 < 320 && rect.y1 >= UI_HEADER_H && rect.y2 < 240);
}

static void wait_readback(int expected, bool warning)
{
    bool jobs = !strcmp(screen_mgr_current_name(), "settings.job_warnings");
    lv_obj_t *off = button(jobs ? "job_warnings.warn" : "diagnostics.off");
    lv_obj_t *on = button(jobs ? "job_warnings.reject" : "diagnostics.on");
    for (int i = 0; i < 1000 && lv_obj_is_disabled(on); ++i) {
        usleep(1000);
        lv_tick_inc(101);
        lv_timer_handler();
    }
    assert(!lv_obj_is_disabled(on) && !lv_obj_is_disabled(off));
    lv_obj_update_layout(on);
    visible(off);
    visible(on);
    assert(lv_obj_is_checked(off) == (expected == 0));
    assert(lv_obj_is_checked(on) == (expected == 1));
    assert((find(off, LV_SYMBOL_OK) != NULL) == (expected == 0));
    assert((find(on, LV_SYMBOL_OK) != NULL) == (expected == 1));
    if (expected >= 0) {
        lv_obj_t *chosen = expected ? on : off;
        lv_area_t mark, text, bounds;
        lv_obj_get_coords(find(chosen, LV_SYMBOL_OK), &mark);
        lv_obj_get_coords(lv_obj_get_child(chosen, 0), &text);
        lv_obj_get_coords(chosen, &bounds);
        assert(mark.x2 < text.x1 && text.x2 < bounds.x2);
    }
    lv_obj_t *message = find(lv_screen_active(), locale_get("settings.save_unconfirmed"));
    assert((message != NULL) == warning);
    if (message)
        visible(message);
    if (expected == -1 && !warning)
        assert(find(lv_screen_active(), locale_get("diagnostics.unknown")));
    /* The page reads the setting by itself, and its text needs no scrolling. */
    assert(!find(lv_screen_active(), locale_get("admin.refresh")));
    lv_obj_t *page = lv_obj_get_parent(lv_obj_get_parent(on));
    assert(!lv_obj_get_scroll_bottom(lv_obj_get_child(page, 0)));
    bool melody = !strcmp(screen_mgr_current_name(), "settings.startup_sound");
    assert((jobs ? deneb_reject_job_warnings() :
            melody ? deneb_startup_sound_enabled() : deneb_touch_sound_enabled()) == expected);
}

static void open_page(const char *key)
{
    lv_obj_t *row = button(key);
    lv_obj_update_layout(row);
    assert(lv_obj_get_scroll_top(lv_obj_get_parent(row)) > 0 ||
           lv_obj_get_scroll_bottom(lv_obj_get_parent(row)) > 0);
    lv_obj_scroll_to_view(row, LV_ANIM_OFF);
    lv_obj_update_layout(row);
    visible(row);
    assert(find(row, !strcmp(key, "settings.touch_sound") ? LV_SYMBOL_VOLUME_MID :
                     !strcmp(key, "settings.startup_sound") ? LV_SYMBOL_AUDIO : LV_SYMBOL_WARNING));
    click(row);
    assert(!strcmp(screen_mgr_current_name(), key));
}

static void reopen_page(void)
{
    const char *key = screen_mgr_current_name();
    screen_mgr_pop();
    open_page(key);
}

static void check_record(int expected)
{
    int fd = open(WARNINGS, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    char text[3];
    assert(fd >= 0 && !fstat(fd, &st));
    assert(S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_uid == geteuid() && (st.st_mode & 0777) == 0600);
    assert(read(fd, text, sizeof(text)) == 2 && text[0] == '0' + expected && text[1] == '\n');
    assert(!close(fd) && access("etc/deneb/.reject-job-warnings.tmp", F_OK));
}

int main(int argc, char **argv)
{
    char dir[] = "sound-settings-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    assert(argc == 2 && !symlink(argv[1], "locales"));
    assert(!mkdir("tmp", 0700) && !mkdir("etc", 0700) && !mkdir("etc/deneb", 0700));
    static uint16_t pixels[320 * 40];
    lv_init();
    deneb_fonts_init();
    lv_display_t *display = lv_display_create(320, 240);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, pixels, NULL, sizeof(pixels), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    assert(!locale_init("en"));
    screen_mgr_init();
    screen_mgr_push(&screen_settings);
    open_page("settings.startup_sound");
    wait_readback(0, false);
    assert(access(STARTUP, F_OK));
    screen_mgr_pop();
    open_page("settings.touch_sound");
    wait_readback(0, false);
    assert(!writes && access(RECORD, F_OK));

    hold = true;
    click(button("diagnostics.on"));
    assert(lv_obj_is_disabled(button("diagnostics.off")));
    lv_obj_send_event(button("diagnostics.off"), LV_EVENT_CLICKED, NULL);
    screen_mgr_pop();
    /* The pending sound write must not block or populate the other page. */
    open_page("settings.job_warnings");
    wait_readback(0, false);
    assert(access(WARNINGS, F_OK));
    click(button("job_warnings.reject"));
    wait_readback(1, false);
    check_record(1);
    assert(access(RECORD, F_OK));
    screen_mgr_pop();
    open_page("settings.touch_sound");
    hold = false;
    wait_readback(1, false);
    assert(writes == 1);

    int lock = deneb_background_action_exclusive("tmp/deneb-maintenance.lock");
    assert(lock >= 0);
    click(button("diagnostics.off"));
    wait_readback(1, true);
    assert(!close(lock));
    external_change = true;
    click(button("diagnostics.off"));
    wait_readback(1, true);
    assert(__real_deneb_touch_sound_set(false));
    reopen_page();
    wait_readback(0, false);
    FILE *file = fopen(RECORD, "w");
    assert(file && fputs("invalid", file) >= 0 && !fclose(file));
    reopen_page();
    wait_readback(-1, false);
    click(button("diagnostics.off"));
    wait_readback(0, false);
    assert(writes == 4);
    screen_mgr_pop();

    /* Neither a damaged preference nor a link to Touch sounds grants consent. */
    file = fopen(STARTUP, "w");
    assert(file && fputs("1\nX", file) >= 0 && !fclose(file));
    open_page("settings.startup_sound");
    wait_readback(-1, false);
    click(button("diagnostics.off"));
    wait_readback(0, false);
    assert(!unlink(STARTUP) && !symlink("touch-sound", STARTUP));
    click(button("diagnostics.on"));
    wait_readback(-1, true);
    assert(!unlink(STARTUP) && deneb_touch_sound_enabled() == 0);
    screen_mgr_pop();

    open_page("settings.job_warnings");
    wait_readback(1, false);
    lock = deneb_background_action_exclusive("tmp/deneb-maintenance.lock");
    assert(lock >= 0);
    click(button("job_warnings.warn"));
    wait_readback(1, true);
    assert(!close(lock));
    assert(deneb_set_reject_job_warnings(false));
    reopen_page();
    wait_readback(0, false);
    check_record(0);
    const char *invalid[] = {"", "1", "0\nx", "2\n", "invalid"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        file = fopen(WARNINGS, "w");
        assert(file && fputs(invalid[i], file) >= 0 && !fclose(file));
        reopen_page();
        wait_readback(-1, false);
    }
    click(button("job_warnings.reject"));
    wait_readback(1, false);
    check_record(1);
    assert(!unlink(WARNINGS) && !symlink("touch-sound", WARNINGS));
    click(button("job_warnings.reject"));
    wait_readback(-1, true);
    assert(deneb_touch_sound_enabled() == 0);
    assert(!unlink(WARNINGS) && !link(RECORD, WARNINGS));
    assert(deneb_reject_job_warnings() == -1 && !deneb_set_reject_job_warnings(true));
    assert(!unlink(WARNINGS) && !mkfifo(WARNINGS, 0600));
    assert(deneb_reject_job_warnings() == -1 && !deneb_set_reject_job_warnings(true));
    assert(!unlink(WARNINGS));
    screen_mgr_pop();

    const char *languages[] = {"en", "de", "fr", "nl", "zh-Hans", "en-pirate", "en-1337"};
    for (size_t i = 0; i < sizeof(languages) / sizeof(*languages); ++i) {
        assert(!locale_set(languages[i]));
        assert(!strcmp(locale_get("settings.touch_sound"), "Touch sounds") == (i == 0));
        assert(!strcmp(locale_get("settings.startup_sound"), "Startup melody") == (i == 0));
        assert(!strcmp(locale_get("settings.job_warnings"), "G-code warnings") == (i == 0));
        screen_mgr_rebuild_stack();
        open_page("settings.touch_sound");
        wait_readback(0, false);
        visible(find(lv_screen_active(), locale_get("touch_sound.hint")));
        int held = deneb_background_action_exclusive("tmp/deneb-admin.lock");
        assert(held >= 0);
        click(button("diagnostics.on"));
        wait_readback(0, true);
        assert(!close(held));
        click(button("diagnostics.on"));
        wait_readback(1, false);
        assert(deneb_startup_sound_enabled() == 0);
        click(button("diagnostics.off"));
        wait_readback(0, false);
        screen_mgr_pop();
        open_page("settings.startup_sound");
        wait_readback(0, false);
        visible(find(lv_screen_active(), locale_get("startup_sound.hint")));
        held = deneb_background_action_exclusive("tmp/deneb-maintenance.lock");
        assert(held >= 0);
        click(button("diagnostics.on"));
        wait_readback(0, true);
        assert(!close(held));
        click(button("diagnostics.on"));
        wait_readback(1, false);
        assert(deneb_touch_sound_enabled() == 0);
        click(button("diagnostics.off"));
        wait_readback(0, false);
        screen_mgr_pop();
        open_page("settings.job_warnings");
        wait_readback(0, false);
        visible(find(lv_screen_active(), locale_get("job_warnings.hint")));
        held = deneb_background_action_exclusive("tmp/deneb-admin.lock");
        assert(held >= 0);
        click(button("job_warnings.reject"));
        wait_readback(0, true);
        assert(!close(held));
        click(button("job_warnings.reject"));
        wait_readback(1, false);
        check_record(1);
        click(button("job_warnings.warn"));
        wait_readback(0, false);
        check_record(0);
        screen_mgr_pop();
    }
    lv_display_delete(display);
    locale_deinit();
    lv_deinit();
    assert(!unlink(RECORD) && !unlink(STARTUP) && !unlink(WARNINGS));
    assert(!rmdir("etc/deneb") && !rmdir("etc"));
    assert(!unlink("tmp/deneb-maintenance.lock") && !unlink("tmp/deneb-admin.lock") && !rmdir("tmp"));
    assert(!unlink("locales") && !chdir("..") && !rmdir(dir));
    return 0;
}
