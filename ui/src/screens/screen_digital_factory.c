/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Digital Factory status controls.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "lvgl.h"

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static lv_obj_t *df_screen = NULL;
static lv_obj_t *info_label = NULL;
static lv_obj_t *status_label = NULL;
static lv_obj_t *connect_button = NULL;
static lv_obj_t *disconnect_button = NULL;
static int disconnect_armed = 0;
static bool binding_known;
static bool cloud_bound;
static uint32_t binding_checked_at;

#ifndef DF_LOCK_DIR
#define DF_LOCK_DIR "/tmp/deneb-df-lock"
#endif
#ifndef DF_STATUS_FILE
#define DF_STATUS_FILE "/tmp/deneb-df-status"
#endif
#define DF_BINDING_REFRESH_MS 5000

extern char **environ;

static void read_status(char *dst, size_t dst_size)
{
    dst[0] = '\0';
    FILE *fp = fopen(DF_STATUS_FILE, "re");
    if (!fp)
        return;
    if (!fgets(dst, dst_size, fp))
        dst[0] = '\0';
    fclose(fp);
    size_t len = strlen(dst);
    while (len > 0 && (dst[len - 1] == '\n' || dst[len - 1] == '\r'))
        dst[--len] = '\0';
}

static bool bridge_is_busy(void)
{
    struct stat lock;
    return stat(DF_LOCK_DIR, &lock) == 0 && S_ISDIR(lock.st_mode);
}

static bool query_cloud_binding(void)
{
    char *argv[] = {"uci", "-q", "get", "ultimaker.option.cluster_id", NULL};
    posix_spawn_file_actions_t actions;
    pid_t pid;
    int status;

    int rc = posix_spawn_file_actions_init(&actions);
    if (rc != 0)
        return false;
    rc = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null",
                                          O_WRONLY, 0);
    if (rc == 0)
        rc = posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    if (rc == 0)
        rc = posix_spawnp(&pid, argv[0], &actions, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0)
        return false;

    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    return waited == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool has_cloud_binding(void)
{
    uint32_t now = lv_tick_get();
    if (!binding_known || now - binding_checked_at >= DF_BINDING_REFRESH_MS) {
        cloud_bound = query_cloud_binding();
        binding_checked_at = now;
        binding_known = true;
    }
    return cloud_bound;
}

static int status_value(const char *status, const char *key,
                        char *out, size_t out_size);

static void update_button_states(const char *status)
{
    char state[32] = "";
    status_value(status, "state", state, sizeof(state));
    bool connected = strcmp(state, "connected") == 0;
    bool disconnecting = strcmp(state, "disconnecting") == 0;
    bool active = connected || strcmp(state, "reconnecting") == 0 ||
                  strcmp(state, "connecting") == 0 || strcmp(state, "enter_pin") == 0;

    /* The bridge can truncate the status before it updates the binding. */
    bool busy = disconnecting || bridge_is_busy();
    if (active || busy)
        binding_known = false;
    bool can_disconnect = !busy && (active || has_cloud_binding());

    if (!connect_button)
        goto disconnect;
    if (connected)
        lv_obj_add_state(connect_button, LV_STATE_DISABLED);
    else
        lv_obj_remove_state(connect_button, LV_STATE_DISABLED);

disconnect:
    if (!disconnect_button)
        return;
    if (can_disconnect) {
        lv_obj_remove_state(disconnect_button, LV_STATE_DISABLED);
    } else {
        disconnect_armed = 0;
        lv_obj_add_state(disconnect_button, LV_STATE_DISABLED);
    }
}

static int status_value(const char *status, const char *key,
                        char *out, size_t out_size)
{
    char needle[32];
    const char *start;
    size_t len;

    if (!status || !key || !out || out_size == 0)
        return 0;
    out[0] = '\0';
    snprintf(needle, sizeof(needle), "%s=", key);
    start = status;
    while (strncmp(start, needle, strlen(needle)) != 0) {
        start += strcspn(start, " \t\r\n");
        start += strspn(start, " \t\r\n");
        if (!*start)
            return 0;
    }
    start += strlen(needle);
    len = strcspn(start, "\r\n \t");
    if (len >= out_size)
        return 0;
    memcpy(out, start, len);
    out[len] = '\0';
    return out[0] != '\0';
}

