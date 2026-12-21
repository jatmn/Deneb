/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Settings screen. LVGL v9.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "preview_menu.h"
#include "lvgl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_obj_t *settings_screen = NULL;

extern const screen_ops_t screen_settings;
extern const screen_ops_t screen_about;
extern const screen_ops_t screen_network;
extern const screen_ops_t screen_frame_lighting;
extern const screen_ops_t screen_nozzle_size;
extern const screen_ops_t screen_factory_reset;
extern const screen_ops_t screen_digital_factory;
extern const screen_ops_t screen_language;
#ifdef DENEB_RELEASE_CHECK
#include "release_button.h"
#endif
#ifdef DENEB_IMAGE_ADMIN
extern const screen_ops_t screen_admin;
#endif

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
#include "admin_settings.h"
#include <pthread.h>
#include <stdatomic.h>

/* Only the panel thread touches LVGL. The worker can finish after Back,
 * including while a rebuilt page waits for the same readback. */
static lv_obj_t *sound_choice[2], *sound_check[2], *sound_refresh, *sound_status;
static atomic_bool sound_busy;
static bool sound_displayed, sound_uncertain;
static int sound_value;

static void *sound_work(void *arg)
{
    int requested = (intptr_t)arg; /* -1 reads without writing. */
    bool saved = requested < 0 || deneb_touch_sound_set(requested == 1);
    sound_value = deneb_touch_sound_enabled();
    sound_uncertain = !saved || (requested >= 0 && sound_value != requested);
    atomic_store(&sound_busy, false);
    return NULL;
}

static void show_sound(void)
{
    if (sound_displayed || atomic_load(&sound_busy))
        return;
    sound_displayed = true;
    for (int i = 0; i < 2; i++) {
        lv_obj_set_checked(sound_choice[i], sound_value == i);
        lv_obj_set_hidden(sound_check[i], sound_value != i);
        lv_obj_set_disabled(sound_choice[i], false);
    }
    lv_obj_set_disabled(sound_refresh, false);
    lv_label_set_text(sound_status, sound_uncertain ? locale_get("settings.save_unconfirmed") :
                      sound_value < 0 ? locale_get("diagnostics.unknown") : "");
}

static void request_sound(lv_event_t *event)
{
    if (event && lv_obj_is_disabled(lv_event_get_target(event)))
        return;
    sound_displayed = false;
    lv_obj_set_disabled(sound_choice[0], true);
    lv_obj_set_disabled(sound_choice[1], true);
    lv_obj_set_disabled(sound_refresh, true);
    lv_label_set_text_static(sound_status, "...");
    if (atomic_exchange(&sound_busy, true))
        return;
    pthread_t worker;
    void *action = event ? lv_event_get_user_data(event) : (void *)(intptr_t)-1;
    if (!pthread_create(&worker, NULL, sound_work, action))
        pthread_detach(worker);
    else {
        sound_value = -1;
        sound_uncertain = true;
        atomic_store(&sound_busy, false);
    }
}

static lv_obj_t *sound_layout(void)
{
    lv_obj_t *page = ui_create_screen(10, 5, true);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *hint = lv_label_create(page);
    lv_obj_set_width(hint, 288);
    lv_obj_set_style_text_font(hint, &deneb_font_12, 0);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(hint, locale_get("touch_sound.hint"));
    lv_obj_t *row = ui_create_transparent_box(page, 288, 42);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < 2; i++) {
        sound_choice[i] = ui_create_btn(row, 138, 42, locale_get(i ? "diagnostics.on" : "diagnostics.off"),
                                        &deneb_font_14, UI_BTN_DEFAULT, request_sound, (void *)(intptr_t)i, NULL);
        lv_obj_set_style_bg_color(sound_choice[i], lv_color_hex(UI_COLOR_SELECT_BG), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(sound_choice[i], lv_color_hex(UI_COLOR_CYAN), LV_STATE_CHECKED);
        sound_check[i] = lv_label_create(sound_choice[i]);
        lv_label_set_text_static(sound_check[i], LV_SYMBOL_OK);
        lv_obj_align(sound_check[i], LV_ALIGN_LEFT_MID, 6, 0);
        lv_obj_set_hidden(sound_check[i], true);
    }
    sound_status = lv_label_create(page);
    lv_obj_set_style_text_font(sound_status, &deneb_font_12, 0);
    lv_obj_set_style_text_color(sound_status, lv_color_hex(UI_COLOR_WARN), 0);
    sound_refresh = ui_create_btn(page, 288, 36, locale_get("admin.refresh"), &deneb_font_12,
                                  UI_BTN_DEFAULT, request_sound, (void *)(intptr_t)-1, NULL);
    return page;
}

