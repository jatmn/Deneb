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
#include "profile_review.h"
#ifdef DENEB_IMAGE_STORAGE
#include "sd_card.h"
#endif
#include "print_profile.h"
/* The installed image reads profiles through its own short USB mount. */
#if defined(DENEB_USB_MEDIA) && !defined(DENEB_RAM_PREVIEW)
#define MATERIAL_USB_CHILD
#include "usb_import.h"
#include <pthread.h>
#include <stdatomic.h>
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static lv_obj_t *screen = NULL;
static lv_obj_t *status_label = NULL;
static lv_obj_t *material_list = NULL;
static deneb_material_guid_t current_guid;
static bool showing_notice;

static material_browser_t browser;
static lv_obj_t *filter_label, *brand_heading, *previous, *next, *page_number;
static void show_choices(void);

/* The catalog is sorted by brand, type and color. Number only identical
 * names, counting across the entire group even when it spans pages. */
static bool same_label(const deneb_material_record_t *a, const deneb_material_record_t *b)
{
    return !strcmp(a->brand, b->brand) && !strcmp(a->type, b->type) && !strcmp(a->color, b->color);
}

static const char *color_label(unsigned i, char *label, size_t size)
{
    const deneb_material_record_t *entry = &browser.entries[i];
    unsigned first = i;
    while (first && same_label(entry, &browser.entries[first - 1]))
        --first;
    if (first == i && (i + 1 == browser.count || !same_label(entry, &browser.entries[i + 1])))
        return entry->color;
    snprintf(label, size, "%u. %s", i - first + 1, entry->color);
    return label;
}

static void show_profile(unsigned i, bool card_lost)
{
    const deneb_material_record_t *entry = &browser.entries[i];
    char color[56], profile[144], message[224];
    const char *name = color_label(i, color, sizeof(color));
    if (!strcmp(name, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_COLOR))
        snprintf(profile, sizeof(profile), "%s %s", entry->brand, entry->type);
    else
        snprintf(profile, sizeof(profile), "%s %s / %s", entry->brand, entry->type, name);
    const char *key = card_lost ? "material.set_fmt" : "material.current_fmt";
    bool formatted = !locale_format_s(message, sizeof(message), key, profile);
    showing_notice = card_lost;
    lv_label_set_text_fmt(status_label, "%s%s%s", formatted ? message : profile,
                          card_lost ? "\n" : "", card_lost ? locale_get("storage.unavailable") : "");
}

/* Import completion can reload the catalog, freeing and reordering its
 * entries while this page is hidden. Never save through a remembered row. */
static deneb_material_record_t candidate;
static unsigned candidate_index;
static char candidate_color[56];
/* Only the person knows whether the selection is what has just been loaded or
 * what comes next. Off means next. */
static lv_obj_t *in_nozzle_switch;

static void apply_material(lv_event_t *event)
{
    (void)event;
    bool in_nozzle = lv_obj_has_state(in_nozzle_switch, LV_STATE_CHECKED);
    screen_mgr_pop();
    unsigned i = candidate_index;
    int result = MATERIAL_STALE;
    if (browser.depth == 2 && browser_row(&browser, i) &&
        !compare_material(&browser.entries[i], &candidate) &&
        browser.entries[i].version == candidate.version)
        result = browser_save(&browser, &candidate, current_guid, in_nozzle);
    if (result < 0) {
        showing_notice = true;
        lv_obj_set_hidden(status_label, false);
        lv_label_set_text(status_label, locale_get(browser_save_error_key(result)));
        if (result == MATERIAL_STALE) {
            deneb_print_profile_read_loaded_material_guid(current_guid, sizeof(current_guid));
            browser_load(&browser);
            show_choices();
        } else {
            lv_obj_scroll_to_y(screen, 0, LV_ANIM_OFF);
        }
        return;
    }
    show_profile(i, result == MATERIAL_SAVED_CARD_LOST);
    show_choices();
}

static lv_obj_t *material_review(const deneb_material_record_t *record, const char *color,
                                 lv_event_cb_t confirm)
{
    char description[144];
    snprintf(description, sizeof(description), "%s\n%s\n%s",
             record->brand, record->type, color);
    lv_obj_t *page = profile_review("material.set", description, confirm);
    lv_obj_set_height(lv_obj_get_child(page, 1), 74);
    in_nozzle_switch = ui_create_switch_row(page, locale_get("material.in_nozzle"));
    lv_obj_t *row = lv_obj_get_parent(in_nozzle_switch);
    lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 104);
    lv_obj_move_to_index(row, 2);
    return page;
}

