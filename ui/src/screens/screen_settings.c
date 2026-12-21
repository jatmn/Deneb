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

/* A save can finish after Back. Keep the request and readback with the
 * setting, even if another page opens before the worker finishes. */
struct preference {
    const char *hint, *choices[2];
    int (*read)(void);
    bool (*write)(bool);
    atomic_bool busy;
    int requested, value;
    bool uncertain;
};

static struct preference sound = {
    .hint = "touch_sound.hint", .choices = {"diagnostics.off", "diagnostics.on"},
    .read = deneb_touch_sound_enabled, .write = deneb_touch_sound_set
};
static struct preference melody = {
    .hint = "startup_sound.hint", .choices = {"diagnostics.off", "diagnostics.on"},
    .read = deneb_startup_sound_enabled, .write = deneb_startup_sound_set
};
static struct preference warnings = {
    .hint = "job_warnings.hint", .choices = {"job_warnings.warn", "job_warnings.reject"},
    .read = deneb_reject_job_warnings, .write = deneb_set_reject_job_warnings
};

/* Only the panel thread touches the current page and LVGL. */
static struct preference *selected;
static lv_obj_t *choice[2], *check[2], *refresh, *status;
static bool displayed;

static void *preference_work(void *arg)
{
    struct preference *p = arg;
    bool saved = p->requested < 0 || p->write(p->requested == 1);
    p->value = p->read();
    p->uncertain = !saved || (p->requested >= 0 && p->value != p->requested);
    atomic_store(&p->busy, false);
    return NULL;
}

static void show_preference(void)
{
    if (displayed || atomic_load(&selected->busy))
        return;
    displayed = true;
    for (int i = 0; i < 2; i++) {
        lv_obj_set_checked(choice[i], selected->value == i);
        lv_obj_set_hidden(check[i], selected->value != i);
        lv_obj_set_disabled(choice[i], false);
    }
    lv_obj_set_disabled(refresh, false);
    lv_label_set_text(status, selected->uncertain ? locale_get("settings.save_unconfirmed") :
                      selected->value < 0 ? locale_get("diagnostics.unknown") : "");
}

static void request_preference(lv_event_t *event)
{
    if (event && lv_obj_is_disabled(lv_event_get_target(event)))
        return;
    displayed = false;
    lv_obj_set_disabled(choice[0], true);
    lv_obj_set_disabled(choice[1], true);
    lv_obj_set_disabled(refresh, true);
    lv_label_set_text_static(status, "...");
    if (atomic_exchange(&selected->busy, true))
        return;
    pthread_t worker;
    selected->requested = event ? (intptr_t)lv_event_get_user_data(event) : -1;
    if (!pthread_create(&worker, NULL, preference_work, selected))
        pthread_detach(worker);
    else {
        selected->value = -1;
        selected->uncertain = true;
        atomic_store(&selected->busy, false);
    }
}

static lv_obj_t *preference_layout(struct preference *setting)
{
    selected = setting;
    lv_obj_t *page = ui_create_screen(10, 5, true);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *hint = lv_label_create(page);
    lv_obj_set_width(hint, 288);
    lv_obj_set_style_text_font(hint, &deneb_font_12, 0);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(hint, locale_get(setting->hint));
    lv_obj_t *row = ui_create_transparent_box(page, 288, 42);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *label;
        choice[i] = ui_create_btn(row, 138, 42, locale_get(setting->choices[i]), &deneb_font_14,
                                  UI_BTN_DEFAULT, request_preference, (void *)(intptr_t)i, &label);
        lv_obj_align(label, LV_ALIGN_CENTER, 8, 0);
        lv_obj_set_style_bg_color(choice[i], lv_color_hex(UI_COLOR_SELECT_BG), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(choice[i], lv_color_hex(UI_COLOR_CYAN), LV_STATE_CHECKED);
        check[i] = lv_label_create(choice[i]);
        lv_label_set_text_static(check[i], LV_SYMBOL_OK);
        lv_obj_align(check[i], LV_ALIGN_LEFT_MID, 6, 0);
        lv_obj_set_hidden(check[i], true);
    }
    status = lv_label_create(page);
    lv_obj_set_style_text_font(status, &deneb_font_12, 0);
    lv_obj_set_style_text_color(status, lv_color_hex(UI_COLOR_WARN), 0);
    refresh = ui_create_btn(page, 288, 36, locale_get("admin.refresh"), &deneb_font_12,
                            UI_BTN_DEFAULT, request_preference, (void *)(intptr_t)-1, NULL);
    return page;
}

static lv_obj_t *preference_create(struct preference *setting)
{
    lv_obj_t *page = preference_layout(setting);
    request_preference(NULL);
    return page;
}

static lv_obj_t *sound_create(void) { return preference_create(&sound); }
static lv_obj_t *melody_create(void) { return preference_create(&melody); }
static lv_obj_t *warnings_create(void) { return preference_create(&warnings); }

static const screen_ops_t screen_touch_sound = {
    .name = "settings.touch_sound", .create = sound_create, .show_back = true,
    .refresh = show_preference, .refresh_period_ms = 100
};
static const screen_ops_t screen_startup_sound = {
    .name = "settings.startup_sound", .create = melody_create, .show_back = true,
    .refresh = show_preference, .refresh_period_ms = 100
};
static const screen_ops_t screen_job_warnings = {
    .name = "settings.job_warnings", .create = warnings_create, .show_back = true,
    .refresh = show_preference, .refresh_period_ms = 100
};

#ifdef BACKEND_COMM_STUB
/* Render the readback without asking a worker to read the host's settings. */
static lv_obj_t *preference_example(struct preference *setting, int value)
{
    lv_obj_t *page = preference_layout(setting);
    displayed = setting->uncertain = false;
    setting->value = value;
    show_preference();
    return page;
}

static lv_obj_t *warn_example(void) { return preference_example(&warnings, 0); }
static lv_obj_t *reject_example(void) { return preference_example(&warnings, 1); }

const screen_ops_t screen_warn_example = {
    .name = "settings.job_warnings", .create = warn_example, .show_back = true
};
const screen_ops_t screen_reject_example = {
    .name = "settings.job_warnings", .create = reject_example, .show_back = true
};
#endif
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
    create_nav_btn(settings_screen, LV_SYMBOL_AUDIO, UI_COLOR_CYAN,
                   locale_get("settings.startup_sound"), &screen_startup_sound);
    create_nav_btn(settings_screen, LV_SYMBOL_WARNING, UI_COLOR_WARN,
                   locale_get("settings.job_warnings"), &screen_job_warnings);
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

static lv_obj_t *sound_example(void) { return preference_example(&sound, 0); }
static lv_obj_t *melody_off_example(void) { return preference_example(&melody, 0); }
static lv_obj_t *melody_on_example(void) { return preference_example(&melody, 1); }

const screen_ops_t screen_settings_sound_example = {
    .name = "menu.settings", .create = settings_sound_example, .destroy = settings_destroy, .show_back = true
};
const screen_ops_t screen_touch_sound_example = {
    .name = "settings.touch_sound", .create = sound_example, .show_back = true
};
const screen_ops_t screen_melody_off_example = {
    .name = "settings.startup_sound", .create = melody_off_example, .show_back = true
};
const screen_ops_t screen_melody_on_example = {
    .name = "settings.startup_sound", .create = melody_on_example, .show_back = true
};
#endif
