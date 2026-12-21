/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "digital_factory_transfer.h"
#include "drivers/fb_driver.h"
#include "locale.h"
#include "screen_mgr.h"
#include "ui_theme.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static lv_obj_t *page(void) { return ui_create_screen(4, 4, false); }

static const screen_ops_t home = {.name = "app.name", .create = page};
static const screen_ops_t status = {.name = "menu.status", .create = page, .show_back = true};
static const screen_ops_t df = {.name = "settings.digital_factory", .create = page, .show_back = true};
static const screen_ops_t conflict = {.name = "print_conflict.title", .create = page};

static void publish(int fd, deneb_df_transfer_t state)
{
    struct timespec now;
    assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    deneb_df_transfer_record_t record = {state, (uint32_t)now.tv_sec};
    assert(pwrite(fd, &record, sizeof(record), 0) == sizeof(record));
}

int main(int argc, char **argv)
{
    assert(argc == 2 && chdir(argv[1]) == 0);
    int fd = open(DENEB_DF_TRANSFER_FILE, O_CREAT | O_TRUNC | O_WRONLY | O_NOFOLLOW, 0600);
    assert(fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0);
    lv_init();
    deneb_fonts_init();
    assert(!fb_driver_init() && !locale_init("en"));
    screen_mgr_init();
    screen_mgr_push(&home);
    screen_mgr_push(&status);
    lv_obj_t *bar = lv_obj_get_child(lv_screen_active(), 0);
    lv_obj_t *back = lv_obj_get_child(bar, 0);
    lv_obj_t *title = lv_obj_get_child(bar, 1);

    const char *langs[] = {"en", "de", "fr", "nl", "zh-Hans", "en-pirate", "en-1337"};
    const char *keys[] = {NULL, "digital_factory.receiving", "digital_factory.receive_failed",
                          "digital_factory.check_jobs"};
    const char *english[] = {NULL, "Receiving print", "Transfer failed", "Unconfirmed. Check Jobs"};
    for (size_t i = 0; i < sizeof(langs) / sizeof(langs[0]); i++) {
        assert(!locale_set(langs[i]));
        screen_mgr_rebuild_stack();
        assert(!strcmp(lv_label_get_text(title), locale_get(status.name)));
        for (int state = DENEB_DF_TRANSFER_RECEIVING; state <= DENEB_DF_TRANSFER_UNCONFIRMED; state++) {
            publish(fd, state);
            for (int poll = 0; poll < 2; poll++) {
                lv_tick_inc(60000);
                assert(lv_display_get_inactive_time(lv_display_get_default()) >= 60000);
                screen_mgr_update_transfer(true);
                assert(lv_display_get_inactive_time(lv_display_get_default()) == 0);
            }
            lv_refr_now(NULL);
            assert(strstr(lv_label_get_text(title), locale_get("digital_factory.title")));
            const char *message = locale_get(keys[state]);
            assert(strcmp(message, keys[state]) && strstr(lv_label_get_text(title), message));
            assert((strcmp(message, english[state]) == 0) == (i == 0));
            lv_area_t label, button;
            lv_obj_get_coords(title, &label);
            lv_obj_get_coords(back, &button);
            fprintf(stderr, "%s [%d,%d]\n", lv_label_get_text(title), label.x1, label.x2);
            assert(label.x1 > button.x2 && label.x2 < UI_SCREEN_W);
            assert(label.y1 >= 0 && label.y2 < UI_HEADER_H);
            assert(!lv_obj_is_hidden(back) && screen_mgr_depth() == 2);
        }
    }

    /* A job, Stop request or plate prompt suppresses even a live record. */
    screen_mgr_update_transfer(false);
    assert(!strcmp(lv_label_get_text(title), locale_get(status.name)));
    assert(lv_obj_get_style_text_font(title, 0) == &deneb_font_14);
    screen_mgr_update_transfer(true);
    lv_obj_send_event(back, LV_EVENT_CLICKED, NULL);
    assert(screen_mgr_depth() == 1 && !strcmp(lv_label_get_text(title), locale_get(home.name)));
    screen_mgr_update_transfer(true);
    assert(strstr(lv_label_get_text(title), locale_get(keys[DENEB_DF_TRANSFER_UNCONFIRMED])));
    assert(lv_obj_is_hidden(back));

    screen_mgr_push(&conflict);
    screen_mgr_update_transfer(true);
    assert(!strcmp(lv_label_get_text(title), locale_get(conflict.name)));
    screen_mgr_replace(&df);
    screen_mgr_update_transfer(true);
    assert(strstr(lv_label_get_text(title), locale_get(keys[DENEB_DF_TRANSFER_UNCONFIRMED])));
    assert(!close(fd));
    screen_mgr_update_transfer(true);
    assert(!strcmp(lv_label_get_text(title), locale_get(df.name)));
    assert(!unlink(DENEB_DF_TRANSFER_FILE));
    fb_driver_deinit();
    lv_deinit();
    locale_deinit();
    return 0;
}