static lv_obj_t *sound_create(void)
{
    lv_obj_t *page = sound_layout();
    request_sound(NULL);
    return page;
}

static const screen_ops_t screen_touch_sound = {
    .name = "settings.touch_sound", .create = sound_create, .show_back = true,
    .refresh = show_sound, .refresh_period_ms = 100
};
#endif

static void nav_btn_cb(lv_event_t *e)
{
    const screen_ops_t *target = (const screen_ops_t *)lv_event_get_user_data(e);
    if (target)
        screen_mgr_push(target);
}

static void create_nav_btn(lv_obj_t *parent, const char *icon,
                           uint32_t icon_color, const char *label,
                           const screen_ops_t *target)
{
    ui_create_list_row(parent, 300, 34, icon, icon_color, label,
                       &deneb_font_12, true, false, nav_btn_cb, (void *)target);
}

static lv_obj_t *settings_create(void)
{
    settings_screen = ui_create_screen(8, 5, true);
    lv_obj_set_flex_flow(settings_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(settings_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    create_nav_btn(settings_screen, LV_SYMBOL_EDIT, UI_COLOR_CYAN,
                   locale_get("settings.language"), &screen_language);
    create_nav_btn(settings_screen, LV_SYMBOL_SETTINGS, UI_COLOR_CYAN,
                   locale_get("settings.nozzle_size"), &screen_nozzle_size);
    create_nav_btn(settings_screen, LV_SYMBOL_WIFI, UI_COLOR_OK,
                   locale_get("settings.network"), &screen_network);
#ifdef DENEB_IMAGE_ADMIN
    create_nav_btn(settings_screen, LV_SYMBOL_SETTINGS, UI_COLOR_CYAN,
                   locale_get("settings.admin"), &screen_admin);
#endif
#ifdef DENEB_RAM_PREVIEW
    preview_locked_row(settings_screen, LV_SYMBOL_UPLOAD, "settings.digital_factory");
    preview_locked_row(settings_screen, LV_SYMBOL_EYE_OPEN, "settings.frame_lighting");
#else
    create_nav_btn(settings_screen, LV_SYMBOL_UPLOAD, UI_COLOR_CYAN,
                   locale_get("settings.digital_factory"), &screen_digital_factory);
    create_nav_btn(settings_screen, LV_SYMBOL_EYE_OPEN, UI_COLOR_TEXT,
                   locale_get("settings.frame_lighting"), &screen_frame_lighting);
#ifdef DENEB_IMAGE_ADMIN
    create_nav_btn(settings_screen, LV_SYMBOL_VOLUME_MID, UI_COLOR_CYAN,
                   locale_get("settings.touch_sound"), &screen_touch_sound);
#endif
#endif
    create_nav_btn(settings_screen, LV_SYMBOL_WARNING, UI_COLOR_DANGER,
                   locale_get("settings.factory_reset"), &screen_factory_reset);
    create_nav_btn(settings_screen, LV_SYMBOL_LIST, UI_COLOR_TEXT_DIM,
                   locale_get("settings.about"), &screen_about);
#ifdef DENEB_RAM_PREVIEW
    preview_locked_row(settings_screen, LV_SYMBOL_DOWNLOAD, "release.check");
#elif defined(DENEB_RELEASE_CHECK)
    add_release_button(settings_screen);
#endif

    return settings_screen;
}

static void settings_destroy(void) { settings_screen = NULL; }

const screen_ops_t screen_settings = {
    .name = "menu.settings",
    .create = settings_create,
    .destroy = settings_destroy,
#ifdef DENEB_RELEASE_CHECK
    .refresh = refresh_release, .refresh_period_ms = 250,
#endif
    .show_back = true,
};

#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
static lv_obj_t *settings_sound_example(void)
{
    lv_obj_t *page = settings_create();
    lv_obj_update_layout(page);
    lv_obj_scroll_to_y(page, lv_obj_get_scroll_bottom(page), LV_ANIM_OFF);
    return page;
}

static lv_obj_t *sound_example(void)
{
    lv_obj_t *page = sound_layout();
    /* Show the installed default without starting a settings worker. */
    sound_displayed = sound_uncertain = false;
    sound_value = 0;
    show_sound();
    return page;
}

const screen_ops_t screen_settings_sound_example = {
    .name = "menu.settings", .create = settings_sound_example, .destroy = settings_destroy, .show_back = true
};
const screen_ops_t screen_touch_sound_example = {
    .name = "settings.touch_sound", .create = sound_example, .show_back = true
};
#endif
