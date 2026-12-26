/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Diagnostics and USB summary export screen.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "backend_comm.h"
#include "diagnostics_export.h"
#include "gcode_command.h"
#include "ui_theme.h"
#include "lvgl.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
#include "remote_activity.h"

static lv_obj_t *lan_empty;
static struct {
    lv_obj_t *card, *age, *request, *result;
} lan_rows[DENEB_ACTIVITY_ROWS];

static void lan_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text))
        lv_label_set_text(label, text);
}

static void show_lan(const deneb_remote_event_t *events, unsigned n)
{
    lv_obj_set_hidden(lan_empty, n != 0);
    for (unsigned i = 0; i < DENEB_ACTIVITY_ROWS; i++) {
        lv_obj_set_hidden(lan_rows[i].card, i >= n);
        if (i >= n) continue;
        const deneb_remote_event_t *event = &events[i];
        const char *group = event->group == LAN_CLUSTER ? "Cura API" :
                            event->group == LAN_JOB ? locale_get("lan.job") :
                            event->group == LAN_PRINTER ? locale_get("network.printer") :
                            locale_get("menu.settings");
        char text[96], elapsed[24];
        long long age = event->age;
        int unit = age < 60 ? 1 : age < 3600 ? 60 : age < 86400 ? 3600 : 86400;
        snprintf(elapsed, sizeof(elapsed), "%lld%s", age / unit,
                 unit == 1 ? "s" : unit == 60 ? "m" : unit == 3600 ? "h" : "d");
        locale_format_s(text, sizeof(text), "lan.age_fmt", elapsed);
        lan_text(lan_rows[i].age, text);
        snprintf(text, sizeof(text), "%s %s", group, event->method);
        lan_text(lan_rows[i].request, text);
        lv_obj_t *result = lan_rows[i].result;
        const char *decision = locale_get(event->denied ? "lan.denied" : "lan.routed");
        if (strcmp(lv_label_get_text(result), decision)) {
            lv_label_set_text(result, decision);
            lv_obj_set_style_text_color(result, lv_color_hex(event->denied ? UI_COLOR_WARN : UI_COLOR_CYAN), 0);
        }
    }
}

static void refresh_lan(void)
{
    deneb_remote_event_t events[DENEB_ACTIVITY_ROWS];
    unsigned n = deneb_remote_history(events);
    show_lan(events, n);
}

