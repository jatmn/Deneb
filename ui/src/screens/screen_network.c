/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Network configuration screen. LVGL v9.
 * Wi-Fi station setup and Wi-Fi / Ethernet USB import.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "wifi_setup.h"
#include "eth_setup.h"
#include "net_utils.h"
#include "tls_fingerprint.h"
#include "ui_theme.h"
#include "preview_menu.h"
#include "lvgl.h"
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
#include "admin_settings.h"
#include "screen_setup.h"
#include "wifi_keyboard.h"
#include "backend_comm.h"
#endif

#include <arpa/inet.h>
#include <ctype.h>
#include <ifaddrs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

static lv_obj_t *network_screen = NULL;
static lv_obj_t *hostname_label = NULL;
static lv_obj_t *wifi_status_label = NULL;
static lv_obj_t *eth_status_label = NULL;
#ifndef DENEB_RAM_PREVIEW
static lv_obj_t *status_label = NULL;
static lv_obj_t *wifi_switch = NULL;
static lv_obj_t *import_wifi_btn = NULL;
static lv_obj_t *import_eth_btn = NULL;
static lv_obj_t *reset_eth_btn = NULL;

/* A UI timer owns the job slot until it consumes the published result. */
static atomic_bool job_running;
static lv_timer_t *import_timer;
static lv_timer_t *wifi_toggle_timer;
/* The network applies a change after the command for it has returned. */
#define FOLLOW_PERIOD_MS 2000
#define FOLLOW_COUNT 10
static lv_timer_t *follow_timer;
static int follow_left;
static uint32_t follow_mark;
static enum { IMPORT_WIFI, IMPORT_ETH, FORGET_WIFI, SAVE_WIFI } network_action;
#ifdef DENEB_IMAGE_ADMIN
static lv_obj_t *setup_wifi_btn, *wifi_panel;
static struct {
    char ssid[33], password[64];
    bool sae;
} station;
static lv_obj_t *forget_wifi_btn;
static char selected_ssid[WIFI_SETUP_MAX_SSID];
#endif
static const char *import_result_key;
static char import_result_argument[WIFI_SETUP_MAX_SSID];
static bool wifi_toggle_enable;
static wifi_result_t wifi_toggle_result;
#endif
#ifdef BACKEND_COMM_STUB
static int catalog_placeholder_mode = 0;
/* The example station. Set, the page shows it saved and switched on. */
static bool catalog_wifi_on;
static const char example_ssid[] = "Studio Wi-Fi";

void screen_network_set_catalog_placeholder_mode(int enabled)
{
    catalog_placeholder_mode = enabled != 0;
}
#endif

#ifndef DENEB_RAM_PREVIEW
static void set_status_text(const char *text)
{
    if (!status_label)
        return;
    lv_label_set_text(status_label, text ? text : "");
    if (text && text[0]) {
        lv_obj_remove_flag(status_label, LV_OBJ_FLAG_HIDDEN);
#ifdef DENEB_IMAGE_ADMIN
        lv_obj_scroll_to_view(status_label, LV_ANIM_OFF);
#endif
    } else
        lv_obj_add_flag(status_label, LV_OBJ_FLAG_HIDDEN);
}

/* ------------------------------------------------------------------ */
/* Background import thread                                            */
/* ------------------------------------------------------------------ */

static void *import_thread(void *arg)
{
    (void)arg;
#ifdef DENEB_IMAGE_ADMIN
    if (network_action == SAVE_WIFI) {
        int result = deneb_wifi_client(station.ssid, station.password, station.sae);
        explicit_bzero(&station, sizeof(station));
        import_result_argument[0] = '\0';
        import_result_key = result == 0 ? "network.wifi_configured" :
                            result == 1 ? "network.wifi_reload" :
                            result == -2 ? "admin.unknown" : "settings.save_unconfirmed";
    } else if (network_action == FORGET_WIFI) {
        int result = deneb_wifi_forget(selected_ssid);
        import_result_argument[0] = '\0';
        import_result_key = result == 0 ? "network.wifi_disconnected" :
                            result == 1 ? "network.forget_reload" : "network.forget_failed";
    } else
#endif
    {
        import_result_key = network_action == IMPORT_ETH ?
            eth_setup_import(import_result_argument, sizeof(import_result_argument)) :
            wifi_setup_import(import_result_argument, sizeof(import_result_argument));
    }
    atomic_store_explicit(&job_running, false, memory_order_release);
    return NULL;
}

