/* SPDX-License-Identifier: MPL-2.0 */
/* The touchscreen reformat option (Phase 6 Part B). sd_card.c owns the
 * operation; this screen only asks, confirms and reports. Nothing is
 * erased before Confirm. */
#include "screen_mgr.h"
#include "backend_comm.h"
#include "locale.h"
#include "sd_card_prompt.h"
#include "storage_prompt.h"
#include "ui_theme.h"

#include <pthread.h>
#include <stdint.h>
#include <unistd.h>

#define FORMAT_CONFIRM_MS 30000

enum job { NO_JOB, OFFER, FORMAT };

/* The worker owns no screen objects. It may outlive the screen, so the
 * result stays here until the next visit collects it. */
struct work {
    enum job job;
    bool done;
    uint64_t token;
    int lock;
    deneb_sd_layout_t layout;
    deneb_sd_state_t state;
};
#define WORK_IDLE ((struct work){.lock = -1})
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static struct work work = {.lock = -1};

static struct {
    const screen_ops_t *origin;
    uint64_t replacement;
    uint64_t token;
    uint32_t opened;
    bool formatting, awaiting_offer;
    lv_obj_t *warning, *status, *plan, *confirm, *cancel;
} dialog;

/* A print, a pending Stop or a lost controller link refuses at once.
 * Uploads and job admission are excluded by the maintenance lock. */
static bool format_allowed(void)
{
    return backend_manual_action_allowed() && !backend_has_active_print_context() &&
           !backend_is_stop_print_inflight();
}

static void *run(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&mutex);
    enum job job = work.job;
    uint64_t token = work.token;
    int lock = work.lock;
    pthread_mutex_unlock(&mutex);

    deneb_sd_layout_t layout = {0};
    deneb_sd_state_t state = DENEB_SD_UNKNOWN;
    if (job == OFFER) {
        token = deneb_sd_format_offer(&layout);
    } else {
        /* The lock was taken on Confirm and is released only here, after
         * the card is accepted again or the attempt has failed. */
        state = deneb_sd_format(token, lock);
        close(lock);
        lock = -1;
        token = 0;
    }

    pthread_mutex_lock(&mutex);
    work.token = token;
    work.lock = lock;
    work.layout = layout;
    work.state = state;
    work.done = true;
    pthread_mutex_unlock(&mutex);
    return NULL;
}

static bool start(enum job job, uint64_t token, int lock)
{
    pthread_mutex_lock(&mutex);
    bool started = false;
    if (work.job == NO_JOB) {
        work = (struct work){.job = job, .token = token, .lock = lock};
        pthread_t worker;
        started = !pthread_create(&worker, NULL, run, NULL);
        if (started)
            pthread_detach(worker);
        else
            work = WORK_IDLE;
    }
    pthread_mutex_unlock(&mutex);
    return started;
}

static void refuse(const char *reason)
{
    dialog.token = 0;
    lv_obj_add_state(dialog.confirm, LV_STATE_DISABLED);
    lv_label_set_text(dialog.status, locale_get(reason));
}

static void display_plan(const deneb_sd_layout_t *layout)
{
    lv_label_set_text_fmt(dialog.plan, "%s    %u MiB  /  %u MiB", locale_get("admin.preview"),
                          (unsigned)(layout->data_sectors / 2048),
                          (unsigned)(layout->log_sectors / 2048));
    lv_label_set_text(dialog.status, locale_get("format.after"));
    lv_obj_remove_state(dialog.confirm, LV_STATE_DISABLED);
}

static void show_offer(uint64_t token, const deneb_sd_layout_t *layout)
{
    if (!token || !format_allowed() ||
        (dialog.origin && !deneb_sd_replacement_matches(dialog.replacement, token))) {
        refuse("format.unavailable");
        return;
    }
    dialog.token = token;
    dialog.opened = lv_tick_get();
    display_plan(layout);
}

static void show_result(deneb_sd_state_t state)
{
    dialog.formatting = false;
    lv_obj_set_hidden(dialog.confirm, true);
    lv_obj_remove_state(dialog.cancel, LV_STATE_DISABLED);
    lv_label_set_text(dialog.status, locale_get(state == DENEB_SD_READY ? "format.done"
                                                                           : "format.failed"));
}

static void refresh(void)
{
    pthread_mutex_lock(&mutex);
    bool done = work.done;
    enum job job = work.job;
    uint64_t token = work.token;
    deneb_sd_layout_t layout = work.layout;
    deneb_sd_state_t state = work.state;
    if (done)
        work = WORK_IDLE;
    pthread_mutex_unlock(&mutex);

    if (done && job == OFFER && dialog.awaiting_offer) {
        dialog.awaiting_offer = false;
        show_offer(token, &layout);
    } else if (done && job == FORMAT)
        show_result(state);
    if (dialog.token && lv_tick_elaps(dialog.opened) >= FORMAT_CONFIRM_MS)
        refuse("format.expired");
    if (dialog.token && !format_allowed())
        refuse("format.unavailable");
}

static void cancel_format(lv_event_t *event)
{
    (void)event;
    if (dialog.formatting)
        return;
    /* Recreate the prompt so neither choice can survive a card change. */
    if (dialog.origin)
        screen_mgr_replace(dialog.origin);
    else
        screen_mgr_pop();
}

