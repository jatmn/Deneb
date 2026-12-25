/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * One-time notices: a print that a restart or power loss interrupted,
 * heaters that the print service turned off because nobody used them, and
 * the first start of a new firmware version. All only inform. None offers
 * to resume a print or to heat, and dismissal sends no motion or heat.
 */

#include "screen_mgr.h"
#include "screen_notice.h"
#include "locale.h"
#include "ui_theme.h"
#include "lvgl.h"
#include "backend_comm.h"
#include "command_format.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef enum { NOTICE_NONE, NOTICE_INTERRUPTED, NOTICE_HEAT_OFF, NOTICE_UPDATE } notice_kind_t;

static deneb_update_notice_t update;
static bool update_pending;
static notice_kind_t kind;
static deneb_print_record_t record;
static int record_state;
/* Set by a confirmed dismissal until a status frame without the flag. */
static bool interrupted_dismissed;
/* The service drops its ID when a heater is set again. */
static uint64_t heat_off_shown, heat_off_dismissed;

void notice_screen_check_update(void)
{
#if defined(DENEB_IMAGE_BOOT) && !defined(DENEB_STATUS_ONLY)
    int dir = open(DENEB_UPDATE_NOTICE_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0)
        return;
    update_pending = deneb_update_notice_check(dir, &update) == 1;
    close(dir);
#endif
}

static bool interrupted_pending(void)
{
    const printer_state_t *state = backend_get_state();
    bool flagged = state && state->connected && state->print_interrupted;
    if (!flagged)
        interrupted_dismissed = false;
    /* The next status frame can trail the reply. Do not reopen meanwhile. */
    return flagged && !interrupted_dismissed;
}

static uint64_t heat_off_pending(void)
{
    const printer_state_t *state = backend_get_state();
    uint64_t id = state && state->connected ? state->heat_off_id : 0;
    return id != heat_off_dismissed ? id : 0;
}

static bool update_still_pending(void)
{
#if defined(DENEB_IMAGE_BOOT) && !defined(DENEB_STATUS_ONLY)
    /* The API removes this record on dismissal. Only a missing entry in
     * the accessible settings directory confirms that it is gone. */
    if (update_pending) {
        int dir = open(DENEB_UPDATE_NOTICE_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dir >= 0) {
            struct stat st;
            if (fstatat(dir, DENEB_UPDATE_NOTICE_NAME, &st, AT_SYMLINK_NOFOLLOW) && errno == ENOENT)
                update_pending = false;
            close(dir);
        }
    }
#endif
    return update_pending;
}

bool notice_screen_pending(void)
{
    return interrupted_pending() || heat_off_pending() || update_still_pending();
}

bool notice_screen_close_if_cleared(void)
{
    if (kind == NOTICE_INTERRUPTED) {
        const printer_state_t *state = backend_get_state();
        if (!state || !state->connected || !state->print_interrupted_known ||
            state->print_interrupted)
            return false;
    } else if (kind == NOTICE_HEAT_OFF) {
        const printer_state_t *state = backend_get_state();
        if (!state || !state->connected || state->heat_off_id == heat_off_shown)
            return false;
    } else if (kind != NOTICE_UPDATE || update_still_pending()) {
        return false;
    }
    screen_mgr_pop();
    return true;
}

static void dismiss_cb(lv_event_t *e)
{
    (void)e;
    if (notice_screen_close_if_cleared())
        return;
    if (kind == NOTICE_INTERRUPTED) {
        /* A failed request leaves dismissal unconfirmed until a live clear. */
        if (backend_send_command(DENEB_COMMAND_VERB_DISMISS_NOTICE, "{}") != 0)
            return;
        interrupted_dismissed = true;
    } else if (kind == NOTICE_HEAT_OFF) {
        heat_off_dismissed = heat_off_shown;
    } else if (kind == NOTICE_UPDATE) {
#if defined(DENEB_IMAGE_BOOT) && !defined(DENEB_STATUS_ONLY)
        int dir = open(DENEB_UPDATE_NOTICE_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dir >= 0) {
            (void)deneb_update_notice_dismiss(dir);
            close(dir);
        }
#endif
        /* Hide it for this run even if the file could not be removed. */
        update_pending = false;
    }
    screen_mgr_pop();
}

static lv_obj_t *text(lv_obj_t *parent, const char *value, uint32_t color,
                      const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_width(label, 276);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(label, font, 0);
    lv_label_set_text(label, value);
    return label;
}

