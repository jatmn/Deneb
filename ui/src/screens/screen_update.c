/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Deneb package update screen.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "background_action.h"
#include "ui_theme.h"
#include "lvgl.h"

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_UPDATES 16
#define MAX_PATH    160
#define MAX_NAME    80

typedef struct {
    char path[MAX_PATH];
    char name[MAX_NAME];
} update_entry_t;

static lv_obj_t *update_screen = NULL;
static lv_obj_t *list = NULL;
static lv_obj_t *status_label = NULL;
static update_entry_t *update_entries = NULL;
static int update_count = 0;
static int confirm_idx = -1;
static pid_t update_pid;
static lv_timer_t *update_timer;
#define UPDATE_LOCK "/tmp/deneb-maintenance.lock"

static void update_poll(lv_timer_t *timer)
{
    (void)timer;
    int owned = update_pid > 0;
    int rc = update_pid > 0 ? deneb_background_action_poll(&update_pid) :
                             (deneb_background_action_running(UPDATE_LOCK) ? 0 : -1);
    if (rc == 0)
        return;
    if (status_label)
        lv_label_set_text(status_label, locale_get(!owned ? "maintenance.ended" :
                         rc > 0 ? "update.complete" : "update.failed"));
    lv_timer_delete(update_timer);
    update_timer = NULL;
}

static void check_releases_cb(lv_event_t *e)
{
    (void)e;
    if (!update_timer)
        lv_label_set_text(status_label, locale_get("update.check_pending"));
}

static int has_suffix(const char *name, const char *suffix)
{
    size_t name_len = strlen(name);
    size_t suffix_len = strlen(suffix);
    return name_len > suffix_len &&
           strcmp(name + name_len - suffix_len, suffix) == 0;
}

static void shell_quote(char *dst, size_t dst_size, const char *src)
{
    size_t out = 0;
    if (dst_size == 0)
        return;
    dst[out++] = '\'';
    while (*src && out + 5 < dst_size) {
        if (*src == '\'') {
            memcpy(dst + out, "'\\''", 4);
            out += 4;
        } else {
            dst[out++] = *src;
        }
        src++;
    }
    if (out + 1 < dst_size)
        dst[out++] = '\'';
    dst[out] = '\0';
}

static void scan_dir(const char *path)
{
    if (!update_entries)
        return;
    DIR *dir = opendir(path);
    if (!dir)
        return;

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && update_count < MAX_UPDATES) {
        if (!has_suffix(ent->d_name, ".deneb"))
            continue;

        snprintf(update_entries[update_count].path, MAX_PATH, "%s/%s",
                 path, ent->d_name);
        snprintf(update_entries[update_count].name, MAX_NAME, "%s",
                 ent->d_name);
        update_count++;
    }

    closedir(dir);
}

static void scan_updates(void)
{
    update_count = 0;
    confirm_idx = -1;
    if (!update_entries) {
        update_entries = calloc(MAX_UPDATES, sizeof(*update_entries));
        if (!update_entries)
            return;
    }
    scan_dir("/mnt/sda1");
    scan_dir("/mnt/usb");
    scan_dir("/media/usb");
}

static void update_click_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (update_timer || deneb_background_action_running(UPDATE_LOCK))
        return;
    if (!update_entries || idx < 0 || idx >= update_count)
        return;

    if (confirm_idx != idx) {
        confirm_idx = idx;
        lv_label_set_text_fmt(status_label, locale_get("update.tap_again_fmt"),
                              update_entries[idx].name);
        return;
    }

    char quoted[MAX_PATH * 5];
    char cmd[1200];
    shell_quote(quoted, sizeof(quoted), update_entries[idx].path);
    snprintf(cmd, sizeof(cmd),
             "rm -rf /tmp/update && mkdir -p /tmp/update && "
             "tar xf %s -C /tmp/update && "
             "chmod +x /tmp/update/update.sh && "
             "/tmp/update/update.sh",
             quoted);

    lv_label_set_text(status_label, locale_get("update.started"));
    confirm_idx = -1;
    if (deneb_background_action_start(UPDATE_LOCK, cmd, "/tmp/deneb-update.log", &update_pid) == 0)
        update_timer = lv_timer_create(update_poll, 250, NULL);
    else
        lv_label_set_text(status_label, locale_get("update.failed"));
}

static void refresh_list(void)
{
    if (list) {
        lv_obj_delete(list);
        list = NULL;
    }

    scan_updates();

    list = ui_create_card(update_screen, 304, 0, 6);
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(list, 4, 0);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    ui_style_scrollbar(list);

    if (update_count == 0) {
        lv_obj_t *empty = lv_label_create(list);
        lv_label_set_text(empty, locale_get("update.no_files"));
        lv_obj_set_width(empty, 286);
        lv_label_set_long_mode(empty, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(empty, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
        lv_obj_set_style_text_font(empty, &deneb_font_12, 0);
        lv_obj_set_style_pad_top(empty, 34, 0);
        return;
    }

    for (int i = 0; i < update_count; i++) {
        lv_obj_t *btn = ui_create_list_row(list, 288, 32, LV_SYMBOL_DOWNLOAD,
                                           UI_COLOR_CYAN, update_entries[i].name,
                                           &deneb_font_12, false, false,
                                           update_click_cb, (void *)(intptr_t)i);
        lv_obj_set_style_bg_color(btn, lv_color_hex(UI_COLOR_CARD_ALT), 0);
    }
}

static lv_obj_t *update_create(void)
{
    update_screen = ui_create_screen(8, 6, false);
    lv_obj_set_flex_flow(update_screen, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *status_card = ui_create_card(update_screen, 304, LV_SIZE_CONTENT, 6);
    lv_obj_set_style_pad_hor(status_card, 10, 0);

    status_label = lv_label_create(status_card);
    lv_label_set_text(status_label, locale_get("update.select"));
    lv_obj_set_width(status_label, 280);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_12, 0);

    ui_create_btn(update_screen, 304, 32, locale_get("update.check_releases"),
                  &deneb_font_12, UI_BTN_COOL, check_releases_cb, NULL, NULL);

    refresh_list();
    if (update_timer || deneb_background_action_running(UPDATE_LOCK)) {
        lv_label_set_text(status_label, locale_get(update_pid > 0 ?
                         "update.started" : "maintenance.running"));
        if (!update_timer)
            update_timer = lv_timer_create(update_poll, 250, NULL);
    }
    return update_screen;
}

static void update_destroy(void)
{
    update_screen = NULL;
    list = NULL;
    status_label = NULL;
    confirm_idx = -1;
    update_count = 0;
    free(update_entries);
    update_entries = NULL;
}

const screen_ops_t screen_update = {
    .name = "maintenance.update_firmware",
    .create = update_create,
    .destroy = update_destroy,
    .show_back = true,
};
