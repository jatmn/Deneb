/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Stock material selection/import entry points.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "lvgl.h"
#include "material_browser.h"
#ifdef DENEB_IMAGE_STORAGE
#include "sd_card.h"
#endif
#include "print_profile.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static lv_obj_t *screen = NULL;
static lv_obj_t *status_label = NULL;
static lv_obj_t *material_list = NULL;
static deneb_material_guid_t current_guid;

static material_browser_t browser;
static lv_obj_t *filter_label, *previous, *next, *page_number;
static void show_choices(void);

static void choose(lv_event_t *event)
{
    unsigned i = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    if (!browser_row(&browser, i))
        return;
    if (browser.depth < 2) {
        browser.filter[browser.depth++] = i;
        browser.page[browser.depth] = 0;
        show_choices();
        return;
    }
    const deneb_material_record_t *entry = &browser.entries[i];
    int result = browser_save(entry, current_guid);
    if (result < 0) {
        lv_label_set_text(status_label, locale_get(browser_save_error_key(result)));
        if (result == MATERIAL_STALE) {
            browser_load(&browser);
            show_choices();
        } else {
            lv_obj_scroll_to_y(screen, 0, LV_ANIM_OFF);
        }
        return;
    }
    if (result == MATERIAL_SAVED_CARD_LOST) {
        char profile[128], saved[192];
        snprintf(profile, sizeof(profile), "%s / %s / %s", entry->brand, entry->type, entry->color);
        bool formatted = !locale_format_s(saved, sizeof(saved), "material.set_fmt", profile);
        lv_label_set_text_fmt(status_label, "%s\n%s", formatted ? saved : profile,
                              locale_get("storage.unavailable"));
    } else {
        lv_label_set_text_fmt(status_label, "%s / %s / %s", entry->brand, entry->type, entry->color);
    }
    show_choices();
}

static void go_up(lv_event_t *e)
{
    (void)e;
    if (browser.depth) {
        --browser.depth;
        show_choices();
    }
}

static void turn_page(lv_event_t *event)
{
    lv_obj_t *button = lv_event_get_current_target_obj(event);
    if (lv_obj_has_state(button, LV_STATE_DISABLED))
        return;
    unsigned *index = &browser.page[browser.depth];
    if (button == previous)
        --*index;
    else
        ++*index;
    show_choices();
}

static void show_choices(void)
{
    lv_obj_clean(material_list);
    unsigned depth = browser.depth;
    if (depth) {
        const char *brand = browser.entries[browser.filter[0]].brand;
        const char *type = depth == 2 ? browser.entries[browser.filter[1]].type : "";
        lv_label_set_text_fmt(filter_label, LV_SYMBOL_LEFT " %s / %s%s%s", brand,
                              type, depth == 2 ? " / " : "",
                              locale_get(depth == 1 ? "material.type" : "material.color"));
    } else {
        lv_label_set_text(filter_label, locale_get(browser.limited ? "material.limit" : "material.brand"));
    }
    if (browser.unavailable || browser.low_memory) {
        lv_obj_t *warning = lv_label_create(material_list);
        lv_obj_set_width(warning, 300);
        lv_obj_set_style_text_font(warning, &deneb_font_12, 0);
        lv_obj_set_style_text_color(warning, lv_color_hex(UI_COLOR_WARN), 0);
        lv_label_set_text(warning, locale_get(browser.unavailable ? "storage.unavailable" : "material.memory"));
    }
    material_page_t page = browser_page(&browser);
    unsigned index = browser.page[depth];
    lv_obj_set_state(previous, LV_STATE_DISABLED, !index);
    lv_obj_set_state(next, LV_STATE_DISABLED, index + 1 >= page.pages);
    lv_label_set_text_fmt(page_number, "%u / %u", page.pages ? index + 1 : 0, page.pages);
    for (unsigned row = 0; row < page.count; ++row) {
        unsigned i = page.rows[row];
        const char *text = browser_row(&browser, i);
        deneb_material_record_t *entry = &browser.entries[i];
        char color[64];
        if (depth == 2 && !deneb_print_profile_material_label_from_guid(entry->guid)) {
            snprintf(color, sizeof(color), "%s  /  %.8s", text, entry->guid);
            text = color;
        }
        lv_obj_t *btn = ui_create_list_row(material_list, 300, 34, NULL, 0,
                       text, &deneb_font_12, depth < 2, false, choose, (void *)(uintptr_t)i);
        if (depth == 2 && !strcasecmp(entry->guid, current_guid))
            ui_style_btn(btn, UI_BTN_SELECTED);
    }
    lv_obj_scroll_to_y(screen, 0, LV_ANIM_OFF);
}

static void show_current(void)
{
    lv_label_set_text(status_label, locale_get("material.current_unknown"));
    for (unsigned i = 0; i < browser.count; ++i) {
        const deneb_material_record_t *entry = &browser.entries[i];
        if (!strcasecmp(current_guid, entry->guid)) {
            lv_label_set_text_fmt(status_label, "%s / %s / %s", entry->brand, entry->type, entry->color);
            break;
        }
    }
    show_choices();
}

static void refresh_catalog(lv_event_t *event)
{
    (void)event;
    browser_load(&browser);
    deneb_print_profile_read_loaded_material_guid(current_guid, sizeof(current_guid));
    show_current();
}

