/* SPDX-License-Identifier: MPL-2.0 */
#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "admin_settings.h"
#include "sd_card.h"
#include "storage_prompt.h"

#include <pthread.h>
#include <stdint.h>

enum action { QUERY, SSH_ON, SSH_OFF, WEB_ON, WEB_OFF };
struct state {
    int ssh, pages;
    bool failed, no_clock;
    deneb_sd_state_t card;
    unsigned partition;
#ifndef DENEB_RAM_PREVIEW
    deneb_sd_layout_t plan;
#endif
};

static lv_obj_t *ssh, *web, *ssh_text, *web_text, *warning, *storage;
#ifndef DENEB_RAM_PREVIEW
static lv_obj_t *preview, *pair;
#endif
static int ssh_active, pages_active;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static struct state result;
static bool running, ready;

/* Never hold LVGL up for procd or storage checks. The worker owns no screen
 * objects and can finish safely while another screen is visible. */
static void *work(void *arg)
{
    struct state state = {0};
    switch ((enum action)(intptr_t)arg) {
    case QUERY: break;
#ifdef DENEB_RAM_PREVIEW
    case SSH_ON: case SSH_OFF: state.failed = true; break;
#else
    case SSH_ON: state.failed = !deneb_ssh_set(true); break;
    case SSH_OFF: state.failed = !deneb_ssh_set(false); break;
#endif
    case WEB_ON:
#ifdef DENEB_RAM_PREVIEW
        /* This start makes the certificate, and no certificate is made
         * before the clock is set. Name that cause: it has a remedy. Read
         * the clock first. Network time that arrives during a refused
         * start must not hide why it was refused. */
        state.no_clock = !deneb_clock_is_set();
#endif
        state.failed = !deneb_web_pages_set(true);
        state.no_clock &= state.failed;
        break;
    case WEB_OFF: state.failed = !deneb_web_pages_set(false); break;
    }
    state.ssh = deneb_ssh_running();
    state.pages = deneb_web_pages_enabled();
    deneb_sd_info_t info = {0};
    state.card = deneb_sd_inspect(&info, false);
    state.partition = info.data_partition;
#ifndef DENEB_RAM_PREVIEW
    if (!deneb_sd_format_plan(&state.plan))
        state.plan = (deneb_sd_layout_t){0};
#endif
    pthread_mutex_lock(&mutex);
    result = state;
    running = false;
    ready = true;
    pthread_mutex_unlock(&mutex);
    return NULL;
}

/* An empty line would only cost height. */
static void warn(const char *text)
{
    lv_label_set_text(warning, text);
    lv_obj_set_hidden(warning, !*text);
}

static void start(enum action action)
{
    bool had_ssh = !lv_obj_has_state(ssh, LV_STATE_DISABLED);
    bool had_web = !lv_obj_has_state(web, LV_STATE_DISABLED);
    lv_obj_add_state(ssh, LV_STATE_DISABLED);
    lv_obj_add_state(web, LV_STATE_DISABLED);
#ifndef DENEB_RAM_PREVIEW
    lv_obj_add_state(pair, LV_STATE_DISABLED);
#endif
    pthread_mutex_lock(&mutex);
    if (!running) {
        ready = false;
        pthread_t worker;
        running = !pthread_create(&worker, NULL, work, (void *)(intptr_t)action);
        if (running) {
            pthread_detach(worker);
            lv_label_set_text_static(storage, "microSD ...");
        } else {
            if (had_ssh && ssh_active >= 0) lv_obj_remove_state(ssh, LV_STATE_DISABLED);
            if (had_web && pages_active >= 0) lv_obj_remove_state(web, LV_STATE_DISABLED);
#ifndef DENEB_RAM_PREVIEW
            lv_obj_set_state(pair, LV_STATE_DISABLED, pages_active <= 0);
#endif
            warn(locale_get("settings.save_failed"));
        }
    }
    pthread_mutex_unlock(&mutex);
}

static void toggle(lv_event_t *event)
{
    if (lv_event_get_target(event) == ssh)
        start(ssh_active ? SSH_OFF : SSH_ON);
    else
        start(pages_active ? WEB_OFF : WEB_ON);
}