static void *wifi_toggle_thread(void *arg)
{
    (void)arg;
    wifi_toggle_result = wifi_setup_set_enabled(wifi_toggle_enable);
    atomic_store_explicit(&job_running, false, memory_order_release);
    return NULL;
}

static bool network_busy(void)
{
#ifdef DENEB_IMAGE_ADMIN
    if (wifi_panel) return true;
#endif
    return import_timer || wifi_toggle_timer;
}
#endif

/* ------------------------------------------------------------------ */
/* UI refresh                                                          */
/* ------------------------------------------------------------------ */

static void refresh_hostname(void)
{
    if (!hostname_label)
        return;
#ifdef BACKEND_COMM_STUB
    if (catalog_placeholder_mode) {
        lv_label_set_text(hostname_label, "Deneb-Printer");
        return;
    }
#endif
    char name[96];
    net_read_command(name, sizeof(name),
                     "uci -q get system.@system[0].hostname 2>/dev/null || "
                     "uci -q get ultimaker.system.printer_name 2>/dev/null || "
                     "cat /proc/sys/kernel/hostname");
    lv_label_set_text(hostname_label,
                      name[0] ? name : locale_get("diagnostics.unknown"));
}

static void refresh_wifi_status(void)
{
    if (!wifi_status_label)
        return;
#ifdef BACKEND_COMM_STUB
    if (catalog_placeholder_mode) {
        char status[128] = "WiFi not configured";
        if (catalog_wifi_on)
            locale_format_s(status, sizeof(status), "network.wifi_connecting_fmt", example_ssid);
        lv_label_set_text(wifi_status_label, status);
        return;
    }
#endif
    char status[128];
    wifi_setup_get_status(status, sizeof(status));
    lv_label_set_text(wifi_status_label, status);
}

static void refresh_eth_status(void)
{
    if (!eth_status_label)
        return;
#ifdef BACKEND_COMM_STUB
    if (catalog_placeholder_mode) {
        lv_label_set_text(eth_status_label, "Ethernet not connected");
        return;
    }
#endif
    char status[128];
    eth_setup_get_status(status, sizeof(status));
    lv_label_set_text(eth_status_label, status);
}

#ifdef DENEB_RAM_PREVIEW
static void refresh_connections(lv_event_t *e)
{
    (void)e;
    refresh_wifi_status();
    refresh_eth_status();
}
#else
static void stop_following(void)
{
    if (follow_timer)
        lv_timer_delete(follow_timer);
    follow_timer = NULL;
}

/* 192.0.2.1 is not shown by a line with 192.0.2.15. */
static bool line_shows(const lv_obj_t *label, const char *address)
{
    const char *text = lv_label_get_text(label);
    size_t length = strlen(address);
    for (const char *at = text; (at = strstr(at, address)); at++)
        if ((at == text || !isdigit((unsigned char)at[-1])) && !isdigit((unsigned char)at[length]))
            return true;
    return false;
}

/* One number for the printer's IPv4 addresses and where they are. Also say
 * whether the two status lines show an address of each interface. */
static uint32_t address_mark(bool *shown)
{
    struct ifaddrs *all;
    uint32_t mark = 0;
    const char *name = "";
    bool found = true;
    *shown = true;
    if (getifaddrs(&all))
        return 0;
    for (const struct ifaddrs *i = all; i; i = i->ifa_next) {
        struct sockaddr_in address;
        char text[INET_ADDRSTRLEN] = "";
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !strcmp(i->ifa_name, "lo"))
            continue;
        memcpy(&address, i->ifa_addr, sizeof(address));
        mark = mark * 31 + ntohl(address.sin_addr.s_addr) + (unsigned char)i->ifa_name[0];
        inet_ntop(AF_INET, &address.sin_addr, text, sizeof(text));
        if (strcmp(name, i->ifa_name)) {
            *shown = *shown && found;
            found = false;
            name = i->ifa_name;
        }
        found = found || line_shows(wifi_status_label, text) || line_shows(eth_status_label, text);
    }
    *shown = *shown && found;
    freeifaddrs(all);
    return mark;
}