static void interrupted_body(lv_obj_t *body)
{
    char line[256];
    if (record_state == 1) {
        lv_obj_t *name = text(body, record.file, UI_COLOR_TEXT, &deneb_font_14);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
        char progress[16];
        snprintf(progress, sizeof(progress), "%d%%", record.progress_tenths / 10);
        locale_format_s(line, sizeof(line), "notice.interrupted_progress_fmt", progress);
        text(body, line, UI_COLOR_TEXT_DIM, &deneb_font_12);
    }
    text(body, locale_get("notice.interrupted_body"), UI_COLOR_TEXT, &deneb_font_12);
}

static void update_body(lv_obj_t *body)
{
    char line[256];
    locale_format_ss(line, sizeof(line), "notice.updated_fmt", update.version, update.previous);
    text(body, line, UI_COLOR_TEXT, &deneb_font_14);
}

static lv_obj_t *render(void)
{
    bool warn = kind == NOTICE_INTERRUPTED || kind == NOTICE_HEAT_OFF;
    uint32_t accent = warn ? UI_COLOR_WARN : UI_COLOR_CYAN;
    lv_obj_t *screen = ui_create_screen(8, 0, false);
    lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(screen, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *card = ui_create_card(screen, 304, 192, 10);
    lv_obj_set_style_border_color(card, lv_color_hex(accent), 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(card, 4, 0);

    char title[96];
    snprintf(title, sizeof(title), "%s %s", warn ? LV_SYMBOL_WARNING : LV_SYMBOL_OK,
             locale_get(kind == NOTICE_INTERRUPTED ? "notice.interrupted_title" :
                        warn ? "notice.heat_off_title" : "notice.updated_title"));
    text(card, title, accent, &deneb_font_16);

    lv_obj_t *body = ui_create_transparent_box(card, 280, 1);
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(body, 4, 0);
    lv_obj_set_scrollable(body, true);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    if (kind == NOTICE_INTERRUPTED)
        interrupted_body(body);
    else if (kind == NOTICE_HEAT_OFF)
        text(body, locale_get(backend_get_state()->is_paused ? "notice.heat_off_paused" :
                                                               "notice.heat_off_body"),
             UI_COLOR_TEXT, &deneb_font_14);
    else
        update_body(body);

    ui_create_btn(card, 144, 34, locale_get("notice.dismiss"), &deneb_font_14,
                  UI_BTN_DEFAULT, dismiss_cb, NULL, NULL);
    return screen;
}

static lv_obj_t *notice_create(void)
{
    heat_off_shown = heat_off_pending();
    kind = interrupted_pending() ? NOTICE_INTERRUPTED :
           heat_off_shown ? NOTICE_HEAT_OFF :
           update_pending ? NOTICE_UPDATE : NOTICE_NONE;
    if (kind == NOTICE_INTERRUPTED)
        record_state = deneb_print_record_read_notice(&record);
    return render();
}

static void notice_destroy(void)
{
    kind = NOTICE_NONE;
    record_state = 0;
    memset(&record, 0, sizeof(record));
}

const screen_ops_t screen_notice = {
    .name = "notice.title",
    .create = notice_create,
    .destroy = notice_destroy,
    .show_back = false, /* Dismiss is the only way out */
};

#ifdef BACKEND_COMM_STUB
/* Fixed examples for the public screenshot catalog. */
static lv_obj_t *interrupted_example_create(void)
{
    kind = NOTICE_INTERRUPTED;
    record = (deneb_print_record_t){ .file = "Bracket.gcode", .progress_tenths = 423 };
    record_state = 1;
    return render();
}

static lv_obj_t *heat_off_example_create(void)
{
    kind = NOTICE_HEAT_OFF;
    return render();
}

static lv_obj_t *update_example_create(void)
{
    kind = NOTICE_UPDATE;
    update = (deneb_update_notice_t){ .version = "1.1.0", .previous = "1.0.0" };
    return render();
}

const screen_ops_t screen_notice_interrupted_example = {
    .name = "notice.title",
    .create = interrupted_example_create,
    .destroy = notice_destroy,
};

const screen_ops_t screen_notice_heat_off_example = {
    .name = "notice.title",
    .create = heat_off_example_create,
    .destroy = notice_destroy,
};

const screen_ops_t screen_notice_update_example = {
    .name = "notice.title",
    .create = update_example_create,
    .destroy = notice_destroy,
};
#endif
