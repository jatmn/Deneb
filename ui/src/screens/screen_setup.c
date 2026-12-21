/* SPDX-License-Identifier: MPL-2.0 */
#include "screen_setup.h"
#include "screen_image_reset.h"
#include "screen_mgr.h"
#include "storage_prompt.h"
#include "ui_theme.h"
#include "background_action.h"

#include <stdio.h>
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

/* The file name versions the marker. Only an empty file with the final
 * permissions counts as complete. */
#define SETUP_MARKER "setup-v1.complete"
#define SETUP_COMPLETE_MODE 0600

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

enum marker_state { MARKER_MISSING, MARKER_VALID, MARKER_CORRUPT, MARKER_UNSAFE };

static enum marker_state classify_marker(const struct stat *st)
{
    if (!S_ISREG(st->st_mode) || st->st_nlink != 1 ||
        st->st_uid != geteuid() || (st->st_mode & 022))
        return MARKER_UNSAFE;
    return st->st_size || (st->st_mode & 07777) != SETUP_COMPLETE_MODE
        ? MARKER_CORRUPT : MARKER_VALID;
}

static enum marker_state marker_status(int dir)
{
    struct stat st;
    if (fstatat(dir, SETUP_MARKER, &st, AT_SYMLINK_NOFOLLOW))
        return errno == ENOENT ? MARKER_MISSING : MARKER_UNSAFE;
    return classify_marker(&st);
}

static bool setup_complete(void)
{
    int dir = open_settings();
    if (dir < 0)
        return false;
    bool complete = marker_status(dir) == MARKER_VALID;
    close(dir);
    return complete;
}

static bool publish_marker(int dir)
{
    enum marker_state state = marker_status(dir);
    if (state == MARKER_VALID)
        return true;
    if (state == MARKER_UNSAFE)
        return false;
    /* Remove only a corrupt marker in the trusted directory. Interruption
     * here leaves setup incomplete. Never truncate or follow a replacement. */
    if (state == MARKER_CORRUPT && unlinkat(dir, SETUP_MARKER, 0))
        return false;
    /* A respawn during either sync must see an unfinished marker. Publish
     * through the original descriptor only after its directory entry is synced. */
    int fd = openat(dir, SETUP_MARKER,
                    O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0000);
    if (fd < 0)
        return false;
    struct stat created, current;
    bool identified = !fstat(fd, &created);
    bool synced = identified && !fsync(fd) && !fsync(dir) &&
                  !fchmod(fd, SETUP_COMPLETE_MODE) && !fsync(fd);
    if (!close(fd) && synced && marker_status(dir) == MARKER_VALID)
        return true;

    /* A failed save must not skip the wizard on a service restart.
     * Only roll back the file we created in this trusted directory. */
    if (identified && !fstatat(dir, SETUP_MARKER, &current, AT_SYMLINK_NOFOLLOW) &&
        created.st_dev == current.st_dev && created.st_ino == current.st_ino &&
        !unlinkat(dir, SETUP_MARKER, 0))
        fsync(dir);
    return false;
}