#ifndef DENEB_RAM_PREVIEW
static void import_material_cb(lv_event_t *e)
{
    (void)e;
    lv_label_set_text(status_label, locale_get("material.importing"));
    int imported = 0;
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t lease;
    if (deneb_sd_acquire(&lease)) {
        lv_label_set_text(status_label, locale_get("storage.failed"));
        return;
    }
#endif
    int rc = deneb_material_catalog_import_tree(DENEB_MATERIAL_IMPORT_USB_ROOT,
                                                DENEB_MATERIAL_CATALOG_DIR,
                                                DENEB_MATERIAL_IMPORT_MAX_DEPTH,
                                                &imported);
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_release(&lease);
#endif
    if (rc != 0) {
        bool uncertain = rc == DENEB_MATERIAL_UNCONFIRMED;
        const char *key = uncertain ? "material.import_stopped_fmt" : "material.import_incomplete_fmt";
        char count[16], message[160];
        snprintf(count, sizeof(count), "%d", imported);
        if (locale_format_s(message, sizeof(message), key, count))
            lv_label_set_text_fmt(status_label, "%s (%d)", locale_get(uncertain ?
                                  "settings.save_unconfirmed" : "settings.save_failed"), imported);
        else
            lv_label_set_text(status_label, message);
    } else
        lv_label_set_text_fmt(status_label, "%s: %d", locale_get("material.import"), imported);
    browser_load(&browser);
    show_choices();
}

#endif

static void create_layout(void)
{
    screen = ui_create_screen(8, 5, true);
    lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *status_card = ui_create_card(screen, 300, LV_SIZE_CONTENT, 7);
    lv_obj_set_style_pad_hor(status_card, 10, 0);

    status_label = lv_label_create(status_card);
    lv_label_set_text(status_label, "");
    lv_obj_set_width(status_label, 276);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_12, 0);

    ui_create_btn(screen, 300, 32, "", &deneb_font_12, UI_BTN_DEFAULT, go_up, NULL, &filter_label);
    lv_obj_set_size(filter_label, 284, deneb_font_12.line_height);
    lv_label_set_long_mode(filter_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(filter_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *controls = ui_create_transparent_box(screen, 300, 34);
    lv_obj_set_flex_flow(controls, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(controls, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    previous = ui_create_btn(controls, 48, 34, LV_SYMBOL_LEFT, &deneb_font_14,
                             UI_BTN_DEFAULT, turn_page, NULL, NULL);
    page_number = lv_label_create(controls);
    lv_obj_set_style_text_font(page_number, &deneb_font_12, 0);
    lv_obj_set_style_text_color(page_number, lv_color_hex(UI_COLOR_TEXT), 0);
    next = ui_create_btn(controls, 48, 34, LV_SYMBOL_RIGHT, &deneb_font_14,
                         UI_BTN_DEFAULT, turn_page, NULL, NULL);
    ui_create_btn(controls, 116, 34, locale_get("admin.refresh"), &deneb_font_12,
                  UI_BTN_DEFAULT, refresh_catalog, NULL, NULL);
    material_list = ui_create_transparent_box(screen, 300, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(material_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(material_list, 5, 0);

#ifndef DENEB_RAM_PREVIEW
    ui_create_list_row(screen, 300, 36, LV_SYMBOL_DOWNLOAD, UI_COLOR_CYAN,
                       locale_get("material.import"), &deneb_font_12,
                       false, false, import_material_cb, NULL);
#endif
}

static lv_obj_t *set_material_create(void)
{
    create_layout();
    refresh_catalog(NULL);
    return screen;
}

static void set_material_destroy(void)
{
    browser_clear(&browser);
    previous = next = page_number = NULL;
    filter_label = NULL;
    screen = NULL;
    status_label = NULL;
    material_list = NULL;
}

const screen_ops_t screen_set_material = {
    .name = "material.set",
    .create = set_material_create,
    .destroy = set_material_destroy,
    .show_back = true,
};

#ifdef BACKEND_COMM_STUB
/* Capture the actual picker without reading any host settings or card data. */
static lv_obj_t *material_example(bool colors)
{
    static const deneb_material_record_t examples[] = {
        {DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, "Generic", "PLA", "Generic", 1},
        {"12340001-0000-0000-0000-000000000001", "Sample", "PETG", "Blue", 1},
        {"12340002-0000-0000-0000-000000000001", "Sample", "PETG", "Green", 1},
        {"12340003-0000-0000-0000-000000000001", "Sample", "PETG", "Red", 1},
    };
    _Static_assert(sizeof(examples) <= sizeof(browser.builtins), "Example catalog must fit");
    create_layout();
    browser.entries = browser.builtins;
    memcpy(browser.entries, examples, sizeof(examples));
    browser.count = sizeof(examples) / sizeof(examples[0]);
    snprintf(current_guid, sizeof(current_guid), "%s", examples[1].guid);
    if (colors) {
        browser.depth = 2;
        browser.filter[0] = browser.filter[1] = 1;
    }
    show_current();
    return screen;
}

static lv_obj_t *brand_example(void) { return material_example(false); }
static lv_obj_t *color_example(void) { return material_example(true); }

const screen_ops_t screen_material_brand_example = {
    .name = "material.set", .create = brand_example, .destroy = set_material_destroy, .show_back = true,
};
const screen_ops_t screen_material_color_example = {
    .name = "material.set", .create = color_example, .destroy = set_material_destroy, .show_back = true,
};
#endif