static void format_status_text(const char *status, char *out, size_t out_size)
{
    char state[32];
    char pin[32];

    if (!out || out_size == 0)
        return;
    out[0] = '\0';
    if (!status_value(status, "state", state, sizeof(state))) {
        char reason[64];
        if (status_value(status, "reason", reason, sizeof(reason)) &&
            strcmp(reason, "no-cloud-token") == 0) {
            snprintf(out, out_size, "%s",
                     locale_get("digital_factory.status_cloud_signin_required"));
        } else if (status && strstr(status, "status=error")) {
            snprintf(out, out_size, "%s",
                     locale_get("digital_factory.status_disconnect_failed"));
        } else {
            snprintf(out, out_size, "%s", locale_get("digital_factory.unknown"));
        }
        return;
    }

    if (strcmp(state, "connected") == 0) {
        snprintf(out, out_size, "%s",
                 locale_get("digital_factory.status_connected"));
    } else if (strcmp(state, "disconnected") == 0) {
        snprintf(out, out_size, "%s",
                 locale_get("digital_factory.status_disconnected"));
    } else if (strcmp(state, "reconnecting") == 0 ||
               strcmp(state, "connecting") == 0 ||
               strcmp(state, "disconnecting") == 0) {
        snprintf(out, out_size, "%s",
                 locale_get("digital_factory.status_reconnecting"));
    } else if (strcmp(state, "enter_pin") == 0 &&
               status_value(status, "pin", pin, sizeof(pin))) {
        locale_format_s(out, out_size, "digital_factory.status_pin_fmt", pin);
    } else {
        snprintf(out, out_size, "%s", locale_get("digital_factory.unknown"));
    }
}

static lv_color_t status_text_color(const char *status)
{
    char state[32];

    if (!status_value(status, "state", state, sizeof(state)))
        return lv_color_hex(UI_COLOR_TEXT);
    if (strcmp(state, "connected") == 0)
        return lv_color_hex(UI_COLOR_OK);
    if (strcmp(state, "enter_pin") == 0)
        return lv_color_hex(UI_COLOR_GOLD);
    if (strcmp(state, "reconnecting") == 0 ||
        strcmp(state, "connecting") == 0 ||
        strcmp(state, "disconnecting") == 0)
        return lv_color_hex(UI_COLOR_CYAN);
    return lv_color_hex(UI_COLOR_TEXT_DIM);
}

static void refresh_status(void)
{
    char status[160];
    char display[160];

    read_status(status, sizeof(status));
    if (status_label && (status[0] || (!bridge_is_busy() && !disconnect_armed))) {
        format_status_text(status, display, sizeof(display));
        lv_label_set_text(status_label, display);
        lv_obj_set_style_text_color(status_label, status_text_color(status), 0);
    }
    update_button_states(status);
}