static void show_connections(void)
{
    bool shown;
    follow_mark = address_mark(&shown);
    refresh_wifi_status();
    refresh_eth_status();
}

/* The status lines run programs, which holds up the screen. So they run again
 * only for a changed address, or for one that they missed. */
static void follow_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    bool shown;
    if (follow_mark != address_mark(&shown) || !shown)
        show_connections();
    if (--follow_left <= 0)
        stop_following();
}

/* Show the connections now, and the new address once it is there. */
static void follow_connections(void)
{
    stop_following();
    if (!network_screen)
        return;
    show_connections();
    follow_left = FOLLOW_COUNT;
    follow_timer = lv_timer_create(follow_timer_cb, FOLLOW_PERIOD_MS, NULL);
}

static void refresh_wifi_switch(void)
{
    if (!wifi_switch)
        return;

#ifdef BACKEND_COMM_STUB
    if (catalog_placeholder_mode) {
        /* A saved station is on, and the idle page lets it be switched off. */
        if (catalog_wifi_on) {
            lv_obj_add_state(wifi_switch, LV_STATE_CHECKED);
            lv_obj_remove_state(wifi_switch, LV_STATE_DISABLED);
        } else {
            lv_obj_remove_state(wifi_switch, LV_STATE_CHECKED);
            lv_obj_add_state(wifi_switch, LV_STATE_DISABLED);
        }
        return;
    }
#endif

    if (wifi_setup_is_enabled())
        lv_obj_add_state(wifi_switch, LV_STATE_CHECKED);
    else
        lv_obj_remove_state(wifi_switch, LV_STATE_CHECKED);

    if (network_busy() || !wifi_setup_is_configured())
        lv_obj_add_state(wifi_switch, LV_STATE_DISABLED);
    else
        lv_obj_remove_state(wifi_switch, LV_STATE_DISABLED);
}