static lv_obj_t *material_review_create(void)
{
    return material_review(&candidate, candidate_color, apply_material);
}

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
    static const screen_ops_t review = {
        .name = "confirm.title", .create = material_review_create, .show_back = true
    };
    candidate_index = i;
    candidate = browser.entries[i];
    char numbered[56];
    snprintf(candidate_color, sizeof(candidate_color), "%s", color_label(i, numbered, sizeof(numbered)));
    screen_mgr_push(&review);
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
    lv_obj_set_hidden(brand_heading, depth != 0);
    lv_obj_set_hidden(lv_obj_get_parent(filter_label), depth == 0);
    if (depth) {
        const char *brand = browser.entries[browser.filter[0]].brand;
        const char *type = depth == 2 ? browser.entries[browser.filter[1]].type : "";
        lv_label_set_text_fmt(filter_label, LV_SYMBOL_LEFT "  %s%s%s", brand,
                              depth == 2 ? " / " : "", type);
    } else {
        lv_label_set_text(brand_heading, locale_get(browser.limited ? "material.limit" : "material.brand"));
    }
    if (browser.unavailable || browser.low_memory) {
        lv_obj_t *warning = lv_label_create(material_list);
        lv_obj_set_width(warning, 296);
        lv_obj_set_style_text_font(warning, &deneb_font_12, 0);
        lv_obj_set_style_text_color(warning, lv_color_hex(UI_COLOR_WARN), 0);
        lv_label_set_text(warning, locale_get(browser.unavailable ? "storage.unavailable" : "material.memory"));
    }
    material_page_t page = browser_page(&browser);
    unsigned index = browser.page[depth];
    lv_obj_set_hidden(lv_obj_get_parent(page_number), page.pages < 2);
    lv_obj_set_state(previous, LV_STATE_DISABLED, !index);
    lv_obj_set_state(next, LV_STATE_DISABLED, index + 1 >= page.pages);
    lv_label_set_text_fmt(page_number, "%u / %u", page.pages ? index + 1 : 0, page.pages);
    bool selected_visible = false;
    for (unsigned row = 0; row < page.count; ++row) {
        unsigned i = page.rows[row];
        const char *text = browser_row(&browser, i);
        char color[56];
        if (depth == 2)
            text = color_label(i, color, sizeof(color));
        bool selected = depth == 2 && deneb_print_profile_same_material(browser.entries[i].guid, current_guid);
        selected_visible |= selected;
        lv_obj_t *button = ui_create_list_row(material_list, 296, 37, selected ? LV_SYMBOL_OK : NULL, UI_COLOR_CYAN,
                           text, &deneb_font_14, depth < 2, selected, choose, (void *)(uintptr_t)i);
        if (!selected)
            lv_obj_set_style_bg_color(button, lv_color_hex(UI_COLOR_CARD_ALT), 0);
    }
    lv_obj_set_hidden(status_label, selected_visible && !showing_notice);
    /* A short list fills the page. A longer one scrolls with it. Measure from
     * the top: the list before this one may have been scrolled down. */
    lv_obj_set_flex_grow(material_list, 0);
    lv_obj_update_layout(screen);
    lv_obj_scroll_to_y(screen, 0, LV_ANIM_OFF);
    lv_obj_set_flex_grow(material_list, lv_obj_get_scroll_bottom(screen) <= 0);
}

