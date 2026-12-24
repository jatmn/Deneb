/* SPDX-License-Identifier: MPL-2.0 */
/* The Web pairing code on the touchscreen, from the Access and storage button
 * to the check that the Web API makes. Only the boot clock is simulated. The code
 * is saved in a temporary directory. */
#undef NDEBUG
#include "admin_settings.h"
#include "locale.h"
#include "screen_mgr.h"
#include "sd_card.h"
#include "ui_theme.h"
#include "web_pairing.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern const screen_ops_t screen_admin, screen_web_pair;
const screen_ops_t screen_sd_format;

static atomic_int pages;
int deneb_ssh_running(void) { return 0; }
bool deneb_ssh_set(bool enabled) { (void)enabled; return true; }
int deneb_web_pages_enabled(void) { return pages; }
static atomic_bool switch_fails;
bool deneb_web_pages_set(bool enabled)
{
    if (switch_fails)
        return false;
    pages = enabled;
    return true;
}
deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *info, bool enroll)
{
    (void)info;
    (void)enroll;
    return DENEB_SD_MISSING;
}
bool deneb_sd_format_plan(deneb_sd_layout_t *layout) { (void)layout; return false; }

static atomic_int later;
int __real_clock_gettime(clockid_t clock, struct timespec *now);
int __wrap_clock_gettime(clockid_t clock, struct timespec *now)
{
    if (clock != CLOCK_BOOTTIME)
        return __real_clock_gettime(clock, now);
    *now = (struct timespec){.tv_sec = 1000 + later};
    return 0;
}

static atomic_bool hold, creating;
ssize_t __real_getrandom(void *buffer, size_t size, unsigned flags);
ssize_t __wrap_getrandom(void *buffer, size_t size, unsigned flags)
{
    creating = true;
    while (hold)
        usleep(1000);
    return __real_getrandom(buffer, size, flags);
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}