static void connect_cb(lv_event_t *e)
{
    char status[160];
    int refresh_only;

    (void)e;
    if (bridge_is_busy()) {
        lv_label_set_text(status_label,
                          locale_get("digital_factory.request_running"));
        return;
    }

    read_status(status, sizeof(status));
    refresh_only = strstr(status, "state=enter_pin") != NULL ||
                   strstr(status, "state=connected") != NULL;

    system("if grep -q '^state=enter_pin\\|^state=connected' "
           "/tmp/deneb-df-status 2>/dev/null; then "
           "(/usr/bin/deneb-api digital-factory status --timeout 5 "
           ">/tmp/deneb-df-status 2>&1) & "
           "else "
           "if grep -q '^state=disconnected' /tmp/deneb-df-status 2>/dev/null; then "
           "uci -q delete ultimaker.option.cluster_id; "
           "uci -q commit ultimaker; "
           "/etc/init.d/digitalfactory stop >/dev/null 2>&1; "
           "/etc/init.d/digitalfactory disable >/dev/null 2>&1; "
           "fi; "
           "rm -f /tmp/deneb-df-status; "
           "touch /tmp/deneb-df-pair-request; "
           "(mkdir " DF_LOCK_DIR " 2>/dev/null || exit 0; "
           "/etc/init.d/digitalfactory enable >/tmp/deneb-df.log 2>&1; "
           "/etc/init.d/digitalfactory start >>/tmp/deneb-df.log 2>&1; "
           "/usr/bin/deneb-api digital-factory connect --timeout 35 "
           ">/tmp/deneb-df-status 2>&1; "
           "rmdir " DF_LOCK_DIR " 2>/dev/null) & "
           "fi");
    binding_known = false;
    if (refresh_only && status[0]) {
        char display[160];
        format_status_text(status, display, sizeof(display));
        lv_label_set_text(status_label, display);
        lv_obj_set_style_text_color(status_label, status_text_color(status), 0);
    } else {
        lv_label_set_text(status_label, locale_get("digital_factory.requesting_pin"));
        lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_GOLD), 0);
    }
}

static void disconnect_cb(lv_event_t *e)
{
    (void)e;
    if (!disconnect_armed) {
        disconnect_armed = 1;
        lv_label_set_text(status_label,
                          locale_get("digital_factory.tap_disconnect"));
        return;
    }

    if (bridge_is_busy()) {
        lv_label_set_text(status_label,
                          locale_get("digital_factory.request_running"));
        return;
    }

    disconnect_armed = 0;
    update_button_states("state=disconnecting");
    system("printf 'state=disconnecting\n' >/tmp/deneb-df-status; "
           "(mkdir " DF_LOCK_DIR " 2>/dev/null || exit 0; "
           "if /usr/bin/deneb-api digital-factory disconnect --timeout 10 "
           ">/tmp/deneb-df-status 2>&1; then "
           "uci -q delete ultimaker.option.cluster_id; "
           "uci -q commit ultimaker; "
           "/etc/init.d/digitalfactory stop; "
           "/etc/init.d/digitalfactory disable; "
           "printf 'state=disconnected\n' >/tmp/deneb-df-status; "
           "fi; "
           "rmdir " DF_LOCK_DIR " 2>/dev/null) >/tmp/deneb-df.log 2>&1 &");
    lv_label_set_text(status_label,
                      locale_get("digital_factory.disconnect_requested"));
}

static lv_obj_t *df_create(void)
{
    df_screen = ui_create_screen(10, 10, false);
    lv_obj_set_flex_flow(df_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(df_screen, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *status_card = ui_create_card(df_screen, 300, 82, 10);
    lv_obj_set_flex_flow(status_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(status_card, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(status_card, 4, 0);

    info_label = lv_label_create(status_card);
    lv_label_set_text(info_label, locale_get("digital_factory.last_report"));
    lv_obj_set_width(info_label, 272);
    lv_obj_set_style_text_align(info_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(info_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);

    status_label = lv_label_create(status_card);
    lv_label_set_text(status_label, "");
    lv_obj_set_width(status_label, 272);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(status_label, &deneb_font_16, 0);

    connect_button = ui_create_btn(df_screen, 300, 40,
                                   locale_get("digital_factory.pair_show_pin"),
                                   NULL, UI_BTN_PRIMARY, connect_cb, NULL, NULL);

    disconnect_button = ui_create_btn(df_screen, 300, 40,
                                      locale_get("digital_factory.disconnect"),
                                      NULL, UI_BTN_DANGER, disconnect_cb, NULL, NULL);

    return df_screen;
}

static void df_destroy(void)
{
    df_screen = NULL;
    info_label = NULL;
    status_label = NULL;
    connect_button = NULL;
    disconnect_button = NULL;
    disconnect_armed = 0;
    binding_known = false;
}

const screen_ops_t screen_digital_factory = {
    .name = "settings.digital_factory",
    .create = df_create,
    .destroy = df_destroy,
    .show_back = true,
    .refresh = refresh_status,
    .refresh_period_ms = 1000,
};