static void show_current(void)
{
    showing_notice = false;
    lv_label_set_text(status_label, locale_get("material.current_unknown"));
    for (unsigned i = 0; i < browser.count; ++i) {
        const deneb_material_record_t *entry = &browser.entries[i];
        if (deneb_print_profile_same_material(current_guid, entry->guid)) {
            show_profile(i, false);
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
static void show_import_result(int rc, int imported)
{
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

#ifdef MATERIAL_USB_CHILD
/* A worker reads the drive through a short child. It owns the reply while
 * READING and never touches LVGL. Closing the screen during the read
 * abandons the reply, and nothing from it is saved. */
enum { IMPORT_IDLE, IMPORT_READING, IMPORT_READ, IMPORT_ABANDONED };
static usb_material_import_t import_reply;
static atomic_int import_state;
static lv_timer_t *import_timer;

static void *read_usb_materials(void *unused)
{
    (void)unused;
    usb_import_materials(&import_reply);
    int reading = IMPORT_READING;
    if (!atomic_compare_exchange_strong(&import_state, &reading, IMPORT_READ)) {
        memset(&import_reply, 0, sizeof(import_reply));
        atomic_store(&import_state, IMPORT_IDLE);
    }
    return NULL;
}

static const char *import_failure(int status)
{
    switch (status) {
    case USB_IMPORT_OK:
        return NULL;
    case USB_IMPORT_NO_DRIVE:
        return "preview.no_usb";
    case USB_IMPORT_BUSY:
        return "usb.busy";
    default:
        return "usb.read_failed";
    }
}

/* The child has exited and its mount is gone. Save each record on the UI
 * thread, as the earlier importer did. The catalog checks it again. */
static void save_usb_materials(lv_timer_t *timer)
{
    if (atomic_load(&import_state) != IMPORT_READ)
        return;
    lv_timer_delete(timer);
    import_timer = NULL;
    const char *failure = import_failure(import_reply.status);
    int rc = import_reply.refused ? -1 : 0, imported = 0;
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t lease;
    bool leased = !failure && !deneb_sd_acquire(&lease);
    if (!failure && !leased)
        failure = "storage.failed";
#endif
    for (unsigned i = 0; !failure && i < import_reply.count; ++i) {
        int saved = deneb_material_catalog_store_record(&import_reply.records[i],
                                                        DENEB_MATERIAL_CATALOG_DIR);
        if (saved == DENEB_MATERIAL_UNCONFIRMED) {
            rc = saved;
            break;
        }
        if (saved)
            rc = -1;
        else
            ++imported;
    }
#ifdef DENEB_IMAGE_STORAGE
    if (leased)
        deneb_sd_release(&lease);
#endif
    memset(&import_reply, 0, sizeof(import_reply));
    atomic_store(&import_state, IMPORT_IDLE);
    /* The picker may have hidden the summary after a selection while the
     * worker was reading. Show the result without losing that selection. */
    showing_notice = true;
    if (failure) {
        lv_label_set_text(status_label, locale_get(failure));
        lv_obj_set_hidden(status_label, false);
        lv_obj_scroll_to_y(screen, 0, LV_ANIM_OFF);
    } else {
        show_import_result(rc, imported);
    }
}

static void import_material_cb(lv_event_t *e)
{
    (void)e;
    showing_notice = true;
    lv_obj_set_hidden(status_label, false);
    int idle = IMPORT_IDLE;
    if (!atomic_compare_exchange_strong(&import_state, &idle, IMPORT_READING)) {
        lv_label_set_text(status_label, locale_get("network.import_running"));
        return;
    }
    lv_label_set_text(status_label, locale_get("material.importing"));
    pthread_t worker;
    import_timer = lv_timer_create(save_usb_materials, 100, NULL);
    if (!import_timer || pthread_create(&worker, NULL, read_usb_materials, NULL)) {
        if (import_timer)
            lv_timer_delete(import_timer);
        import_timer = NULL;
        atomic_store(&import_state, IMPORT_IDLE);
        lv_label_set_text(status_label, locale_get("network.import_start_failed"));
        return;
    }
    pthread_detach(worker);
}

static void cancel_import(void)
{
    if (import_timer)
        lv_timer_delete(import_timer);
    import_timer = NULL;
    int reading = IMPORT_READING;
    if (!atomic_compare_exchange_strong(&import_state, &reading, IMPORT_ABANDONED) &&
        reading == IMPORT_READ) {
        memset(&import_reply, 0, sizeof(import_reply));
        atomic_store(&import_state, IMPORT_IDLE);
    }
}
#else
static void import_material_cb(lv_event_t *e)
{
    (void)e;
    showing_notice = true;
    lv_obj_set_hidden(status_label, false);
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
    show_import_result(rc, imported);
}
#endif
#endif

static void create_layout(void)
{
    screen = ui_create_screen(8, 5, true);
    lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    status_label = lv_label_create(screen);
    lv_label_set_text(status_label, "");
    lv_obj_set_width(status_label, 300);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_12, 0);

    lv_obj_t *nav = ui_create_transparent_box(screen, 300, 36);
    lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(nav, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    brand_heading = lv_label_create(nav);
    lv_obj_set_style_text_font(brand_heading, &deneb_font_14, 0);
    lv_obj_set_width(brand_heading, 244);
    ui_create_btn(nav, 244, 36, "", &deneb_font_14, UI_BTN_DEFAULT, go_up, NULL, &filter_label);
    lv_obj_set_size(filter_label, 224, deneb_font_14.line_height);
    lv_label_set_long_mode(filter_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *refresh = ui_create_btn(nav, 48, 36, LV_SYMBOL_REFRESH, &deneb_font_14,
                                      UI_BTN_DEFAULT, refresh_catalog, NULL, NULL);
    lv_obj_set_style_text_color(refresh, lv_color_hex(UI_COLOR_CYAN), 0);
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
    material_list = ui_create_card(screen, 304, LV_SIZE_CONTENT, 3);
    lv_obj_set_flex_flow(material_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(material_list, 4, 0);

#ifndef DENEB_RAM_PREVIEW
    ui_create_list_row(screen, 304, 36, LV_SYMBOL_DOWNLOAD, UI_COLOR_CYAN,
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
#ifdef MATERIAL_USB_CHILD
    cancel_import();
#endif
    browser_clear(&browser);
    previous = next = page_number = NULL;
    filter_label = brand_heading = NULL;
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
static const deneb_material_record_t examples[] = {
    {DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, "Generic", "PLA", "Generic", 1},
    {"3ee70a86-77d8-4b87-8005-e4a1bc57d2ce", "Ultimaker", "PLA", "Black", 1},
    {"44a029e6-e31b-4c9e-a12f-9282e29a92ff", "Ultimaker", "PLA", "Blue", 1},
    {"2433b8fb-dcd6-4e36-9cd5-9f4ee551c04c", "Ultimaker", "PLA", "Green", 1},
};

static lv_obj_t *material_example(bool colors)
{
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

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
static lv_obj_t *confirm_example(void)
{
    return material_review(&examples[2], examples[2].color, NULL);
}

const screen_ops_t screen_material_confirm_example = {
    .name = "confirm.title", .create = confirm_example, .show_back = true
};
#endif
#endif