static void refresh_buttons(void)
{
#ifdef BACKEND_COMM_STUB
    if (catalog_placeholder_mode) {
        if (reset_eth_btn)
            lv_obj_add_flag(reset_eth_btn, LV_OBJ_FLAG_HIDDEN);
#ifdef DENEB_IMAGE_ADMIN
        if (forget_wifi_btn) lv_obj_set_hidden(forget_wifi_btn, !catalog_wifi_on);
#endif
        refresh_wifi_switch();
        return;
    }
#endif
    int eth_static = eth_setup_is_static();
    bool busy = network_busy();

#ifdef DENEB_IMAGE_ADMIN
    if (setup_wifi_btn) lv_obj_set_disabled(setup_wifi_btn, busy || !deneb_setup_ready());
    if (forget_wifi_btn) {
        lv_obj_set_hidden(forget_wifi_btn, !wifi_setup_is_configured());
        lv_obj_set_disabled(forget_wifi_btn, busy);
    }
#endif
    if (reset_eth_btn) {
        if (eth_static)
            lv_obj_remove_flag(reset_eth_btn, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(reset_eth_btn, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_t *buttons[] = {
        import_wifi_btn, import_eth_btn, reset_eth_btn
    };
    for (unsigned int i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        if (!buttons[i])
            continue;
        if (busy)
            lv_obj_add_state(buttons[i], LV_STATE_DISABLED);
        else
            lv_obj_remove_state(buttons[i], LV_STATE_DISABLED);
    }

    refresh_wifi_switch();
}

static bool start_job(lv_timer_t **timer, lv_timer_cb_t poll, void *(*work)(void *),
                      bool refresh_controls)
{
    *timer = lv_timer_create(poll, 200, NULL);
    if (!*timer)
        return false;

    if (refresh_controls)
        refresh_buttons();

    atomic_store_explicit(&job_running, true, memory_order_relaxed);
    pthread_t tid;
    if (pthread_create(&tid, NULL, work, NULL) != 0) {
        atomic_store_explicit(&job_running, false, memory_order_relaxed);
        lv_timer_delete(*timer);
        *timer = NULL;
        return false;
    }
    pthread_detach(tid);
    return true;
}

/* ------------------------------------------------------------------ */
/* Timer callback for polling import result                            */
/* ------------------------------------------------------------------ */

/* Show the settings a finished job left, then scroll to its result: a
 * saved or forgotten station shows or hides Forget Wi-Fi above it. */
static void show_import_result(void)
{
    refresh_hostname();
    follow_connections();
    refresh_buttons();
    if (import_result_argument[0]) {
        char message[128];
        locale_format_s(message, sizeof(message), import_result_key, import_result_argument);
        set_status_text(message);
    } else {
        set_status_text(locale_get(import_result_key));
    }
}

static void import_poll_timer_cb(lv_timer_t *timer)
{
    if (atomic_load_explicit(&job_running, memory_order_acquire))
        return;

    lv_timer_delete(timer);
    import_timer = NULL;
    show_import_result();
}

static void wifi_toggle_poll_timer_cb(lv_timer_t *timer)
{
    if (atomic_load_explicit(&job_running, memory_order_acquire))
        return;

    const char *key;
    switch (wifi_toggle_result) {
    case WIFI_OK:
        key = wifi_toggle_enable ? "network.wifi_enabled" : "network.wifi_disabled";
        break;
    case WIFI_ERR_NO_SSID:
        key = "network.wifi_no_config";
        break;
    default:
        key = "network.wifi_toggle_failed";
        break;
    }
    set_status_text(locale_get(key));
    lv_timer_delete(timer);
    wifi_toggle_timer = NULL;
    follow_connections();
    refresh_buttons();
}

/* ------------------------------------------------------------------ */
/* Button callbacks — WiFi                                             */
/* ------------------------------------------------------------------ */

static void import_wifi_cb(lv_event_t *e)
{
    (void)e;
    if (network_busy()) {
        set_status_text(locale_get("network.import_running"));
        return;
    }
#ifndef NET_USB_IMPORT_CHILD
    /* Only an already mounted drive can be checked here. The installed
     * image mounts it in the worker, which reports a missing drive. */
    char path[160];
    wifi_result_t res = wifi_setup_find_config(path, sizeof(path));
    if (res == WIFI_ERR_NO_USB) {
        set_status_text(locale_get("network.no_usb"));
        return;
    }
    if (res == WIFI_ERR_NO_FILE) {
        set_status_text(locale_get("network.no_wifi_txt"));
        return;
    }
#endif
    set_status_text(locale_get("network.importing"));
    network_action = IMPORT_WIFI;
    if (!start_job(&import_timer, import_poll_timer_cb, import_thread, false))
        set_status_text(locale_get("network.import_start_failed"));
}

/* ------------------------------------------------------------------ */
/* Button callbacks — Ethernet                                         */
/* ------------------------------------------------------------------ */

static void import_eth_cb(lv_event_t *e)
{
    (void)e;
    if (network_busy()) {
        set_status_text(locale_get("network.import_running"));
        return;
    }
#ifndef NET_USB_IMPORT_CHILD
    char path[160];
    eth_result_t res = eth_setup_find_config(path, sizeof(path));
    if (res == ETH_ERR_NO_USB) {
        set_status_text(locale_get("network.no_usb"));
        return;
    }
    if (res == ETH_ERR_NO_FILE) {
        set_status_text(locale_get("network.no_eth_txt"));
        return;
    }
#endif
    set_status_text(locale_get("network.importing_eth"));
    network_action = IMPORT_ETH;
    if (!start_job(&import_timer, import_poll_timer_cb, import_thread, false))
        set_status_text(locale_get("network.import_start_failed"));
}

static void reset_eth_cb(lv_event_t *e)
{
    (void)e;
    if (network_busy()) return;
    eth_setup_clear();
    set_status_text(locale_get("network.eth_reset"));
    follow_connections();
    refresh_buttons();
}

static void wifi_switch_cb(lv_event_t *e)
{
    (void)e;
    if (!wifi_switch)
        return;

    if (network_busy()) {
        set_status_text(locale_get("network.import_running"));
        refresh_wifi_switch();
        return;
    }

    int enable = lv_obj_has_state(wifi_switch, LV_STATE_CHECKED);
    if (enable && !wifi_setup_is_configured()) {
        set_status_text(locale_get("network.wifi_no_config"));
        refresh_wifi_switch();
        return;
    }

    set_status_text(locale_get(enable ? "network.wifi_turning_on" :
                                        "network.wifi_turning_off"));
    wifi_toggle_enable = enable;
    if (!start_job(&wifi_toggle_timer, wifi_toggle_poll_timer_cb, wifi_toggle_thread, true)) {
        set_status_text(locale_get("network.wifi_toggle_failed"));
        refresh_buttons();
    }
}

#ifdef DENEB_IMAGE_ADMIN
/* A keyboard deletes itself before giving us its borrowed result. While
 * the overlay is open only this page owns the input. After Save, the job
 * slot keeps it private to the worker until the UI consumes the result. */
static void cancel_wifi(lv_event_t *e)
{
    (void)e;
    if (!wifi_panel) return;
    lv_obj_delete(wifi_panel);
    wifi_panel = NULL;
    explicit_bzero(&station, sizeof(station));
}

/* Covering this page would discard the name or password being typed. */
bool network_editor_open(void)
{
    return wifi_panel != NULL;
}

static bool can_setup_wifi(void)
{
    return !network_busy() && deneb_setup_ready() && backend_manual_action_allowed() &&
           !backend_is_stop_print_inflight();
}

static void save_wifi(lv_event_t *e)
{
    station.sae = lv_event_get_user_data(e) != NULL;
    lv_obj_delete(wifi_panel);
    wifi_panel = NULL;
    if (can_setup_wifi()) {
        network_action = SAVE_WIFI;
        set_status_text(locale_get("network.wifi_turning_on"));
        if (start_job(&import_timer, import_poll_timer_cb, import_thread, true))
            return;
        set_status_text(locale_get("settings.save_failed"));
        refresh_buttons();
    } else {
        set_status_text(locale_get("material.busy"));
    }
    explicit_bzero(&station, sizeof(station));
}

static void show_wifi_choices(void)
{
    wifi_panel = ui_create_transparent_box(lv_layer_top(), 320, 240);
    lv_obj_set_clickable(wifi_panel, true);
    lv_obj_set_style_bg_color(wifi_panel, lv_color_hex(UI_COLOR_BG), 0);
    lv_obj_set_style_bg_opa(wifi_panel, LV_OPA_COVER, 0);
    lv_obj_t *name = lv_label_create(wifi_panel);
    lv_obj_set_width(name, 296);
    lv_obj_set_pos(name, 12, 10);
    lv_obj_set_style_text_font(name, &deneb_font_14, 0);
    lv_obj_set_style_text_color(name, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_label_set_text(name, station.ssid);
    lv_obj_t *note = lv_label_create(wifi_panel);
    lv_obj_set_width(note, 296);
    lv_obj_set_pos(note, 12, 55);
    lv_obj_set_style_text_font(note, &deneb_font_14, 0);
    lv_obj_set_style_text_color(note, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_label_set_text(note, locale_get("network.replace_wifi"));
    lv_obj_t *cancel = ui_create_btn(wifi_panel, 296, 40, locale_get("print.cancel"),
                                    &deneb_font_14, UI_BTN_DEFAULT, cancel_wifi, NULL, NULL);
    lv_obj_set_pos(cancel, 12, 138);
    for (int sae = 0; sae <= 1; sae++) {
        char text[128];
        const char *mode = sae ? "WPA3" : "WPA2";
        if (locale_format_s(text, sizeof(text), "network.save_wifi_fmt", mode))
            snprintf(text, sizeof(text), "Save %s", mode);
        lv_obj_t *save = ui_create_btn(wifi_panel, 144, 40, text, &deneb_font_14,
                                      UI_BTN_PRIMARY, save_wifi, (void *)(uintptr_t)sae, NULL);
        lv_obj_set_pos(save, 12 + 152 * sae, 188);
    }
}

static void password_done(const char *value, void *user)
{
    (void)user;
    wifi_panel = NULL;
    if (!value || strlen(value) >= sizeof(station.password) || !deneb_wifi_valid(station.ssid, value)) {
        explicit_bzero(&station, sizeof(station));
        if (value) set_status_text(locale_get("settings.save_failed"));
        return;
    }
    memcpy(station.password, value, strlen(value) + 1);
    show_wifi_choices();
}

static void ssid_done(const char *value, void *user)
{
    (void)user;
    wifi_panel = NULL;
    if (!value) return;
    /* The keyboard only accepts printable ASCII, up to 32 bytes here. */
    if (strlen(value) < sizeof(station.ssid)) {
        memcpy(station.ssid, value, strlen(value) + 1);
        wifi_panel = wifi_keyboard_open(lv_layer_top(), locale_get("network.password"),
                                        true, password_done, NULL);
    }
    if (!wifi_panel) {
        explicit_bzero(&station, sizeof(station));
        set_status_text(locale_get("settings.save_failed"));
    }
}

static void setup_wifi_cb(lv_event_t *e)
{
    (void)e;
    if (!can_setup_wifi()) {
        set_status_text(locale_get("material.busy"));
        return;
    }
    wifi_panel = wifi_keyboard_open(lv_layer_top(), "SSID", false, ssid_done, NULL);
    if (!wifi_panel) set_status_text(locale_get("settings.save_failed"));
}

static void confirm_forget(lv_event_t *e)
{
    (void)e;
    screen_mgr_pop();
    if (network_busy() || !backend_manual_action_allowed() || backend_is_stop_print_inflight()) {
        set_status_text(locale_get("install.busy"));
        return;
    }
    network_action = FORGET_WIFI;
    set_status_text(locale_get("network.wifi_turning_off"));
    if (!start_job(&import_timer, import_poll_timer_cb, import_thread, true)) {
        set_status_text(locale_get("network.forget_failed"));
        refresh_buttons();
    }
}

static void cancel_forget(lv_event_t *e)
{
    (void)e;
    screen_mgr_pop();
}

static lv_obj_t *forget_create(void)
{
    lv_obj_t *page = ui_create_screen(8, 8, true);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *name = lv_label_create(page);
    lv_obj_set_width(name, 296);
    lv_obj_set_style_text_color(name, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_label_set_text(name, selected_ssid);
    lv_obj_t *note = lv_label_create(page);
    lv_obj_set_width(note, 296);
    lv_obj_set_style_text_font(note, &deneb_font_12, 0);
    lv_label_set_text(note, locale_get("network.forget_note"));
    ui_create_btn(page, 296, 38, locale_get("print.cancel"), &deneb_font_14,
                  UI_BTN_DEFAULT, cancel_forget, NULL, NULL);
    ui_create_btn(page, 296, 38, locale_get("network.disconnect_wifi"), &deneb_font_14,
                  UI_BTN_DANGER, confirm_forget, NULL, NULL);
    return page;
}

static void forget_wifi_cb(lv_event_t *e)
{
    (void)e;
    static const screen_ops_t confirm = {
        .name = "settings.network", .create = forget_create, .show_back = true
    };
    if (network_busy()) return;
    net_read_command(selected_ssid, sizeof(selected_ssid), "uci -q get wireless.sta.ssid 2>/dev/null");
    if (selected_ssid[0])
        screen_mgr_push(&confirm);
    else
        set_status_text(locale_get("network.wifi_no_config"));
}
#endif

#endif
static void create_status_row(lv_obj_t *parent, const char *label_text,
                              uint32_t value_color, lv_obj_t **value_out)
{
    lv_obj_t *row = ui_create_transparent_box(parent, 278, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *lbl = lv_label_create(row);
    lv_label_set_text(lbl, label_text);
    lv_obj_set_style_text_color(lbl, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl, &deneb_font_12, 0);

    *value_out = lv_label_create(row);
    lv_obj_set_style_text_color(*value_out, lv_color_hex(value_color), 0);
    lv_obj_set_style_text_font(*value_out, &deneb_font_12, 0);
    lv_label_set_long_mode(*value_out, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(*value_out, 196);
    lv_obj_set_style_text_align(*value_out, LV_TEXT_ALIGN_RIGHT, 0);
}

#ifndef DENEB_RAM_PREVIEW
static void create_action_btn(lv_obj_t *parent, const char *icon,
                              uint32_t icon_color, const char *text,
                              lv_event_cb_t cb, lv_obj_t **btn_out)
{
    lv_obj_t *btn = ui_create_list_row(parent, 300, 32, icon, icon_color,
                                       text, &deneb_font_12, false, false,
                                       cb, NULL);
    if (btn_out)
        *btn_out = btn;
}

static void create_wifi_switch(lv_obj_t *parent)
{
    wifi_switch = ui_create_switch_row(parent, locale_get("network.wifi_power"));
    lv_obj_add_event_cb(wifi_switch, wifi_switch_cb, LV_EVENT_VALUE_CHANGED,
                        NULL);
    refresh_wifi_switch();
}
#endif

/* The owner compares this with the browser's certificate viewer on the
 * first visit. The file is read once per visit to this screen. */
static void create_certificate_card(lv_obj_t *parent)
{
    lv_obj_t *card = ui_create_card(parent, 300, LV_SIZE_CONTENT, 7);
    lv_obj_set_style_pad_hor(card, 10, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(card, 4, 0);

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, locale_get("network.web_cert_label"));
    lv_obj_set_width(title, 278);
    lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(title, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(title, &deneb_font_12, 0);

    uint8_t digest[32];
    char text[TLS_FINGERPRINT_TEXT_SIZE];
    tls_fingerprint_result_t result = TLS_FINGERPRINT_ABSENT;
#ifdef BACKEND_COMM_STUB
    if (!catalog_placeholder_mode)
#endif
        result = tls_fingerprint_read(DENEB_WEB_TLS_DIR, DENEB_WEB_TLS_FILE, digest);

    lv_obj_t *value = lv_label_create(card);
    if (result == TLS_FINGERPRINT_OK) {
        tls_fingerprint_format(digest, text);
        lv_label_set_text(value, text);
        lv_obj_set_style_text_font(value, &deneb_font_14, 0);
    } else {
        lv_label_set_text(value, locale_get(result == TLS_FINGERPRINT_ABSENT ?
                                            "network.web_cert_absent" :
                                            "network.web_cert_invalid"));
        lv_obj_set_style_text_font(value, &deneb_font_12, 0);
    }
    lv_obj_set_width(value, 278);
    lv_label_set_long_mode(value, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(value, lv_color_hex(UI_COLOR_TEXT), 0);
}

static lv_obj_t *network_create(void)
{
    network_screen = ui_create_screen(8, 6, true);
    lv_obj_set_flex_flow(network_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(network_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* Structured connection telemetry card */
    lv_obj_t *info_card = ui_create_card(network_screen, 300, LV_SIZE_CONTENT, 7);
    lv_obj_set_style_pad_hor(info_card, 10, 0);
    lv_obj_set_flex_flow(info_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(info_card, 5, 0);

    create_status_row(info_card, locale_get("network.hostname_label"),
                      UI_COLOR_TEXT, &hostname_label);
    refresh_hostname();

    ui_create_divider(info_card, 278);

    create_status_row(info_card, locale_get("network.wifi_label"),
                      UI_COLOR_CYAN, &wifi_status_label);
    refresh_wifi_status();

    ui_create_divider(info_card, 278);

    create_status_row(info_card, locale_get("network.eth_label"),
                      UI_COLOR_TEXT, &eth_status_label);
    refresh_eth_status();

#ifdef DENEB_RAM_PREVIEW
    preview_notice(network_screen);
    ui_create_btn(network_screen, 300, 34, locale_get("admin.refresh"),
                  &deneb_font_12, UI_BTN_DEFAULT, refresh_connections, NULL, NULL);
    preview_locked_row(network_screen, LV_SYMBOL_WIFI, "network.wifi_power");
    preview_locked_row(network_screen, LV_SYMBOL_WIFI, "network.import_wifi");
    preview_locked_row(network_screen, LV_SYMBOL_USB, "network.import_eth");
    preview_locked_row(network_screen, LV_SYMBOL_REFRESH, "network.reset_eth");
#else
    create_wifi_switch(network_screen);
#ifdef DENEB_IMAGE_ADMIN
    lv_obj_add_event_cb(network_screen, cancel_wifi, LV_EVENT_CANCEL, NULL);
    create_action_btn(network_screen, LV_SYMBOL_WIFI, UI_COLOR_CYAN,
                      locale_get("network.setup_wifi"), setup_wifi_cb, &setup_wifi_btn);
#endif

    create_action_btn(network_screen, LV_SYMBOL_WIFI, UI_COLOR_CYAN,
                      locale_get("network.import_wifi"),
                      import_wifi_cb, &import_wifi_btn);
    create_action_btn(network_screen, LV_SYMBOL_USB, UI_COLOR_CYAN,
                      locale_get("network.import_eth"),
                      import_eth_cb, &import_eth_btn);
    create_action_btn(network_screen, LV_SYMBOL_REFRESH, UI_COLOR_TEXT_DIM,
                      locale_get("network.reset_eth"),
                      reset_eth_cb, &reset_eth_btn);
#ifdef DENEB_IMAGE_ADMIN
    create_action_btn(network_screen, LV_SYMBOL_TRASH, UI_COLOR_DANGER,
                      locale_get("network.disconnect_wifi"), forget_wifi_cb, &forget_wifi_btn);
#endif

    status_label = lv_label_create(network_screen);
    lv_label_set_text(status_label, "");
    lv_obj_set_width(status_label, 300);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_12, 0);
    lv_obj_add_flag(status_label, LV_OBJ_FLAG_HIDDEN);

    refresh_buttons();

#endif
    create_certificate_card(network_screen);
    return network_screen;
}

static void network_destroy(void)
{
#ifndef DENEB_RAM_PREVIEW
    if (import_timer && (network_action == IMPORT_WIFI || network_action == IMPORT_ETH)) {
        for (int i = 0; i < 30 &&
             atomic_load_explicit(&job_running, memory_order_acquire); i++)
            usleep(100000);
    }
    stop_following();
    status_label = NULL;
    wifi_switch = NULL;
    import_wifi_btn = NULL;
    import_eth_btn = NULL;
    reset_eth_btn = NULL;
#ifdef DENEB_IMAGE_ADMIN
    cancel_wifi(NULL);
    setup_wifi_btn = NULL;
    forget_wifi_btn = NULL;
#endif
#endif
#ifdef BACKEND_COMM_STUB
    catalog_wifi_on = false;
#endif
    network_screen = NULL;
    hostname_label = NULL;
    wifi_status_label = NULL;
    eth_status_label = NULL;
}

const screen_ops_t screen_network = {
    .name = "settings.network",
    .create = network_create,
    .destroy = network_destroy,
    .show_back = true,
};

#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
/* A Wi-Fi import restarts time sync only after it saved and switched on
 * the station, so the page opens with it on, as for a saved station. An
 * Ethernet import leaves Wi-Fi as it was. Both then show the result. */
static lv_obj_t *time_sync_example(bool ethernet)
{
    catalog_wifi_on = !ethernet;
    lv_obj_t *page = network_create();
    import_result_argument[0] = '\0';
    import_result_key = ethernet ? "network.eth_ntp_restart_failed" :
                                   "network.wifi_ntp_restart_failed";
    show_import_result();
    return page;
}

static lv_obj_t *wifi_time_sync_example(void) { return time_sync_example(false); }
static lv_obj_t *eth_time_sync_example(void) { return time_sync_example(true); }

/* Only display the keyboard and choices. Never submit either form. */
static lv_obj_t *keyboard_example(void)
{
    lv_obj_t *page = network_create();
    ssid_done(example_ssid, NULL);
    if (wifi_panel) {
        for (int i = 0; i < 8; ++i)
            lv_obj_send_event(lv_obj_get_child(wifi_panel, i), LV_EVENT_CLICKED, NULL);
    }
    return page;
}

static lv_obj_t *save_example(void)
{
    lv_obj_t *page = network_create();
    memcpy(station.ssid, example_ssid, sizeof(example_ssid));
    show_wifi_choices();
    return page;
}

static lv_obj_t *forget_example(void)
{
    memcpy(selected_ssid, example_ssid, sizeof(example_ssid));
    return forget_create();
}

const screen_ops_t screen_wifi_keyboard_example = {
    .name = "settings.network", .create = keyboard_example, .destroy = network_destroy, .show_back = true
};
const screen_ops_t screen_wifi_save_example = {
    .name = "settings.network", .create = save_example, .destroy = network_destroy, .show_back = true
};
const screen_ops_t screen_wifi_forget_example = {
    .name = "settings.network", .create = forget_example, .show_back = true
};
const screen_ops_t screen_wifi_time_sync_example = {
    .name = "settings.network", .create = wifi_time_sync_example, .destroy = network_destroy, .show_back = true
};
const screen_ops_t screen_eth_time_sync_example = {
    .name = "settings.network", .create = eth_time_sync_example, .destroy = network_destroy, .show_back = true
};
#endif