static void refresh(void)
{
    pthread_mutex_lock(&mutex);
    bool updated = ready;
    struct state state = result;
    ready = false;
    pthread_mutex_unlock(&mutex);
    if (!updated) return;
    ssh_active = state.ssh;
    pages_active = state.pages;
    lv_label_set_text_fmt(ssh_text, "SSH    %s", ssh_active < 0 ? "?" :
                          locale_get(ssh_active ? "admin.on" : "admin.off"));
    lv_label_set_text_fmt(web_text, "%s    %s", locale_get("admin.web_ui"), pages_active < 0 ? "?" :
                          locale_get(pages_active ? "admin.on" : "admin.off"));
#ifdef DENEB_RAM_PREVIEW
    lv_label_set_text(ssh_text, locale_get(ssh_active == 0 ? "preview.ssh_off" : "preview.ssh_check"));
#else
    if (ssh_active >= 0) lv_obj_remove_state(ssh, LV_STATE_DISABLED);
#endif
    if (pages_active >= 0) lv_obj_remove_state(web, LV_STATE_DISABLED);
#ifndef DENEB_RAM_PREVIEW
    /* The code is entered on the Web pages. */
    lv_obj_set_state(pair, LV_STATE_DISABLED, pages_active <= 0);
#endif
    warn(state.no_clock ? locale_get("admin.clock_unset") :
         state.failed || ssh_active < 0 || pages_active < 0 ? locale_get("admin.unknown") : "");
    if (state.card == DENEB_SD_READY && state.partition)
        lv_label_set_text_fmt(storage, "%s %u", locale_get("admin.card_ready"), state.partition);
    else if (state.card == DENEB_SD_CHANGED)
        lv_label_set_text(storage, storage_prompt(state.card));
    else
        lv_label_set_text(storage, locale_get(state.card == DENEB_SD_MISSING ?
                                              "admin.card_missing" : "admin.card_idle"));
#ifndef DENEB_RAM_PREVIEW
    if (state.plan.data_sectors) {
        lv_label_set_text_fmt(preview, "%s    %u MiB  /  %u MiB",
            locale_get("admin.preview"), (unsigned)(state.plan.data_sectors / 2048),
            (unsigned)(state.plan.log_sectors / 2048));
    } else {
        lv_label_set_text(preview, locale_get("admin.no_preview"));
    }
#endif
}

static void reload(lv_event_t *event)
{
    (void)event;
    start(QUERY);
}

#ifndef DENEB_RAM_PREVIEW
extern const screen_ops_t screen_sd_format, screen_web_pair;

static void open_format(lv_event_t *event)
{
    (void)event;
    screen_mgr_push(&screen_sd_format);
}

static void open_pair(lv_event_t *event)
{
    (void)event;
    screen_mgr_push(&screen_web_pair);
}
#endif

static lv_obj_t *note(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_width(label, 296);
    lv_obj_set_style_text_font(label, &deneb_font_12, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t *layout(void)
{
    lv_obj_t *page = ui_create_screen(8, 5, true);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
#ifdef DENEB_RAM_PREVIEW
    note(page, locale_get("preview.admin_ssh"), UI_COLOR_WARN);
#else
    note(page, locale_get("admin.ssh"), UI_COLOR_WARN);
#endif
    ssh = ui_create_btn(page, 296, 34, "SSH ...", &deneb_font_12, UI_BTN_DEFAULT, toggle, NULL, &ssh_text);
#ifdef DENEB_RAM_PREVIEW
    note(page, locale_get("preview.admin_web"), UI_COLOR_TEXT);
#else
    note(page, locale_get("admin.web"), UI_COLOR_TEXT);
#endif
    web = ui_create_btn(page, 296, 34, "", &deneb_font_12, UI_BTN_DEFAULT, toggle, NULL, &web_text);
    lv_label_set_text_fmt(web_text, "%s ...", locale_get("admin.web_ui"));
#ifndef DENEB_RAM_PREVIEW
    pair = ui_create_btn(page, 296, 34, locale_get("admin.pair"), &deneb_font_12, UI_BTN_DEFAULT,
                         open_pair, NULL, NULL);
    lv_obj_add_state(pair, LV_STATE_DISABLED);
#endif
    warning = note(page, "", UI_COLOR_DANGER);
    lv_obj_set_hidden(warning, true);
    storage = note(page, "", UI_COLOR_TEXT);
    ui_create_btn(page, 296, 34, locale_get("admin.refresh"), &deneb_font_12, UI_BTN_DEFAULT, reload, NULL, NULL);
#ifndef DENEB_RAM_PREVIEW
    note(page, locale_get("admin.format_note"), UI_COLOR_DANGER);
    preview = note(page, "", UI_COLOR_TEXT);
    ui_create_btn(page, 296, 34, locale_get("admin.format"), &deneb_font_12, UI_BTN_DANGER,
                  open_format, NULL, NULL);
#endif
    ssh_active = pages_active = -1;
    return page;
}

static lv_obj_t *create(void)
{
    lv_obj_t *page = layout();
    start(QUERY);
    return page;
}

#if defined(BACKEND_COMM_STUB) && !defined(DENEB_STATUS_ONLY)
static lv_obj_t *admin_example(void)
{
    lv_obj_t *page = layout();
    result = (struct state){.pages = 1, .card = DENEB_SD_READY, .partition = 1};
    ready = true;
    refresh();
    return page;
}

const screen_ops_t screen_admin_example = {
    .name = "settings.admin", .create = admin_example, .show_back = true
};
#endif

const screen_ops_t screen_admin = {
    .name = "settings.admin",
    .create = create,
    .refresh = refresh,
    .refresh_period_ms = 100,
    .show_back = true,
};
