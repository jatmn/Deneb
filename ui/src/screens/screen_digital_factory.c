/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Digital Factory status controls.
 */

#include "digital_factory_service.h"
#include "file_write.h"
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
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static lv_obj_t *df_screen = NULL;
static lv_obj_t *info_label = NULL;
static lv_obj_t *status_label = NULL;
static lv_obj_t *connect_button = NULL;
static lv_obj_t *connect_label;
static lv_obj_t *disconnect_button = NULL;
static lv_obj_t *confirm_button, *cancel_button;
static bool confirming;
static char disconnect_report[160];
static bool binding_known;
static bool cloud_bound;
static uint32_t binding_checked_at;

#ifndef DF_LOCK_DIR
#define DF_LOCK_DIR "/tmp/deneb-df-lock"
#endif
#ifndef DF_STATUS_FILE
#define DF_STATUS_FILE "/tmp/deneb-df-status"
#endif
#define DF_CONNECT_FAILED DF_LOCK_DIR ".unconfirmed"
#define DF_BINDING_REFRESH_MS 5000

extern char **environ;

#ifdef BACKEND_COMM_STUB
static const char *catalog_report;
/* A sample whose connector has exited, leaving a saved pairing. */
static bool catalog_exited;
#else
#define catalog_report NULL
#define catalog_exited false
#endif

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
/* A cached report or a bridge reply alone cannot establish a live link.
 * Only the connected daemon keeps the report locked. Never show a PIN here. */
bool digital_factory_link_live(void)
{
    int fd = open(DF_STATUS_FILE, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    static const char connected[] = "state=connected\n";
    char line[sizeof(connected)];
    struct stat st;
    bool live = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
                st.st_nlink == 1 && !(st.st_mode & 022) &&
                read(fd, line, sizeof(line)) == sizeof(connected) - 1 &&
                !memcmp(line, connected, sizeof(connected) - 1) &&
                flock(fd, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK;
    close(fd);
    return live;
}
#endif

/* A connected report can outlive the connector. Keep showing it, but let
 * only the live link that Home shows block Connect. Catalog samples have
 * no connector and say whether it has exited. */
static bool link_connected(const char *state)
{
    if (strcmp(state, "connected"))
        return false;
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
    return catalog_report ? !catalog_exited : digital_factory_link_live();
#else
    return true;
#endif
}

static void read_status(char *dst, size_t dst_size)
{
#ifdef BACKEND_COMM_STUB
    if (catalog_report) {
        snprintf(dst, dst_size, "%s", catalog_report);
        return;
    }
#endif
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

static bool request_failed(const char *status)
{
    char result[16];
    return status_value(status, "status", result, sizeof(result)) &&
           (!strcmp(result, "error") || !strcmp(result, "timeout"));
}

/* Retain the connector's actual state for controls. Return whether the
 * last Connect request should be shown as unconfirmed. */
static bool update_button_states(const char *status)
{
    char state[32] = "", pin[32];
    status_value(status, "state", state, sizeof(state));
    bool connected = link_connected(state);
    bool disconnecting = strcmp(state, "disconnecting") == 0;
    bool pairing = strcmp(state, "enter_pin") == 0;
    bool have_pin = pairing && status_value(status, "pin", pin, sizeof(pin));
    bool active = connected || strcmp(state, "reconnecting") == 0 ||
                  strcmp(state, "connecting") == 0 || pairing;

    /* The bridge can truncate the status before it updates the binding. */
    bool busy = disconnecting || (!catalog_report && bridge_is_busy());
    /* A command can time out while the connector is still dialing. Its
     * later report supersedes the failure, including after re-entry and
     * after the connector exits. */
    bool unconfirmed = !busy && !catalog_report && access(DF_CONNECT_FAILED, F_OK) == 0;
    if (unconfirmed && (!strcmp(state, "connected") || have_pin)) {
        rmdir(DF_CONNECT_FAILED);
        unconfirmed = false;
    }
    if (active || busy)
        binding_known = false;
    bool can_disconnect = !busy && (active || (catalog_report ? catalog_exited : has_cloud_binding()));

    lv_obj_set_state(connect_button, LV_STATE_DISABLED, connected || busy);
    lv_obj_set_state(disconnect_button, LV_STATE_DISABLED, !can_disconnect);
    if (!confirming) {
        lv_label_set_text(info_label, locale_get(have_pin ? "digital_factory.enter_pin" :
                                                           "digital_factory.last_report"));
        bool retry = unconfirmed || pairing || request_failed(status) ||
                     (!connected && can_disconnect);
        lv_label_set_text(connect_label, locale_get(retry ? "digital_factory.retry" :
                                                            "digital_factory.pair_show_pin"));
    }
    return unconfirmed;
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
        } else if (request_failed(status)) {
            snprintf(out, out_size, "%s",
                     locale_get("digital_factory.unconfirmed"));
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
    } else if (strcmp(state, "disconnecting") == 0) {
        snprintf(out, out_size, "%s",
                 locale_get("digital_factory.disconnect_requested"));
    } else if (strcmp(state, "reconnecting") == 0 ||
               strcmp(state, "connecting") == 0) {
        snprintf(out, out_size, "%s",
                 locale_get("digital_factory.status_reconnecting"));
    } else if (strcmp(state, "enter_pin") == 0) {
        if (status_value(status, "pin", pin, sizeof(pin)))
            locale_format_s(out, out_size, "digital_factory.status_pin_fmt", pin);
        else
            snprintf(out, out_size, "%s", locale_get("digital_factory.unconfirmed"));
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
    bool unconfirmed = update_button_states(status);
    if (confirming && !lv_obj_has_state(confirm_button, LV_STATE_DISABLED)) {
        if (!lv_obj_has_state(disconnect_button, LV_STATE_DISABLED) &&
            strcmp(status, disconnect_report) == 0)
            return;
        /* Keep Cancel under the operator's finger. A later matching report
         * cannot revive the old confirmation. */
        lv_obj_add_state(confirm_button, LV_STATE_DISABLED);
        lv_label_set_text(info_label, locale_get("digital_factory.last_report"));
    }
    if (unconfirmed) {
        lv_label_set_text(status_label, locale_get("digital_factory.unconfirmed"));
        lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_TEXT), 0);
    } else if (status[0] || confirming || !bridge_is_busy()) {
        format_status_text(status, display, sizeof(display));
        lv_label_set_text(status_label, display);
        lv_obj_set_style_text_color(status_label, status_text_color(status), 0);
    } else if (!*lv_label_get_text(status_label)) {
        /* Opening Settings again while a previous request is in flight. */
        lv_label_set_text(status_label, locale_get("digital_factory.request_running"));
    }
}

static void connect_cb(lv_event_t *e)
{
    (void)e;
    if (confirming)
        return;

    if (mkdir(DF_LOCK_DIR, 0700) != 0) {
        if (errno != EEXIST)
            lv_label_set_text(status_label, locale_get("digital_factory.unconfirmed"));
        return;
    }
    /* Pairing may have completed between the last refresh and this tap. */
    char status[160], state[32];
    read_status(status, sizeof(status));
    status_value(status, "state", state, sizeof(state));
    if (link_connected(state) || !strcmp(state, "disconnecting")) {
        rmdir(DF_LOCK_DIR);
        refresh_status();
        return;
    }

    /* A dropped connection can still have a valid binding. Only Disconnect
     * may clear it. Let the connector publish the new report, even when
     * the command times out. Never overwrite a newer report with an error. */
    update_button_states("");
    lv_label_set_text(status_label, locale_get("digital_factory.requesting_pin"));
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_GOLD), 0);
    rmdir(DF_CONNECT_FAILED);
    if ((unlink(DF_STATUS_FILE) != 0 && errno != ENOENT) ||
        system("exec >/dev/null 2>&1 || exit 1; "
               "(trap 'rmdir " DF_LOCK_DIR "' 0; "
               "if ! /usr/bin/deneb-api digital-factory connect --timeout 35; then "
               "mkdir " DF_CONNECT_FAILED "; fi) &") != 0) {
        mkdir(DF_CONNECT_FAILED, 0700);
        rmdir(DF_LOCK_DIR);
        refresh_status();
    }
}

