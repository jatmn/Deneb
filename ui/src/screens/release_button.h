/* SPDX-License-Identifier: MPL-2.0 */
/* Private to the interactive Settings screen. */
#ifndef DENEB_RELEASE_BUTTON_H
#define DENEB_RELEASE_BUTTON_H

#include "release_check.h"
#include <pthread.h>
#include <stdatomic.h>

enum { RELEASE_IDLE = -2, RELEASE_CHECKING = -1 };
static atomic_int release_state = RELEASE_IDLE;
static char release_version[DENEB_RELEASE_SIZE];
static lv_obj_t *release_check_button, *check_result;
static int release_display;

/* The worker owns release_version until the result becomes visible. Only
 * the UI thread starts checks and touches the button and its label. */
static void *lookup_release(void *unused)
{
    (void)unused;
    int result = deneb_check_release(DENEB_VERSION, release_version);
    atomic_store(&release_state, result);
    return NULL;
}

static void refresh_release(void)
{
    int state = atomic_load(&release_state);
    if (state == release_display)
        return;
    release_display = state;
    if (state == RELEASE_CHECKING) {
        lv_obj_add_state(release_check_button, LV_STATE_DISABLED);
        lv_label_set_text(check_result, locale_get("release.busy"));
        return;
    }
    lv_obj_remove_state(release_check_button, LV_STATE_DISABLED);
    const char *key;
    switch (state) {
    case RELEASE_IDLE: key = "release.info"; break;
    case DENEB_RELEASE_NONE: key = "release.none"; break;
    case DENEB_RELEASE_NEWER: key = "release.newer"; break;
    case DENEB_RELEASE_CURRENT: key = "release.current"; break;
    case DENEB_RELEASE_DEVELOPMENT: key = "release.dev"; break;
    default: key = "release.failed"; break;
    }
    if (state != RELEASE_IDLE && release_version[0])
        lv_label_set_text_fmt(check_result, "%s %s", locale_get(key), release_version);
    else
        lv_label_set_text(check_result, locale_get(key));
}

static void request_release(lv_event_t *event)
{
    (void)event;
    if (atomic_load(&release_state) == RELEASE_CHECKING)
        return;
    release_version[0] = 0;
    atomic_store(&release_state, RELEASE_CHECKING);
    refresh_release();
    pthread_t worker;
    if (!pthread_create(&worker, NULL, lookup_release, NULL))
        pthread_detach(worker);
    else {
        atomic_store(&release_state, DENEB_RELEASE_FAILED);
        refresh_release();
    }
}

static void add_release_button(lv_obj_t *parent)
{
    release_check_button = ui_create_btn(parent, 300, 34, locale_get("release.check"),
        &deneb_font_12, UI_BTN_DEFAULT, request_release, NULL, NULL);
    check_result = lv_label_create(parent);
    lv_obj_set_width(check_result, 288);
    lv_label_set_long_mode(check_result, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(check_result, &deneb_font_12, 0);
    lv_obj_set_style_text_color(check_result, lv_color_hex(UI_COLOR_TEXT), 0);
    release_display = -3;
    refresh_release();
}
#endif