static bool save_setup(void)
{
    int lock = deneb_background_action_share(DENEB_SETUP_LOCK);
    if (lock < 0)
        return false;
    bool saved = false;
    int dir = open_settings();
    if (dir >= 0) {
        saved = publish_marker(dir);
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
#ifndef DENEB_RAM_PREVIEW
static storage_offer_t card_offer;
#ifdef BACKEND_COMM_STUB
static deneb_sd_state_t example_card;
#endif

static const char *setup_card_prompt(void)
{
#ifdef BACKEND_COMM_STUB
    if (example_card == DENEB_SD_CHANGED) {
        card_offer.use = card_offer.reformat = 1;
        return locale_get("storage.replace");
    }
    if (example_card == DENEB_SD_PREPARING || example_card == DENEB_SD_READY)
        return storage_prompt(example_card);
#endif
    return storage_offer_prompt(&card_offer);
}

static void use_card(lv_event_t *event)
{
    lv_obj_t *body = lv_event_get_user_data(event);
    bool ready = storage_use_offer(&card_offer);
    lv_label_set_text(body, locale_get(ready ? "setup.card_ready" : "storage.failed"));
    lv_obj_set_style_text_color(body, lv_color_hex(ready ? UI_COLOR_TEXT : UI_COLOR_WARN), 0);
}

#endif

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

#ifdef DENEB_RAM_PREVIEW
    char storage[192];
    message = "RAM preview. Try the menus and language. Settings last until reboot. Printing, motion and heating are disabled.";
#else
    card_offer = (storage_offer_t){0};
#endif
    if (page == CARD) {
        title_key = "setup.card";
#ifdef DENEB_RAM_PREVIEW
        deneb_sd_info_t info = {0};
        deneb_sd_state_t state = deneb_sd_inspect(&info, false);
        if (info.sectors) {
            char size[24], count[12], details[96];
            snprintf(size, sizeof(size), "%u MiB", (unsigned)(info.sectors / 2048));
            snprintf(count, sizeof(count), "%u", info.partitions);
            locale_format_ss(details, sizeof(details), "preview.card_info_fmt", size, count);
            if (state == DENEB_SD_READY && info.data_partition)
                snprintf(storage, sizeof(storage), "%s\n%s %u", details,
                         locale_get("admin.card_ready"), info.data_partition);
            else
                snprintf(storage, sizeof(storage), "%s\n%s", details, locale_get("admin.card_idle"));
            message = storage;
        } else {
            message = locale_get(state == DENEB_SD_MISSING ? "admin.card_missing" : "admin.no_preview");
            warn = true;
        }
#else
        message = setup_card_prompt();
        if (message)
            warn = true;
        else
            message = locale_get("setup.card_ready");
#endif
        left_key = "setup.back";
    } else if (page == TRUST) {
        title_key = "setup.network";
#ifdef DENEB_RAM_PREVIEW
        message = "SSH and Web are off. Start the read-only Web dashboard only on a trusted network. Anyone on it can see live status.";
#else
        message = locale_get("setup.trust");
#endif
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

#ifndef DENEB_RAM_PREVIEW
    lv_obj_t *choices = storage_choices(&card_offer, &setup_screen, root, body,
                                       288, 36, &deneb_font_14, use_card);
    if (choices)
        lv_obj_align(choices, LV_ALIGN_BOTTOM_MID, 0, -48);
#endif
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

#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
/* Render one setup step without starting the wizard, inspecting media
 * or saving the completion marker. */
static lv_obj_t *setup_example(setup_page_t step, deneb_sd_state_t card)
{
    setup_page_t previous = page;
    example_card = card;
    page = step;
    lv_obj_t *root = setup_create();
    page = previous;
    example_card = DENEB_SD_UNKNOWN;
    card_offer = (storage_offer_t){0};
    return root;
}

static lv_obj_t *welcome_example(void) { return setup_example(WELCOME, DENEB_SD_UNKNOWN); }
static lv_obj_t *ready_example(void) { return setup_example(CARD, DENEB_SD_READY); }
static lv_obj_t *first_example(void) { return setup_example(CARD, DENEB_SD_PREPARING); }
static lv_obj_t *replace_example(void) { return setup_example(CARD, DENEB_SD_CHANGED); }
static lv_obj_t *trust_example(void) { return setup_example(TRUST, DENEB_SD_UNKNOWN); }
static lv_obj_t *unsaved_example(void) { return setup_example(UNSAVED, DENEB_SD_UNKNOWN); }

const screen_ops_t screen_setup_welcome_example = {
    .name = "setup.title", .create = welcome_example
};
const screen_ops_t screen_setup_ready_example = {
    .name = "setup.title", .create = ready_example
};
const screen_ops_t screen_setup_card_example = {
    .name = "setup.title", .create = first_example
};
const screen_ops_t screen_replace_card_example = {
    .name = "setup.title", .create = replace_example
};
const screen_ops_t screen_setup_network_example = {
    .name = "setup.title", .create = trust_example
};
const screen_ops_t screen_setup_unsaved_example = {
    .name = "setup.title", .create = unsaved_example
};
#endif

bool deneb_setup_begin(void)
{
#ifndef DENEB_RAM_PREVIEW
    deneb_reset_button_init();
#endif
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

bool deneb_setup_ready(void)
{
    return !active && setup_complete();
}
