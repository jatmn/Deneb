/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Language selection screen.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "lvgl.h"
#include "system_language.h"
#include "settings_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_obj_t *language_screen = NULL;
static lv_obj_t *status_label = NULL;
static int show_saved_message = 0;

extern const screen_ops_t screen_language;

static int persist_lang_code(const char *lang)
{
#ifdef DENEB_IMAGE_BOOT
    char assignment[64];
    int n = snprintf(assignment, sizeof(assignment), "deneb.system.language=%s", lang);
    if (n < 0 || (size_t)n >= sizeof(assignment))
        return -1;
    return deneb_settings_save("deneb.system.language", assignment);
#else
    char cmd[128];

    if (deneb_system_language_format_save_command(lang, cmd,
                                                  sizeof(cmd)) != 0)
        return -1;
    return system(cmd);
#endif
}

static void lang_btn_cb(lv_event_t *e)
{
    const char *lang = (const char *)lv_event_get_user_data(e);

    if (!deneb_system_language_code_is_valid(lang))
        return;

    int result = persist_lang_code(lang);
    if (result != 0) {
        lv_label_set_text(status_label, locale_get(deneb_save_error_key(result)));
        lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_WARN), 0);
        lv_obj_scroll_to_view(status_label, LV_ANIM_OFF);
        return;
    }
    locale_set(lang);
    show_saved_message = 1;
    screen_mgr_rebuild_stack();
}

static lv_obj_t *language_create(void)
{
    const char *active_lang = locale_current();

    language_screen = ui_create_screen(8, 5, true);
    lv_obj_set_flex_flow(language_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(language_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    for (int i = 0; i < (int)deneb_system_language_choice_count(); i++) {
        const deneb_system_language_choice_t *choice =
            deneb_system_language_choice((size_t)i);
        if (!choice)
            continue;

        bool selected = active_lang && strcmp(active_lang, choice->code) == 0;
        ui_create_list_row(language_screen, 300, 34,
                           selected ? LV_SYMBOL_OK : NULL,
                           UI_COLOR_CYAN,
                           locale_get(choice->label_key),
                           &deneb_font_12, false, selected,
                           lang_btn_cb, (void *)choice->code);
    }

    status_label = lv_label_create(language_screen);
    lv_label_set_text(status_label,
                      show_saved_message ? locale_get("language.saved") : "");
    show_saved_message = 0;
    lv_obj_set_width(status_label, 300);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_OK), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_12, 0);

    return language_screen;
}

static void language_destroy(void)
{
    language_screen = NULL;
    status_label = NULL;
}

const screen_ops_t screen_language = {
    .name = "settings.language",
    .create = language_create,
    .destroy = language_destroy,
    .show_back = true,
};