static lv_obj_t *lan_create(void)
{
    lv_obj_t *page = ui_create_column_page();
    lv_obj_t *tip = ui_create_card_text(page, locale_get("lan.tip"), UI_COLOR_TEXT);
    lv_obj_set_style_text_font(tip, &deneb_font_12, 0);
    lv_obj_set_style_text_align(tip, LV_TEXT_ALIGN_LEFT, 0);
    /* The card fills the page, however many requests it lists. */
    lv_obj_t *list = ui_create_card(page, 304, 0, 3);
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(list, 3, 0);
    lan_empty = lv_label_create(list);
    lv_label_set_text(lan_empty, locale_get("lan.empty"));
    lv_obj_add_flag(lan_empty, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_center(lan_empty);
    for (unsigned i = 0; i < DENEB_ACTIVITY_ROWS; i++) {
        lv_obj_t *row = lan_rows[i].card = ui_create_card(list, lv_pct(100), 0, 3);
        lv_obj_set_style_bg_color(row, lv_color_hex(UI_COLOR_CARD_ALT), 0);
        lv_obj_set_flex_grow(row, 1);
        lv_obj_set_style_max_height(row, 34, 0);
        lv_obj_set_style_text_font(row, &deneb_font_12, 0);
        lan_rows[i].age = lv_label_create(row);
        lv_obj_align(lan_rows[i].age, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_set_style_text_color(lan_rows[i].age, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
        lan_rows[i].request = lv_label_create(row);
        lv_obj_align(lan_rows[i].request, LV_ALIGN_LEFT_MID, 72, 0);
        lan_rows[i].result = lv_label_create(row);
        lv_obj_align(lan_rows[i].result, LV_ALIGN_RIGHT_MID, 0, 0);
    }
    return page;
}

#ifdef BACKEND_COMM_STUB
/* Render fixed examples without consulting the host's activity file. */
static lv_obj_t *lan_example_create(void)
{
    const deneb_remote_event_t events[] = {
        {4, LAN_CLUSTER, "POST", false}, {75, LAN_JOB, "PUT", true},
        {300, LAN_CLUSTER, "DELETE", false}, {7200, LAN_SETTINGS, "PUT", true},
        {259200, LAN_PRINTER, "PUT", false}
    };
    lv_obj_t *page = lan_create();
    show_lan(events, sizeof(events) / sizeof(events[0]));
    return page;
}

const screen_ops_t screen_lan_example = {
    .name = "lan.title", .create = lan_example_create, .show_back = true
};
#endif

static const screen_ops_t screen_lan = {
    .name = "lan.title", .create = lan_create, .show_back = true,
    .refresh = refresh_lan, .refresh_period_ms = 1000
};

void open_lan_history(lv_event_t *e)
{
    (void)e;
    screen_mgr_push(&screen_lan);
}
#endif

/* One switch. An image saves only through the installed touchscreen's own
 * short writable USB mount. The read-only RAM preview never writes. */
#if !defined(DENEB_IMAGE_STORAGE) || (defined(DENEB_USB_MEDIA) && !defined(DENEB_RAM_PREVIEW))
#define DIAGNOSTICS_USB_EXPORT
#endif
#ifdef DENEB_USB_MEDIA
#include "usb_media.h"
#endif

static lv_obj_t *diagnostics_screen = NULL;
#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
void diagnostics_show_lan_button(void)
{
    lv_obj_update_layout(diagnostics_screen);
    lv_obj_scroll_to_y(diagnostics_screen, lv_obj_get_scroll_bottom(diagnostics_screen), LV_ANIM_OFF);
}
#endif
static lv_obj_t *status_label = NULL;
static lv_obj_t *air_label = NULL;
static lv_obj_t *build_temp_label = NULL;
static lv_obj_t *fan_btn = NULL;
static lv_obj_t *fan_label = NULL;
static lv_obj_t *export_button;
static int fan_on = 0;

/* Only the UI starts exports. The worker owns this snapshot until it
 * publishes a result, and never touches LVGL or live backend state. */
enum { EXPORT_IDLE = -2, EXPORT_BUSY = -1 };
static atomic_int export_state = EXPORT_IDLE;
static printer_state_t snapshot;

static void append_str(char *out, size_t out_sz, size_t *used, const char *s)
{
    while (s && *s && *used + 1 < out_sz)
        out[(*used)++] = *s++;
}

static void format_temp_value(char *out, size_t out_sz, float temp_c,
                              char spec, int precision)
{
    if (spec == 'd' || spec == 'i') {
        int rounded = (int)(temp_c >= 0.0f ? temp_c + 0.5f : temp_c - 0.5f);
        snprintf(out, out_sz, "%d", rounded);
        return;
    }

    if (precision == 1)
        snprintf(out, out_sz, "%.1f", temp_c);
    else if (precision >= 2)
        snprintf(out, out_sz, "%.2f", temp_c);
    else
        snprintf(out, out_sz, "%.0f", temp_c);
}

static void format_build_volume_temp(char *out, size_t out_sz, float temp_c)
{
    const char *tmpl = locale_get("diagnostics.build_volume_fmt");
    size_t used = 0;
    bool substituted = false;

    if (!out || out_sz == 0)
        return;
    out[0] = '\0';

    for (const char *p = tmpl; *p && used + 1 < out_sz;) {
        if (p[0] == '%' && p[1] == '%') {
            out[used++] = '%';
            p += 2;
            continue;
        }
        if (p[0] == '%' && !substituted) {
            const char *q = p + 1;
            int precision = 0;

            /* Optional single-argument positional specifier "1$" */
            if (q[0] == '1' && q[1] == '$')
                q += 2;

            while (*q == '-' || *q == '+' || *q == ' ' || *q == '#' || *q == '0')
                q++;
            while (*q >= '0' && *q <= '9')
                q++;

            if (*q == '.') {
                q++;
                int prec_val = 0;
                while (*q >= '0' && *q <= '9') {
                    if (prec_val < 10)
                        prec_val = prec_val * 10 + (*q - '0');
                    q++;
                }
                precision = prec_val;
            }

            if (*q == 'l' || *q == 'L')
                q++;

            if (*q == 'f' || *q == 'F' || *q == 'g' || *q == 'G' ||
                *q == 'd' || *q == 'i' || *q == 's') {
                char num[24];
                format_temp_value(num, sizeof(num), temp_c, *q, precision);
                append_str(out, out_sz, &used, num);
                p = q + 1;
                substituted = true;
                continue;
            }
        }
        out[used++] = *p++;
    }

    if (!substituted) {
        char fallback[24];
        snprintf(fallback, sizeof(fallback), " %.0f C", temp_c);
        append_str(out, out_sz, &used, fallback);
    }
    out[used] = '\0';
}

static int last_fan_btn_state = -1;

static void set_label_if_changed(lv_obj_t *label, const char *text)
{
    const char *current = lv_label_get_text(label);
    if (!current || strcmp(current, text) != 0)
        lv_label_set_text(label, text);
}

static void refresh_export(void)
{
    int result = atomic_load(&export_state);
    const char *key;
    switch (result) {
    case EXPORT_IDLE: return;
    case EXPORT_BUSY: key = "diagnostics.export_started"; break;
    case DENEB_EXPORT_SAVED: key = "diagnostics.export_saved"; break;
    case DENEB_EXPORT_NO_USB: key = "diagnostics.usb_required"; break;
    case DENEB_EXPORT_EXISTS: key = "diagnostics.export_exists"; break;
    default: key = "diagnostics.export_failed"; break;
    }
    if (result == EXPORT_BUSY)
        lv_obj_add_state(export_button, LV_STATE_DISABLED);
    else
        lv_obj_remove_state(export_button, LV_STATE_DISABLED);
    set_label_if_changed(status_label, locale_get(key));
}

static void update_diag_labels(void)
{
    const printer_state_t *s = backend_get_state();
    char buf[64];

    refresh_export();
    if (!s)
        return;

    locale_format_s(buf, sizeof(buf), "diagnostics.air_manager_fmt",
                    s->topcap_present
                        ? locale_get("diagnostics.present")
                        : locale_get("diagnostics.not_present"));
    set_label_if_changed(air_label, buf);
    format_build_volume_temp(buf, sizeof(buf), s->topcap_temp_cur);
    set_label_if_changed(build_temp_label, buf);
    locale_format_s(buf, sizeof(buf), "diagnostics.fan_fmt",
                    fan_on ? locale_get("diagnostics.on")
                           : locale_get("diagnostics.off"));
    set_label_if_changed(fan_label, buf);
    if (fan_btn && last_fan_btn_state != fan_on) {
        last_fan_btn_state = fan_on;
        ui_style_btn(fan_btn, fan_on ? UI_BTN_SUCCESS : UI_BTN_DEFAULT);
    }
}

static void fan_toggle_cb(lv_event_t *e)
{
    char gcode[32];
    int next_fan_on;

    (void)e;
    next_fan_on = !fan_on;
    if (deneb_gcode_format_air_manager_fan(next_fan_on, gcode,
                                           sizeof(gcode)) < 0 ||
        backend_send_gcode(gcode) != 0)
        return;
    fan_on = next_fan_on;
    update_diag_labels();
}

static void *write_summary(void *unused)
{
    (void)unused;
#if !defined(DIAGNOSTICS_USB_EXPORT)
    /* Unreachable: export_summary_cb returns early under the same switch,
     * and the RAM preview has no writable USB mount to save through. */
    deneb_export_result_t result = DENEB_EXPORT_FAILED;
#else
    int count;
    char *json = deneb_diagnostics_report(&snapshot, DENEB_VERSION, &count);
    deneb_export_result_t result = !json ? DENEB_EXPORT_FAILED :
#ifdef DENEB_USB_MEDIA
        (deneb_export_result_t)usb_media_export(json);
#else
        deneb_diagnostics_export_usb(json, count);
#endif
    free(json);
#endif
    memset(&snapshot, 0, sizeof(snapshot));
    atomic_store(&export_state, result);
    return NULL;
}

static void export_summary_cb(lv_event_t *e)
{
    (void)e;
#ifndef DIAGNOSTICS_USB_EXPORT
    return;
#endif
    if (atomic_load(&export_state) == EXPORT_BUSY)
        return;
    const printer_state_t *state = backend_get_state();
    pthread_t worker;
    atomic_store(&export_state, EXPORT_BUSY);
    if (state)
        snapshot = *state;
    if (!state || pthread_create(&worker, NULL, write_summary, NULL)) {
        memset(&snapshot, 0, sizeof(snapshot));
        atomic_store(&export_state, DENEB_EXPORT_FAILED);
    } else {
        pthread_detach(worker);
    }
    refresh_export();
}

static lv_obj_t *diagnostics_create(void)
{
    diagnostics_screen = ui_create_screen(8, 7, true);
    lv_obj_set_flex_flow(diagnostics_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(diagnostics_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *telem_card = ui_create_card(diagnostics_screen, 300, LV_SIZE_CONTENT, 8);
    lv_obj_set_style_pad_hor(telem_card, 10, 0);
    lv_obj_set_flex_flow(telem_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(telem_card, 5, 0);

    lv_obj_t *info = lv_label_create(telem_card);
    lv_label_set_text(info, locale_get("diagnostics.message"));
    lv_obj_set_width(info, 276);
    lv_label_set_long_mode(info, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(info, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(info, &deneb_font_12, 0);

    ui_create_divider(telem_card, 276);

    air_label = lv_label_create(telem_card);
    lv_label_set_text_fmt(air_label, locale_get("diagnostics.air_manager_fmt"),
                          locale_get("diagnostics.unknown"));
    lv_obj_set_style_text_color(air_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(air_label, &deneb_font_12, 0);

    build_temp_label = lv_label_create(telem_card);
    lv_label_set_text(build_temp_label, locale_get("diagnostics.build_volume_unknown"));
    lv_obj_set_style_text_color(build_temp_label, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_set_style_text_font(build_temp_label, &deneb_font_12, 0);

    fan_btn = ui_create_btn(diagnostics_screen, 300, 34, "", &deneb_font_12,
                            UI_BTN_DEFAULT, fan_toggle_cb, NULL, &fan_label);
    lv_label_set_text_fmt(fan_label, locale_get("diagnostics.fan_fmt"),
                          locale_get("diagnostics.off"));

    export_button = ui_create_btn(diagnostics_screen, 300, 36,
                  locale_get("diagnostics.export_logs"), &deneb_font_12,
                  UI_BTN_PRIMARY, export_summary_cb, NULL, NULL);

#ifdef DENEB_RAM_PREVIEW
    lv_obj_add_state(fan_btn, LV_STATE_DISABLED);
#endif
#ifndef DIAGNOSTICS_USB_EXPORT
    lv_obj_add_state(export_button, LV_STATE_DISABLED);
#endif
    status_label = lv_label_create(diagnostics_screen);
    lv_label_set_text(status_label, "");
    lv_obj_set_width(status_label, 300);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_12, 0);
    refresh_export();

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
    ui_create_btn(diagnostics_screen, 300, 36, locale_get("lan.title"),
                  &deneb_font_12, UI_BTN_DEFAULT, open_lan_history, NULL, NULL);
#endif
    return diagnostics_screen;
}

static void diagnostics_destroy(void)
{
    diagnostics_screen = NULL;
    status_label = NULL;
    export_button = NULL;
    air_label = NULL;
    build_temp_label = NULL;
    fan_btn = NULL;
    fan_label = NULL;
    last_fan_btn_state = -1;
}

const screen_ops_t screen_diagnostics = {
    .name = "maintenance.diagnostics",
    .create = diagnostics_create,
    .destroy = diagnostics_destroy,
    .show_back = true,
    .refresh = update_diag_labels,
    .refresh_period_ms = 1000,
};
