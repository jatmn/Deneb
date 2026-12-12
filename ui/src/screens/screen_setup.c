/* SPDX-License-Identifier: MPL-2.0 */
#include "screen_setup.h"
#include "screen_mgr.h"
#include "storage_prompt.h"
#include "ui_theme.h"
#include "background_action.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef DENEB_SETUP_DIR
#define DENEB_SETUP_DIR "/etc/deneb"
#endif
#ifndef DENEB_SETUP_LOCK
#define DENEB_SETUP_LOCK "/tmp/deneb-maintenance.lock"
#endif

/* The file name versions the marker. A zero-length file needs no payload
 * write and can be published atomically without replacing any settings. */
#define SETUP_MARKER "setup-v1.complete"

static int open_settings(void)
{
    int dir = open(DENEB_SETUP_DIR, O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    struct stat st;
    if (dir >= 0 && (fstat(dir, &st) || st.st_uid != geteuid() || (st.st_mode & 022))) {
        close(dir);
        return -1;
    }
    return dir;
}

static bool marker_present(int dir)
{
    struct stat st;
    return !fstatat(dir, SETUP_MARKER, &st, AT_SYMLINK_NOFOLLOW) &&
           S_ISREG(st.st_mode) && !st.st_size && st.st_nlink == 1 &&
           st.st_uid == geteuid() && !(st.st_mode & 077);
}

static bool setup_complete(void)
{
    int dir = open_settings();
    if (dir < 0)
        return false;
    bool complete = marker_present(dir);
    close(dir);
    return complete;
}

static bool save_setup(void)
{
    int lock = deneb_background_action_share(DENEB_SETUP_LOCK);
    if (lock < 0)
        return false;
    bool saved = false;
    int dir = open_settings();
    if (dir >= 0) {
        int fd = openat(dir, SETUP_MARKER,
                        O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0) {
            int synced = fsync(fd);
            saved = !close(fd) && !synced && !fsync(dir) && marker_present(dir);
        } else if (errno == EEXIST) {
            saved = marker_present(dir);
        }
        close(dir);
    }
    close(lock);
    return saved;
}

extern const screen_ops_t screen_home;
extern const screen_ops_t screen_language;
extern const screen_ops_t screen_status;

typedef enum { WELCOME, CARD, TRUST, UNSAVED } setup_page_t;
static setup_page_t page;
static bool active;
static const screen_ops_t setup_screen;

static void enter_status(void)
{
    active = false;
    screen_mgr_replace(&screen_home);
    screen_mgr_push(&screen_status);
}

static void left_click(lv_event_t *event)
{
    (void)event;
    if (page == WELCOME) {
        screen_mgr_push(&screen_language);
        return;
    }
    if (page == UNSAVED) {
        enter_status();
        return;
    }
    page = page == CARD ? WELCOME : CARD;
    screen_mgr_replace(&setup_screen);
}

static void right_click(lv_event_t *event)
{
    (void)event;
    if (page == WELCOME)
        page = CARD;
    else if (page == CARD)
        page = TRUST;
    else if (save_setup()) {
        enter_status();
        return;
    } else
        page = UNSAVED;
    screen_mgr_replace(&setup_screen);
}

static lv_obj_t *setup_create(void)
{
    const char *title_key = "setup.welcome";
    const char *message = locale_get("setup.intro");
    const char *left_key = "settings.language";
    const char *right_key = "setup.next";
    bool warn = false;

    if (page == CARD) {
        title_key = "setup.card";
        message = storage_prompt(deneb_sd_prepare());
        if (message)
            warn = true;
        else
            message = locale_get("setup.card_ready");
        left_key = "setup.back";
    } else if (page == TRUST) {
        title_key = "setup.network";
        message = locale_get("setup.trust");
        left_key = "setup.back";
        right_key = "setup.finish";
    } else if (page == UNSAVED) {
        title_key = "setup.unsaved";
        message = locale_get("setup.session");
        left_key = "setup.skip";
        right_key = "setup.retry";
        warn = true;
    }

    lv_obj_t *root = ui_create_screen(12, 0, false);
    lv_obj_t *title = lv_label_create(root);
    lv_label_set_text(title, locale_get(title_key));
    lv_obj_set_style_text_font(title, &deneb_font_16, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 2, 5);
    if (page != UNSAVED) {
        lv_obj_t *step = lv_label_create(root);
        lv_label_set_text_fmt(step, "%d / 3", (int)page + 1);
        lv_obj_set_style_text_font(step, &deneb_font_12, 0);
        lv_obj_set_style_text_color(step, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
        lv_obj_align(step, LV_ALIGN_TOP_RIGHT, -2, 7);
    }
    lv_obj_t *body = lv_label_create(root);
    lv_obj_set_width(body, 288);
    lv_label_set_long_mode(body, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(body, message);
    lv_obj_set_style_text_font(body, &deneb_font_14, 0);
    lv_obj_set_style_text_color(body, lv_color_hex(warn ? UI_COLOR_WARN : UI_COLOR_TEXT), 0);
    lv_obj_align(body, LV_ALIGN_TOP_LEFT, 2, 42);

    lv_obj_t *left = ui_create_btn(root, 142, 40, locale_get(left_key),
                                   &deneb_font_14, UI_BTN_DEFAULT, left_click, NULL, NULL);
    lv_obj_align(left, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t *right = ui_create_btn(root, 142, 40, locale_get(right_key),
                                    &deneb_font_14, UI_BTN_PRIMARY, right_click, NULL, NULL);
    lv_obj_align(right, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    return root;
}

static const screen_ops_t setup_screen = {
    .name = "setup.title",
    .create = setup_create,
    .show_back = false,
};

bool deneb_setup_begin(void)
{
    if (setup_complete())
        return false;
    active = true;
    page = WELCOME;
    screen_mgr_push(&setup_screen);
    return true;
}

bool deneb_setup_active(void)
{
    return active;
}