static void confirm_format(lv_event_t *event)
{
    (void)event;
    /* Only a previously displayed offer can authorize this click. */
    if (!dialog.token)
        return;
    refresh();
    uint64_t token = dialog.token;
    if (!token || dialog.formatting)
        return;
    dialog.token = 0;
    /* Take the lock before the last idle check: from here no print,
     * upload or other card work can start until the worker releases it. */
    int lock = deneb_sd_format_lock();
    if (lock < 0 || !format_allowed()) {
        if (lock >= 0)
            close(lock);
        refuse("format.unavailable");
        return;
    }
    if (!start(FORMAT, token, lock)) {
        close(lock);
        refuse("format.unavailable");
        return;
    }
    dialog.formatting = true;
    lv_obj_add_state(dialog.confirm, LV_STATE_DISABLED);
    lv_obj_add_state(dialog.cancel, LV_STATE_DISABLED);
    lv_label_set_text(dialog.status, locale_get("format.running"));
}

static lv_obj_t *format_layout(void)
{
    lv_obj_t *root = ui_create_screen(10, 0, false);
    dialog.warning = lv_label_create(root);
    lv_obj_set_width(dialog.warning, 292);
    lv_label_set_text(dialog.warning, locale_get("format.scope"));
    lv_obj_set_style_text_font(dialog.warning, &deneb_font_14, 0);
    lv_obj_set_style_text_color(dialog.warning, lv_color_hex(UI_COLOR_DANGER), 0);
    lv_obj_align(dialog.warning, LV_ALIGN_TOP_MID, 0, 0);
    dialog.plan = lv_label_create(root);
    lv_obj_set_width(dialog.plan, 292);
    lv_label_set_text(dialog.plan, "");
    lv_obj_set_style_text_font(dialog.plan, &deneb_font_12, 0);
    lv_obj_set_style_text_color(dialog.plan, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_align(dialog.plan, LV_ALIGN_BOTTOM_MID, 0, -92);
    dialog.status = lv_label_create(root);
    lv_obj_set_width(dialog.status, 292);
    lv_obj_set_style_text_font(dialog.status, &deneb_font_12, 0);
    lv_obj_set_style_text_color(dialog.status, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_align(dialog.status, LV_ALIGN_BOTTOM_MID, 0, -48);
    dialog.cancel = ui_create_btn(root, 142, 40, locale_get("print.cancel"),
                                  &deneb_font_14, UI_BTN_DEFAULT, cancel_format, NULL, NULL);
    lv_obj_align(dialog.cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    dialog.confirm = ui_create_btn(root, 142, 40, locale_get("format.confirm"),
                                   &deneb_font_14, UI_BTN_DANGER, confirm_format, NULL, NULL);
    lv_obj_align(dialog.confirm, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

    dialog.token = 0;
    dialog.formatting = false;
    lv_obj_add_state(dialog.confirm, LV_STATE_DISABLED);
    return root;
}

static lv_obj_t *format_create(void)
{
    lv_obj_t *root = format_layout();
    /* A cancelled visit may still own the worker. Drain its offer without
     * enabling this dialog. A running format still owns the screen. */
    dialog.awaiting_offer = false;
    pthread_mutex_lock(&mutex);
    if (work.job == OFFER && work.done)
        work = WORK_IDLE;
    enum job pending = work.job;
    pthread_mutex_unlock(&mutex);
    if (pending == FORMAT) {
        dialog.formatting = true;
        lv_obj_add_state(dialog.cancel, LV_STATE_DISABLED);
        lv_label_set_text(dialog.status, locale_get("format.running"));
    } else if (!deneb_sd_format_supported()) {
        refuse("format.disabled");
    } else if (pending != NO_JOB || !format_allowed() || !start(OFFER, 0, -1)) {
        refuse("format.unavailable");
    } else {
        dialog.awaiting_offer = true;
        lv_label_set_text(dialog.status, locale_get("format.checking"));
    }
    return root;
}

static void close_prompt(void)
{
    dialog.awaiting_offer = false;
    dialog.token = 0;
}

static lv_obj_t *admin_create(void)
{
    dialog.origin = NULL;
    dialog.replacement = 0;
    return format_create();
}

const screen_ops_t screen_sd_format = {
    .name = "admin.format", .create = admin_create,
    .destroy = close_prompt, .refresh = refresh, .refresh_period_ms = 250,
};

#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_BOOT)
/* Display a sample 8 GiB split without requesting a format token. */
static lv_obj_t *format_example(void)
{
    lv_obj_t *root = format_layout();
    deneb_sd_info_t card = {.sectors = 8192 * 2048};
    deneb_sd_layout_t layout;
    if (deneb_sd_preview(DENEB_SD_EMPTY, &card, &layout))
        display_plan(&layout);
    else
        refuse("format.unavailable");
    return root;
}

const screen_ops_t screen_format_card_example = {
    .name = "admin.format", .create = format_example, .destroy = close_prompt
};
#endif

void sd_format_replacement(uint64_t replacement, const screen_ops_t *origin)
{
    static const screen_ops_t replacement_screen = {
        .name = "admin.format", .create = format_create,
        .destroy = close_prompt, .refresh = refresh, .refresh_period_ms = 250,
    };
    if (!origin || !replacement || !deneb_sd_format_supported())
        return;
    dialog.origin = origin;
    dialog.replacement = replacement;
    screen_mgr_replace(&replacement_screen);
}