static void show_confirmation(bool show)
{
    confirming = show;
    lv_obj_set_hidden(connect_button, show);
    lv_obj_set_hidden(disconnect_button, show);
    lv_obj_set_hidden(confirm_button, !show);
    lv_obj_set_hidden(cancel_button, !show);
    lv_label_set_text(info_label, locale_get(show ? "confirm.title" :
                                                   "digital_factory.last_report"));
}

static void disconnect_cb(lv_event_t *e)
{
    (void)e;
    if (confirming)
        return;
    read_status(disconnect_report, sizeof(disconnect_report));
    update_button_states(disconnect_report);
    if (lv_obj_has_state(disconnect_button, LV_STATE_DISABLED))
        return;
    show_confirmation(true);
    lv_obj_remove_state(confirm_button, LV_STATE_DISABLED);
    lv_label_set_text(status_label, locale_get("digital_factory.confirm_disconnect"));
    lv_obj_set_style_text_color(status_label, lv_color_hex(UI_COLOR_GOLD), 0);
}

static void cancel_cb(lv_event_t *e)
{
    (void)e;
    show_confirmation(false);
    /* An empty report under the bridge lock preserves the prior message. */
    if (bridge_is_busy())
        lv_label_set_text(status_label, locale_get("digital_factory.request_running"));
    refresh_status();
}

/* A refresh may be due before the background shell gets its first turn.
 * Own the lock and publish the pending report before launching it. */