static void tick(void)
{
    usleep(1000);
    lv_tick_inc(251);
    lv_timer_handler();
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

static bool says(const char *key) { return find(lv_screen_active(), locale_get(key)) != NULL; }

/* The code on the display, visible or not. An empty string if none is left. */
static bool find_code(lv_obj_t *parent, char code[17])
{
    if (lv_obj_check_type(parent, &lv_label_class)) {
        const char *text = lv_label_get_text(parent);
        if (strlen(text) == 19 && strspn(text, "0123456789abcdef ") == 19) {
            for (int i = 0; i < 4; i++) {
                assert(!i || text[5 * i - 1] == ' ');
                memcpy(code + 4 * i, text + 5 * i, 4);
            }
            code[16] = '\0';
            assert(!strchr(code, ' '));
            return true;
        }
    }
    for (int i = 0; i < (int)lv_obj_get_child_count(parent); i++)
        if (find_code(lv_obj_get_child(parent, i), code))
            return true;
    code[0] = '\0';
    return false;
}

static lv_obj_t *button(const char *key)
{
    lv_obj_t *label = find(lv_screen_active(), locale_get(key));
    assert(label);
    lv_obj_t *btn = lv_obj_get_parent(label);
    assert(lv_obj_check_type(btn, &lv_button_class));
    lv_obj_update_layout(btn);
    assert(lv_obj_get_width(label) <= lv_obj_get_content_width(btn));
    return btn;
}

static void tap(const char *key)
{
    lv_obj_t *btn = button(key);
    assert(!lv_obj_is_disabled(btn));
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
}

/* Nothing on the page may be cut off or cover the line below it. */
static void check_layout(void)
{
    lv_obj_t *page = lv_obj_get_child(lv_screen_active(), -1), *card = lv_obj_get_child(page, 0);
    lv_obj_update_layout(page);
    assert(lv_obj_get_scroll_bottom(page) <= 0 && lv_obj_get_scroll_bottom(card) <= 0);
    lv_area_t area;
    int32_t below = UI_HEADER_H;
    for (int i = 0; i < (int)lv_obj_get_child_count(card); i++) {
        lv_obj_t *label = lv_obj_get_child(card, i);
        if (lv_obj_is_hidden(label))
            continue;
        lv_obj_get_coords(label, &area);
        assert(area.x1 >= 0 && area.x2 < 320 && area.y1 >= below);
        below = area.y2 + 1;
    }
    lv_obj_get_coords(button("pair.new"), &area);
    assert(area.y1 >= below && area.y2 < 240);
}

/* Wait for the answer. An empty code means that it was a failure. */
static void answer(char code[17])
{
    for (int i = 0; i < 2000 && lv_obj_is_disabled(button("pair.new")); i++)
        tick();
    assert(!lv_obj_is_disabled(button("pair.new")));
    bool found = find_code(lv_screen_active(), code);
    assert(found == says("pair.hint") && found == !says("pair.failed"));
    check_layout();
}

/* The button waits for the switch and then follows its result. */
static void switch_pages(const char *shown, bool works)
{
    char text[64];
    snprintf(text, sizeof(text), "%s    %s", locale_get("admin.web_ui"), locale_get(shown));
    lv_obj_t *web = lv_obj_get_parent(find(lv_screen_active(), text));
    switch_fails = !works;
    lv_obj_send_event(web, LV_EVENT_CLICKED, NULL);
    assert(lv_obj_is_disabled(button("admin.pair")));
    for (int i = 0; i < 2000 && lv_obj_is_disabled(web); i++)
        tick();
    assert(!lv_obj_is_disabled(web));
    assert(lv_obj_is_disabled(button("admin.pair")) == !pages);
}

static void open_code(char code[17])
{
    tap("admin.pair");
    assert(!strcmp(screen_mgr_current_name(), "admin.pair"));
    answer(code);
}

static bool valid_for(const char *time)
{
    char text[96];
    assert(!locale_format_s(text, sizeof(text), "pair.valid_fmt", time));
    return find(lv_screen_active(), text) != NULL;
}

static void check_ended(void)
{
    char code[17];
    tick();
    assert(!find_code(lv_screen_active(), code));
    assert(says("pair.ended") && !says("pair.hint"));
    check_layout();
}

static lv_obj_t *cover_create(void) { return ui_create_screen(0, 0, false); }
static const screen_ops_t cover = {.name = "notice.title", .create = cover_create};

int main(int argc, char **argv)
{
    char dir[] = "web-pair-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    assert(argc == 2 && !symlink(argv[1], "locales"));
    static uint16_t pixels[320 * 40];
    lv_init();
    deneb_fonts_init();
    lv_display_t *display = lv_display_create(320, 240);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, pixels, NULL, sizeof(pixels), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    assert(!locale_init("en"));
    screen_mgr_init();
    screen_mgr_push(&screen_admin);

    /* A code is of no use while the Web pages are off. */
    for (int i = 0; i < 2000 && !says("admin.card_missing"); i++)
        tick();
    assert(says("admin.card_missing") && lv_obj_is_disabled(button("admin.pair")));
    pages = 1;
    tap("admin.refresh");
    for (int i = 0; i < 2000 && lv_obj_is_disabled(button("admin.pair")); i++)
        tick();
    switch_pages("admin.on", false);
    switch_pages("admin.on", true);
    switch_pages("admin.off", true);
    assert(pages && access(DENEB_WEB_PAIR_PATH, F_OK));

    /* The Web API accepts the code on the screen once. */
    char code[17], other[17];
    struct stat st;
    open_code(code);
    assert(code[0] && valid_for("5:00"));
    assert(!stat(DENEB_WEB_PAIR_PATH, &st) && (st.st_mode & 0777) == 0600);
    assert(!web_pair_consume("0123456789abcdeg"));
    tick();
    assert(find_code(lv_screen_active(), other) && !strcmp(other, code));
    assert(web_pair_consume(code));
    check_ended();
    assert(!web_pair_consume(code));

    /* Each new code replaces the last one, wherever it comes from. */
    tap("pair.new");
    answer(code);
    tap("pair.new");
    answer(other);
    assert(code[0] && other[0] && strcmp(code, other));
    assert(!web_pair_consume(code) && web_pair_remaining(other) > 0);
    assert(!web_pair_create(code)); /* deneb-api --pair */
    check_ended();
    assert(!web_pair_consume(other) && web_pair_consume(code));

    /* Nobody touches the screen until the time is up. */
    tap("pair.new");
    answer(code);
    later += 299;
    tick();
    assert(find_code(lv_screen_active(), other) && valid_for("0:01"));
    later += 1;
    check_ended();
    assert(!web_pair_consume(code));

    /* A notice covers the page until the time is up. */
    tap("pair.new");
    answer(code);
    screen_mgr_push(&cover);
    later += 300;
    screen_mgr_pop();
    assert(!find_code(lv_screen_active(), other) && says("pair.ended"));

    /* Leaving the page removes the code. A person who wrote it down can
     * still use it. */
    tap("pair.new");
    answer(code);
    screen_mgr_pop();
    assert(!find_code(lv_screen_active(), other));
    assert(web_pair_consume(code));

    /* A code that arrives after the page has closed stays off the screen. */
    hold = true;
    creating = false;
    tap("admin.pair");
    while (!creating)
        usleep(1000);
    screen_mgr_pop();
    hold = false;
    for (int i = 0; i < 2000 && access(DENEB_WEB_PAIR_PATH, F_OK); i++)
        usleep(1000);
    for (int i = 0; i < 20; i++)
        tick();
    assert(!find_code(lv_screen_active(), other));
    open_code(code);
    assert(web_pair_consume(code));
    screen_mgr_pop();

    /* A failure in any language shows no code, and the next attempt works. */
    const char *languages[] = {"en", "de", "fr", "nl", "zh-Hans", "en-pirate", "en-1337"};
    for (size_t i = 0; i < sizeof(languages) / sizeof(*languages); ++i) {
        assert(!locale_set(languages[i]));
        assert(!strcmp(locale_get("admin.pair"), "Web UI pairing code") == (i == 0));
        screen_mgr_rebuild_stack();
        for (int j = 0; j < 2000 && lv_obj_is_disabled(button("admin.pair")); j++)
            tick();
        assert(!mkdir(DENEB_WEB_PAIR_PATH, 0700));
        open_code(code);
        assert(!code[0] && says("pair.failed"));
        assert(!rmdir(DENEB_WEB_PAIR_PATH));
        tap("pair.new");
        answer(code);
        assert(code[0] && web_pair_consume(code));
        check_ended();
        screen_mgr_pop();
    }
    lv_display_delete(display);
    locale_deinit();
    lv_deinit();
    assert(!unlink("locales") && !chdir("..") && !rmdir(dir));
    return 0;
}