static bool start_disconnect(void)
{
    if (mkdir(DF_LOCK_DIR, 0700) != 0)
        return false;

    FILE *marker = deneb_fopen_write(DF_STATUS_FILE, 0644);
    if (marker) {
        int written = fputs("state=disconnecting\n", marker);
        int closed = fclose(marker);
        if (written >= 0 && closed == 0 &&
            system("exec >/tmp/deneb-df.log 2>&1 || exit 1; "
                   "(trap 'rmdir " DF_LOCK_DIR "' 0; "
                   "if /usr/bin/deneb-api digital-factory disconnect --timeout 10 "
                   ">" DF_STATUS_FILE " 2>&1; then "
                   "uci -q delete ultimaker.option.cluster_id; "
                   "uci -q commit ultimaker; "
                   DENEB_DF_INIT " stop; "
                   DENEB_DF_INIT " disable; "
                   "printf 'state=disconnected\n' >" DF_STATUS_FILE "; "
                   "fi) &") == 0)
            return true;
        unlink(DF_STATUS_FILE);
    }
    /* The worker takes responsibility for cleanup only after launch. */
    rmdir(DF_LOCK_DIR);
    return false;
}

static void confirm_cb(lv_event_t *e)
{
    (void)e;
    if (!confirming)
        return;
    /* Recheck the report, bridge lock and any cached offline binding. */
    binding_known = false;
    refresh_status();
    if (lv_obj_has_state(confirm_button, LV_STATE_DISABLED))
        return;
    show_confirmation(false);
    if (!start_disconnect()) {
        refresh_status();
        lv_label_set_text(status_label, locale_get(bridge_is_busy() ?
                          "digital_factory.request_running" : "digital_factory.status_disconnect_failed"));
        return;
    }
    rmdir(DF_CONNECT_FAILED);
    update_button_states("state=disconnecting");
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
                                   NULL, UI_BTN_PRIMARY, connect_cb, NULL, &connect_label);

    disconnect_button = ui_create_btn(df_screen, 300, 40,
                                      locale_get("digital_factory.disconnect"),
                                      NULL, UI_BTN_DANGER, disconnect_cb, NULL, NULL);

    /* A second tap in the same place cancels, never confirms. */
    confirm_button = ui_create_btn(df_screen, 300, 40,
                                   locale_get("digital_factory.disconnect"),
                                   NULL, UI_BTN_DANGER, confirm_cb, NULL, NULL);
    cancel_button = ui_create_btn(df_screen, 300, 40, locale_get("print.cancel"),
                                  NULL, UI_BTN_DEFAULT, cancel_cb, NULL, NULL);
    show_confirmation(false);
    return df_screen;
}

static void df_destroy(void)
{
    df_screen = NULL;
    info_label = NULL;
    status_label = NULL;
    connect_button = NULL;
    connect_label = NULL;
    disconnect_button = NULL;
    confirm_button = cancel_button = NULL;
    confirming = false;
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

#ifdef BACKEND_COMM_STUB
/* Resolve controls from sample reports without consulting a live bridge,
 * its timeout marker or a saved binding. The exited-connector sample
 * assumes a saved binding. No refresh timer is installed. */
static lv_obj_t *df_example(const char *report, bool confirm)
{
    lv_obj_t *page = df_create();
    catalog_report = report;
    refresh_status();
    if (confirm)
        disconnect_cb(NULL);
    catalog_report = NULL;
    return page;
}

static lv_obj_t *df_disconnected(void) { return df_example("state=disconnected", false); }
const screen_ops_t screen_digital_factory_example = {
    .name = "settings.digital_factory", .create = df_disconnected, .destroy = df_destroy, .show_back = true
};

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
static lv_obj_t *df_pin(void) { return df_example("state=enter_pin pin=0000", false); }
static lv_obj_t *df_timeout(void) { return df_example("status=timeout", false); }
static lv_obj_t *df_retry(void) { return df_example("state=reconnecting", false); }
static lv_obj_t *df_disconnect(void) { return df_example("state=connected", true); }
static lv_obj_t *df_exited(void)
{
    catalog_exited = true;
    lv_obj_t *page = df_example("state=connected", false);
    catalog_exited = false;
    return page;
}
const screen_ops_t screen_df_pin_example = {
    .name = "settings.digital_factory", .create = df_pin, .destroy = df_destroy, .show_back = true
};
const screen_ops_t screen_df_timeout_example = {
    .name = "settings.digital_factory", .create = df_timeout, .destroy = df_destroy, .show_back = true
};
const screen_ops_t screen_df_retry_example = {
    .name = "settings.digital_factory", .create = df_retry, .destroy = df_destroy, .show_back = true
};
const screen_ops_t screen_df_disconnect_example = {
    .name = "settings.digital_factory", .create = df_disconnect, .destroy = df_destroy, .show_back = true
};
const screen_ops_t screen_df_exited_example = {
    .name = "settings.digital_factory", .create = df_exited, .destroy = df_destroy, .show_back = true
};
#endif
#endif
