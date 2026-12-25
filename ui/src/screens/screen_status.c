/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Status screen - live printer state from native deneb-printsvc. LVGL v9.
 */

#include "screen_mgr.h"
#ifdef DENEB_STATUS_ONLY
#include "screen_ram_checks.h"
#endif
#include "locale.h"
#include "command_format.h"
#include "backend_comm.h"
#include "print_controls.h"
#include "print_job_file.h"
#include "print_state_rules.h"
#include "screen_notice.h"
#ifdef DENEB_IMAGE_ADMIN
#include "remote_activity.h"
static lv_obj_t *remote_badge;
#ifndef DENEB_STATUS_ONLY
extern void open_lan_history(lv_event_t *e);
extern bool network_editor_open(void);
#ifdef BACKEND_COMM_STUB
void status_show_lan_badge_example(void)
{
    lv_obj_set_hidden(remote_badge, false);
}
#endif
#endif
#endif
#include "ui_theme.h"
#include "lvgl.h"
#include "misc/cache/instance/lv_image_cache.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

LV_IMAGE_DECLARE(deneb_logo_116);
LV_IMAGE_DECLARE(ic_nozzle_16);
LV_IMAGE_DECLARE(ic_bed_16);

#define STATUS_THUMB_SIZE 116
#define STATUS_THUMB_STRIDE (STATUS_THUMB_SIZE * 2)
#define STATUS_THUMB_BYTES (STATUS_THUMB_STRIDE * STATUS_THUMB_SIZE)

static lv_obj_t *status_screen = NULL;
static lv_obj_t *state_badge = NULL;
static lv_obj_t *state_label = NULL;
static lv_obj_t *nozzle_temp_label = NULL;
static lv_obj_t *bed_temp_label = NULL;
static lv_obj_t *time_left_label = NULL;
static lv_obj_t *time_total_label = NULL;
static lv_obj_t *material_label = NULL;
static char material_text[sizeof(((printer_state_t *)0)->job_material)];
static lv_obj_t *progress_bar = NULL;
static lv_obj_t *progress_label = NULL;
static lv_obj_t *file_label = NULL;
static char file_label_text[128];
static bool file_label_text_valid;
static lv_obj_t *thumb = NULL;
static lv_obj_t *pause_resume_btn = NULL;
static lv_obj_t *pause_resume_label = NULL;
static lv_obj_t *material_btn = NULL;
static lv_obj_t *stop_btn = NULL;
static int last_badge_state = -1;
static int thumb_is_job = 0;
static ino_t thumb_inode = 0;
static time_t thumb_mtime = 0;
static off_t thumb_size = 0;
static uint8_t *active_thumb_map = NULL;
static lv_image_dsc_t active_thumb_dsc = {
  .header = {
    .magic = LV_IMAGE_HEADER_MAGIC,
    .cf = LV_COLOR_FORMAT_RGB565,
    .flags = 0,
    .w = STATUS_THUMB_SIZE,
    .h = STATUS_THUMB_SIZE,
    .stride = STATUS_THUMB_STRIDE,
    .reserved_2 = 0,
  },
  .data_size = STATUS_THUMB_BYTES,
  .data = NULL,
  .reserved = NULL,
};

static void set_label_text(lv_obj_t *label, const char *text)
{
    const char *current = lv_label_get_text(label);
    if (!current || strcmp(current, text) != 0)
        lv_label_set_text(label, text);
}

static void set_file_label_text(const char *text)
{
    /* LVGL's dots mode can replace part of the stored label text. */
    if (file_label_text_valid && strcmp(file_label_text, text) == 0)
        return;

    lv_label_set_text(file_label, text);
    size_t len = strlen(text);
    file_label_text_valid = len < sizeof(file_label_text) &&
                            lv_label_get_text(file_label) != NULL;
    if (file_label_text_valid)
        memcpy(file_label_text, text, len + 1);
}

static void set_progress(int pct)
{
    if (lv_bar_get_value(progress_bar) != pct)
        lv_bar_set_value(progress_bar, pct, LV_ANIM_OFF);

    char text[16];
    snprintf(text, sizeof(text), "%d%%", pct);
    set_label_text(progress_label, text);
}

static void set_btn_enabled(lv_obj_t *btn, int enabled)
{
    if (!btn || lv_obj_has_state(btn, LV_STATE_DISABLED) == !enabled)
        return;

    if (enabled)
        lv_obj_remove_state(btn, LV_STATE_DISABLED);
    else
        lv_obj_add_state(btn, LV_STATE_DISABLED);
}

static void apply_badge_state(deneb_print_display_state_t state)
{
    if (!state_badge || (int)state == last_badge_state)
        return;
    last_badge_state = (int)state;

    uint32_t bg = UI_COLOR_CYAN_SOFT;
    uint32_t fg = UI_COLOR_CYAN;

    switch (state) {
        case DENEB_PRINT_DISPLAY_STATE_PRINTING:
            bg = UI_COLOR_OK_SOFT;
            fg = UI_COLOR_OK;
            break;
        case DENEB_PRINT_DISPLAY_STATE_ERROR:
            bg = UI_COLOR_DANGER_SOFT;
            fg = UI_COLOR_DANGER;
            break;
        case DENEB_PRINT_DISPLAY_STATE_COOLING:
            bg = UI_COLOR_CYAN_SOFT;
            fg = UI_COLOR_CYAN;
            break;
        case DENEB_PRINT_DISPLAY_STATE_HEATING:
        case DENEB_PRINT_DISPLAY_STATE_PREPARING:
            bg = UI_COLOR_SELECT_BG;
            fg = UI_COLOR_PRIMARY_BDR;
            break;
        case DENEB_PRINT_DISPLAY_STATE_PAUSED:
        case DENEB_PRINT_DISPLAY_STATE_PAUSING:
            bg = UI_COLOR_CARD_ALT;
            fg = UI_COLOR_TEXT;
            break;
        case DENEB_PRINT_DISPLAY_STATE_IDLE:
        default:
            break;
    }

    ui_style_badge(state_badge, state_label, bg, fg);
}

#ifndef DENEB_STATUS_ONLY
extern const screen_ops_t screen_error;
extern const screen_ops_t screen_material;

static bool saw_status, lost_status, last_active, show_recovery;
static uint32_t restored_at;
static lv_obj_t *cloud_badge;
static lv_obj_t *warning_btn, *warning_text;

static bool has_job_warning(const printer_state_t *s)
{
    return s->connected && !s->has_error && s->job_warning[0] &&
           backend_has_active_print_context() && !backend_has_abort_print_context();
}

/* Leave the active job in control. A fault or lost link takes the operator
 * back to Status instead of leaving an obsolete report on screen. */
static void refresh_warning(void)
{
    const printer_state_t *s = backend_get_state();
    if (!has_job_warning(s)) {
        screen_mgr_pop();
        return;
    }
    set_label_text(warning_text, s->job_warning);
}

static lv_obj_t *create_warning(void)
{
    lv_obj_t *page = ui_create_screen(10, 12, true);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    warning_text = lv_label_create(page);
    lv_obj_set_width(warning_text, lv_pct(100));
    lv_obj_set_style_text_color(warning_text, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_t *advice = lv_label_create(page);
    lv_obj_set_width(advice, lv_pct(100));
    lv_label_set_text(advice, locale_get("status.job_advice"));
    return page;
}

static const screen_ops_t screen_job_warning = {
    .name = "status.job_warning", .show_back = true, .create = create_warning,
    .refresh = refresh_warning, .refresh_period_ms = 250
};

/* Only the service can offer a refusal ID. The same command_fault text
 * without one is an ordinary fault, with no acknowledgement action. */
static uint64_t shown_refusal;
static lv_obj_t *refusal_detail, *refusal_hint, *refusal_ack;
static struct {
    uint64_t id;
    uint32_t frame;
    int result;
} ack_request;

/* The fault or refusal that has had its page. Each refusal has its own ID.
 * A fault only has its text, and ends with a report that has no fault. */
static struct {
    bool fault;
    uint64_t refusal;
    char key[sizeof(((printer_state_t *)0)->error_key)];
    char detail[sizeof(((printer_state_t *)0)->error_detail)];
} announced;

static bool has_refusal(const printer_state_t *s)
{
    return s->connected && s->has_error && s->file_refusal_id &&
           !strcmp(s->error_key, "command_fault") && !strcmp(s->error_category, "command");
}

static bool same_refusal(void)
{
    const printer_state_t *s = backend_get_state();
    return has_refusal(s) && s->file_refusal_id == shown_refusal &&
           !strcmp(s->error_detail, lv_label_get_text(refusal_detail));
}

/* The operator has seen this report, whatever opened its page. */
static bool report_seen(const printer_state_t *s, uint64_t refusal)
{
    /* The service withholds the ID of a refusal while a heater is on. */
    return announced.fault && (!refusal || refusal == announced.refusal) &&
           !strcmp(announced.key, s->error_key) && !strcmp(announced.detail, s->error_detail);
}

void fault_report_shown(uint64_t refusal)
{
    const printer_state_t *s = backend_get_state();
    if (report_seen(s, refusal))
        return;
    announced.fault = true;
    announced.refusal = refusal;
    snprintf(announced.key, sizeof(announced.key), "%s", s->error_key);
    snprintf(announced.detail, sizeof(announced.detail), "%s", s->error_detail);
}

static void show_ack_result(int result)
{
    const char *message = result == 0 ? "refusal.wait" :
        result == DENEB_COMMAND_UNCONFIRMED ? "refusal.unconfirmed" : "refusal.failed";
    set_btn_enabled(refusal_ack, false);
    set_label_text(refusal_hint, locale_get(message));
}

static void refresh_refusal(void)
{
    if (!same_refusal()) {
        /* A lost link closed the page, not the operator. */
        if (!backend_get_state()->connected)
            announced.fault = false;
        screen_mgr_pop();
        return;
    }
    fault_report_shown(shown_refusal);
    if (ack_request.id == shown_refusal)
        show_ack_result(ack_request.result);
}

static void acknowledge_cb(lv_event_t *e)
{
    (void)e;
    if (same_refusal() && ack_request.id != shown_refusal) {
        ack_request.id = shown_refusal;
        ack_request.result = backend_ack_file_refusal(shown_refusal);
        ack_request.frame = backend_get_state()->last_update_ms;
    }
    refresh_refusal();
}

static lv_obj_t *create_refusal(void)
{
    const printer_state_t *s = backend_get_state();
    shown_refusal = s->file_refusal_id;
    /* A missing reply needs a fresh report of this refusal and an explicit
     * new visit. Never retry on a timer, double tap or stale re-entry. */
    if (ack_request.result != 0 && ack_request.frame != s->last_update_ms)
        ack_request.id = 0;

    lv_obj_t *page = ui_create_screen(10, 8, true);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    refusal_detail = lv_label_create(page);
    lv_obj_set_width(refusal_detail, lv_pct(100));
    lv_obj_set_style_text_color(refusal_detail, lv_color_hex(UI_COLOR_WARN), 0);
    lv_label_set_text(refusal_detail, s->error_detail);
    refusal_hint = lv_label_create(page);
    lv_obj_set_width(refusal_hint, lv_pct(100));
    lv_label_set_text(refusal_hint, locale_get("refusal.hint"));
    refusal_ack = ui_create_btn(page, lv_pct(100), 40, locale_get("refusal.ack"),
                                &deneb_font_14, UI_BTN_PRIMARY, acknowledge_cb, NULL, NULL);
    return page;
}

static const screen_ops_t screen_file_refusal = {
    .name = "refusal.title", .show_back = true, .create = create_refusal,
    .refresh = refresh_refusal, .refresh_period_ms = 250
};

#ifdef BACKEND_COMM_STUB
static lv_obj_t *warning_example(void)
{
    lv_obj_t *page = create_warning();
    lv_label_set_text(warning_text, "T1 on line 12: outside the reviewed command set; "
                                     "2 lines outside the reviewed command set");
    return page;
}

const screen_ops_t screen_job_warning_example = {
    .name = "status.job_warning", .show_back = true, .create = warning_example
};

/* Display the same widgets without submitting an acknowledgement. */
static lv_obj_t *refusal_example(void)
{
    lv_obj_t *page = create_refusal();
    lv_label_set_text(refusal_detail, "job policy refused M204 on line 21");
    return page;
}

static lv_obj_t *ack_example(int result)
{
    lv_obj_t *page = refusal_example();
    show_ack_result(result);
    return page;
}

static lv_obj_t *waiting_example(void) { return ack_example(0); }
static lv_obj_t *unconfirmed_example(void) { return ack_example(DENEB_COMMAND_UNCONFIRMED); }
static lv_obj_t *failed_example(void) { return ack_example(-1); }

const screen_ops_t screen_refusal_example = {
    .name = "refusal.title", .show_back = true, .create = refusal_example
};
const screen_ops_t screen_refusal_waiting_example = {
    .name = "refusal.title", .show_back = true, .create = waiting_example
};
const screen_ops_t screen_refusal_unconfirmed_example = {
    .name = "refusal.title", .show_back = true, .create = unconfirmed_example
};
const screen_ops_t screen_refusal_failed_example = {
    .name = "refusal.title", .show_back = true, .create = failed_example
};
#endif

static void warning_cb(lv_event_t *e)
{
    (void)e;
    if (has_job_warning(backend_get_state()))
        screen_mgr_push(&screen_job_warning);
}

/* The page below keeps its own work, but a finger on one of its buttons
 * would act on the page that opens, and typed text would be lost. */
static bool page_in_use(void)
{
#ifdef DENEB_IMAGE_ADMIN
    if (network_editor_open())
        return true;
#endif
    const lv_indev_t *touch = lv_indev_get_next(NULL);
    return touch && lv_indev_get_state(touch) == LV_INDEV_STATE_PRESSED;
}

/* Display only. Nothing here clears a fault, moves or heats. */
bool fault_screen_poll(const char *current)
{
    const printer_state_t *s = backend_get_state();
    bool fault_open = !strcmp(current, screen_error.name);
    bool refusal_open = !strcmp(current, screen_file_refusal.name);
    bool open = fault_open || refusal_open;
    /* A lost link does not end a fault. */
    if (!s->connected)
        return open;
    if (!s->has_error) {
        announced.fault = false;
        return open;
    }
    uint64_t refusal = has_refusal(s) ? s->file_refusal_id : 0;
    if (report_seen(s, refusal))
        return open;
    if (open) {
        /* Either page follows its report. Only the refusal page acknowledges. */
        if (fault_open && refusal)
            screen_mgr_replace(&screen_file_refusal);
        return true;
    }
    if (page_in_use() || screen_mgr_depth() >= SCREEN_STACK_MAX)
        return false;
    screen_mgr_push(refusal ? &screen_file_refusal : &screen_error);
    return true;
}

static void fault_details_cb(lv_event_t *e)
{
    (void)e;
    const printer_state_t *s = backend_get_state();
    if (!s->connected || !s->has_error || screen_mgr_depth() >= SCREEN_STACK_MAX)
        return;
    if (has_refusal(s)) {
        screen_mgr_push(&screen_file_refusal);
        return;
    }
    screen_mgr_push(&screen_error);
}

static void update_status(void);
static print_button_t displayed_button;

static void control_cb(lv_event_t *e)
{
    /* Revalidate the action on the button the operator actually saw. */
    print_controls_request(lv_event_get_current_target_obj(e) == stop_btn ?
                           PRINT_STOP : displayed_button);
    update_status();
}

/* Only a pause needs it here. It takes a third of the row then. */
static void show_material_btn(bool paused)
{
    lv_obj_set_hidden(material_btn, !paused);
    lv_obj_set_width(pause_resume_btn, paused ? 98 : 150);
    lv_obj_set_width(stop_btn, paused ? 98 : 150);
}

static void material_cb(lv_event_t *e)
{
    (void)e;
    screen_mgr_push(&screen_material);
}
#endif

static void set_temp_label(lv_obj_t *label, float cur, float target, bool missing)
{
    if (missing) {
        set_label_text(label, "-- / --");
        return;
    }
    char text[32];
    snprintf(text, sizeof(text), "%.0f / %.0f \u00b0C", cur, target);
    set_label_text(label, text);
}

static void set_duration(lv_obj_t *label, int seconds)
{
    char text[16];
    locale_format_duration(text, sizeof(text), seconds);
    set_label_text(label, text);
}

static void set_job_details(const printer_state_t *job)
{
    lv_obj_set_hidden(lv_obj_get_parent(material_label), !job);
    lv_obj_set_hidden(lv_obj_get_parent(time_total_label), !job);
    set_duration(time_left_label, job ? job->time_left : 0);
    set_duration(time_total_label, job ? job->time_total : 0);

    /* Dots mode can shorten LVGL's copy of a long imported profile name. */
    const char *material = job && job->job_material[0] ? job->job_material : "--";
    if (strcmp(material_text, material)) {
        lv_label_set_text(material_label, material);
        snprintf(material_text, sizeof(material_text), "%s", material);
    }
}

static const char *display_state_locale_key(deneb_print_display_state_t state)
{
    switch (state) {
        case DENEB_PRINT_DISPLAY_STATE_ERROR:
            return "status.error";
        case DENEB_PRINT_DISPLAY_STATE_COOLING:
            return "status.cooling";
        case DENEB_PRINT_DISPLAY_STATE_PAUSED:
            return "status.paused";
        case DENEB_PRINT_DISPLAY_STATE_PAUSING:
            return "status.pausing";
        case DENEB_PRINT_DISPLAY_STATE_HEATING:
            return "status.heating";
        case DENEB_PRINT_DISPLAY_STATE_PREPARING:
            return "status.preparing";
        case DENEB_PRINT_DISPLAY_STATE_PRINTING:
            return "status.printing";
        case DENEB_PRINT_DISPLAY_STATE_IDLE:
        default:
            return "status.idle";
    }
}

static void set_thumb_source(int job_active)
{
    const void *src;
    int want_job;
    struct stat st;
    FILE *f;

    if (!thumb)
        return;

    want_job = job_active &&
               stat(DENEB_ACTIVE_THUMB_PATH, &st) == 0 &&
               st.st_size == (off_t)STATUS_THUMB_BYTES;

    if (want_job == thumb_is_job &&
        (!want_job || (active_thumb_map != NULL &&
                       st.st_ino == thumb_inode &&
                       st.st_mtime == thumb_mtime &&
                       st.st_size == thumb_size)))
        return;

    uint8_t *loaded_map = NULL;
    if (want_job) {
        loaded_map = malloc(STATUS_THUMB_BYTES);
        f = loaded_map ? fopen(DENEB_ACTIVE_THUMB_PATH, "rb") : NULL;
        if (!f ||
            fread(loaded_map, 1, STATUS_THUMB_BYTES, f) != STATUS_THUMB_BYTES) {
            if (f)
                fclose(f);
            free(loaded_map);
            loaded_map = NULL;
            want_job = 0;
        } else {
            fclose(f);
        }
    }

    /* Detach any previous dynamic thumbnail buffer before freeing it. */
    lv_image_cache_drop(NULL);
    if (want_job) {
        free(active_thumb_map);
        active_thumb_map = loaded_map;
        active_thumb_dsc.data = active_thumb_map;
        src = (const void *)&active_thumb_dsc;
    } else {
        src = (const void *)&deneb_logo_116;
    }
    thumb_is_job = want_job;
    thumb_inode = want_job ? st.st_ino : 0;
    thumb_mtime = want_job ? st.st_mtime : 0;
    thumb_size = want_job ? st.st_size : 0;
    lv_image_set_src(thumb, src);
    if (!want_job && active_thumb_map) {
        free(active_thumb_map);
        active_thumb_map = NULL;
        active_thumb_dsc.data = NULL;
    }
    lv_obj_invalidate(thumb);
}

static void update_status(void)
{
#ifdef DENEB_IMAGE_ADMIN
    if (remote_badge)
        lv_obj_set_hidden(remote_badge, !deneb_remote_recent());
#endif
    if (!status_screen) return;

    const printer_state_t *s = backend_get_state();
    /* A connected service can report a fault before either sensor has
     * answered. A reported zero is still a reading. */
    bool offline = !s->connected ||
                   (s->has_error && !strcmp(s->error_key, "controller_unavailable"));
    set_temp_label(nozzle_temp_label, s->nozzle_temp_cur, s->nozzle_temp_set,
                   offline || s->nozzle_temp_missing);
    set_temp_label(bed_temp_label, s->bed_temp_cur, s->bed_temp_set,
                   offline || s->bed_temp_missing);
#ifdef DENEB_STATUS_ONLY
    if (s->connected && s->has_error) {
        apply_badge_state(DENEB_PRINT_DISPLAY_STATE_ERROR);
        set_label_text(state_label, locale_get(offline ? "status.offline" : "status.error"));
        /* The monitor stops polling on a latched fault. The values are a
         * snapshot, and either sensor may never have reported on this link. */
        set_file_label_text(locale_get(offline ? "status.no_file" : "preview.last_temps"));
        set_job_details(NULL);
        return;
    }
#endif
    if (!s->connected) {
#ifndef DENEB_STATUS_ONLY
        lost_status = saw_status;
        lv_obj_set_hidden(cloud_badge, true);
        lv_obj_set_hidden(warning_btn, true);
        apply_badge_state(lost_status ? DENEB_PRINT_DISPLAY_STATE_ERROR :
                                        DENEB_PRINT_DISPLAY_STATE_PREPARING);
        set_label_text(state_label, locale_get(lost_status ? "status.lost" : "status.wait"));
        set_file_label_text(locale_get(last_active ? "status.unknown_job" : "status.no_file"));
#else
        apply_badge_state(DENEB_PRINT_DISPLAY_STATE_PREPARING);
        set_label_text(state_label, locale_get("status.preparing"));
        set_file_label_text(locale_get("status.no_file"));
#endif
        set_job_details(NULL);
        set_progress(0);
        set_btn_enabled(pause_resume_btn, 0);
        if (pause_resume_label)
            set_label_text(pause_resume_label, locale_get("print.pause"));
        set_btn_enabled(stop_btn, 0);
#ifndef DENEB_STATUS_ONLY
        show_material_btn(false);
#endif
        set_thumb_source(0);
        return;
    }

    char resolved_name[128];
    deneb_print_context_flags_t context =
        backend_get_print_display_context(resolved_name, sizeof(resolved_name));
    int job_active = context.has_active_context;
    int aborting = backend_has_abort_print_context();
    deneb_print_display_state_t display_state = deneb_print_display_state_with_req(
        s->connected, s->has_error, s->is_paused, s->is_printing, aborting,
        context.has_preparing_context, s->time_total, s->current_req);

    const char *display_name = locale_get("status.no_file");
    if (job_active && resolved_name[0])
        display_name = resolved_name;

    /* Printer state */
    apply_badge_state(display_state);
#ifndef DENEB_STATUS_ONLY
    saw_status = true;
    if (lost_status) {
        restored_at = lv_tick_get();
        show_recovery = last_active && !job_active;
        lost_status = false;
    }
    last_active = job_active;
    if (job_active || lv_tick_elaps(restored_at) >= 10000)
        show_recovery = false;
    if (show_recovery)
        display_name = locale_get("status.unknown_job");
    print_controls_t controls = print_controls_read(s);
    lv_obj_set_state(file_label, LV_STATE_USER_1, controls.failure[0] || controls.queue_uncleared);
    if (controls.queue_uncleared)
        display_name = locale_get("print.queue_uncleared");
    else if (controls.failure[0])
        display_name = controls.failure;
    displayed_button = s->is_paused ? PRINT_RESUME : PRINT_PAUSE;
    set_label_text(pause_resume_label, locale_get(s->is_paused ? "print.resume" : "print.pause"));
    set_btn_enabled(pause_resume_btn, controls.enabled[displayed_button]);
    set_btn_enabled(stop_btn, controls.enabled[PRINT_STOP]);
    show_material_btn(s->is_paused && !s->has_error);
    lv_obj_set_hidden(cloud_badge, !job_active || !s->cloud_job_id[0]);
    lv_obj_set_hidden(warning_btn, !has_job_warning(s));
    set_label_text(state_label, locale_get(s->has_error ? "error.details" :
                                          controls.pending ? controls.pending :
                                          display_state_locale_key(display_state)));
#else
    set_label_text(state_label, locale_get(display_state_locale_key(display_state)));
#endif

    set_job_details(job_active && !aborting && !s->has_error ? s : NULL);

    /* Progress */
    int pct = (int)s->progress;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    set_progress(pct);

    /* File */
    set_file_label_text(display_name);

    /* Thumbnail */
    set_thumb_source(job_active);
}

static lv_obj_t *create_detail_row(lv_obj_t *parent, const char *key)
{
    lv_obj_t *row = ui_create_transparent_box(parent, 166, 15);
    lv_obj_set_style_text_font(row, &deneb_font_12, 0);
    lv_obj_set_style_pad_column(row, 4, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *caption = lv_label_create(row);
    lv_label_set_text(caption, locale_get(key));
    lv_obj_set_style_text_color(caption, lv_color_hex(UI_COLOR_TEXT_DIM), 0);

    lv_obj_t *value = lv_label_create(row);
    lv_obj_set_flex_grow(value, 1);
    lv_obj_set_height(value, 15);
    lv_label_set_long_mode(value, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_color(value, lv_color_hex(UI_COLOR_TEXT), 0);
    return value;
}

static lv_obj_t *create_temp_row(lv_obj_t *parent, const lv_image_dsc_t *icon,
                                 uint32_t icon_color)
{
    lv_obj_t *row = ui_create_transparent_box(parent, 166, 18);

    lv_obj_t *icon_img = lv_image_create(row);
    lv_image_set_src(icon_img, icon);
    lv_obj_set_style_image_recolor(icon_img, lv_color_hex(icon_color), 0);
    lv_obj_set_style_image_recolor_opa(icon_img, LV_OPA_COVER, 0);
    lv_obj_align(icon_img, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *temp_lbl = lv_label_create(row);
    lv_label_set_text(temp_lbl, "-- / --");
    lv_obj_set_width(temp_lbl, 140);
    lv_obj_set_style_text_align(temp_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_color(temp_lbl, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(temp_lbl, &deneb_font_14, 0);
    lv_obj_align(temp_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

    return temp_lbl;
}

static lv_obj_t *status_create(void)
{
    last_badge_state = -1;

    status_screen = ui_create_screen(6, 4, false);
    lv_obj_set_flex_flow(status_screen, LV_FLEX_FLOW_COLUMN);

    /* Top row: 116x116 framed thumbnail + telemetry column */
    lv_obj_t *top_row = ui_create_transparent_box(status_screen, 308, 116);
    lv_obj_set_flex_flow(top_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(top_row, 8, 0);

    lv_obj_t *thumb_frame = lv_obj_create(top_row);
    lv_obj_set_size(thumb_frame, 116, 116);
    lv_obj_set_style_bg_color(thumb_frame, lv_color_hex(0x04101F), 0);
    lv_obj_set_style_bg_opa(thumb_frame, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(thumb_frame, lv_color_hex(UI_COLOR_BORDER), 0);
    lv_obj_set_style_border_width(thumb_frame, 1, 0);
    lv_obj_set_style_radius(thumb_frame, UI_RADIUS_CARD, 0);
    lv_obj_set_style_pad_all(thumb_frame, 0, 0);
    lv_obj_set_style_clip_corner(thumb_frame, true, 0);
    lv_obj_remove_flag(thumb_frame, LV_OBJ_FLAG_SCROLLABLE);

    thumb = lv_image_create(thumb_frame);
    lv_image_set_src(thumb, &deneb_logo_116);
    lv_obj_set_size(thumb, 116, 116);
    lv_obj_center(thumb);
    lv_image_set_inner_align(thumb, LV_IMAGE_ALIGN_CONTAIN);
    thumb_is_job = 0;
#ifndef DENEB_STATUS_ONLY
    cloud_badge = lv_label_create(thumb_frame);
    lv_obj_set_style_text_font(cloud_badge, &deneb_font_12, 0);
    lv_obj_set_style_bg_color(cloud_badge, lv_color_hex(UI_COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(cloud_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(cloud_badge, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_set_style_pad_all(cloud_badge, 3, 0);
    lv_label_set_text(cloud_badge, locale_get("status.cloud_job"));
    lv_obj_align(cloud_badge, LV_ALIGN_TOP_MID, 0, 3);
    lv_obj_set_hidden(cloud_badge, true);
    warning_btn = ui_create_btn(thumb_frame, 100, 36, LV_SYMBOL_WARNING " G-code",
                                &deneb_font_14, UI_BTN_WARN, warning_cb, NULL, NULL);
    lv_obj_center(warning_btn);
    lv_obj_set_hidden(warning_btn, true);
#endif
#ifdef DENEB_IMAGE_ADMIN
    remote_badge = lv_label_create(thumb_frame);
    lv_obj_set_style_text_font(remote_badge, &deneb_font_12, 0);
    lv_obj_set_style_bg_color(remote_badge, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_set_style_bg_opa(remote_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(remote_badge, lv_color_hex(0x04101F), 0);
    lv_obj_set_style_pad_all(remote_badge, 3, 0);
    lv_label_set_text(remote_badge, locale_get("status.remote"));
    lv_obj_align(remote_badge, LV_ALIGN_BOTTOM_MID, 0, -3);
#ifndef DENEB_STATUS_ONLY
    lv_obj_set_clickable(remote_badge, true);
    lv_obj_set_ext_click_area(remote_badge, 4);
    lv_obj_add_event_cb(remote_badge, open_lan_history, LV_EVENT_CLICKED, NULL);
#endif
    lv_obj_set_hidden(remote_badge, !deneb_remote_recent());
#endif

    lv_obj_t *info_col = ui_create_transparent_box(top_row, 184, 116);
    lv_obj_set_style_pad_row(info_col, 0, 0);
    lv_obj_set_flex_flow(info_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(info_col, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    /* State pill badge */
    state_badge = lv_obj_create(info_col);
    lv_obj_set_size(state_badge, LV_SIZE_CONTENT, 24);
    lv_obj_set_style_min_width(state_badge, 92, 0);
    lv_obj_set_style_max_width(state_badge, 184, 0);
    lv_obj_set_style_pad_hor(state_badge, 10, 0);
    lv_obj_set_style_pad_ver(state_badge, 0, 0);
    lv_obj_set_style_shadow_width(state_badge, 0, 0);
    lv_obj_remove_flag(state_badge, LV_OBJ_FLAG_SCROLLABLE);
#ifndef DENEB_STATUS_ONLY
    lv_obj_set_clickable(state_badge, true);
    lv_obj_add_event_cb(state_badge, fault_details_cb, LV_EVENT_CLICKED, NULL);
#endif

    state_label = lv_label_create(state_badge);
    lv_label_set_text(state_label, locale_get("status.idle"));
    lv_obj_set_style_text_font(state_label, &deneb_font_12, 0);
    lv_obj_center(state_label);
    apply_badge_state(DENEB_PRINT_DISPLAY_STATE_IDLE);

    /* Temperatures and estimates share the space beside the thumbnail. */
    lv_obj_t *telem_card = ui_create_card(info_col, 184, 88, 2);
    lv_obj_set_style_pad_row(telem_card, 0, 0);
    lv_obj_set_style_pad_hor(telem_card, 8, 0);
    lv_obj_set_flex_flow(telem_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(telem_card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    nozzle_temp_label = create_temp_row(telem_card, &ic_nozzle_16, UI_COLOR_GOLD);
    bed_temp_label = create_temp_row(telem_card, &ic_bed_16, UI_COLOR_CYAN);
    ui_create_divider(telem_card, 166);
    material_label = create_detail_row(telem_card, "menu.material");
    time_total_label = create_detail_row(telem_card, "status.total");
    time_left_label = create_detail_row(telem_card, "status.left");
    material_text[0] = '\0';
    set_job_details(NULL);

    /* File & progress card */
    lv_obj_t *prog_card = ui_create_card(status_screen, 308, 36, 5);
    lv_obj_set_style_pad_hor(prog_card, 8, 0);
    lv_obj_set_flex_flow(prog_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(prog_card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *meta_row = ui_create_transparent_box(prog_card, 290, 14);
    file_label = lv_label_create(meta_row);
    file_label_text_valid = false;
    set_file_label_text(locale_get("status.no_file"));
    lv_obj_set_width(file_label, 240);
    lv_obj_set_style_text_color(file_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_color(file_label, lv_color_hex(UI_COLOR_WARN), LV_STATE_USER_1);
    lv_obj_set_style_text_font(file_label, &deneb_font_12, 0);
    lv_label_set_long_mode(file_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(file_label, LV_ALIGN_LEFT_MID, 0, 0);

    progress_label = lv_label_create(meta_row);
    lv_label_set_text(progress_label, "0%");
    lv_obj_set_style_text_color(progress_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(progress_label, &deneb_font_12, 0);
    lv_obj_set_width(progress_label, 46);
    lv_obj_set_style_text_align(progress_label, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(progress_label, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_align(progress_label, LV_ALIGN_RIGHT_MID, 0, 0);

    progress_bar = lv_bar_create(prog_card);
    lv_obj_set_size(progress_bar, 290, 8);
    lv_bar_set_range(progress_bar, 0, 100);
    lv_bar_set_value(progress_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(progress_bar, lv_color_hex(UI_COLOR_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(progress_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(progress_bar, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(progress_bar, lv_color_hex(UI_COLOR_CYAN), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(progress_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(progress_bar, 4, LV_PART_INDICATOR);

#ifdef DENEB_STATUS_ONLY
    lv_obj_t *checks = ui_create_transparent_box(status_screen, 308, 34);
    lv_obj_t *notice = lv_label_create(checks);
    lv_obj_set_style_text_font(notice, &deneb_font_12, 0);
    lv_obj_align(notice, LV_ALIGN_LEFT_MID, 0, 0);
#ifdef DENEB_RAM_PREVIEW
    lv_label_set_text(notice, locale_get("preview.home"));
#else
    lv_label_set_text(notice, locale_get("preview.status_only"));
#endif
    lv_obj_set_style_text_color(notice, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_t *run = ui_create_btn(checks, 115, 34, locale_get("preview.run_checks"), &deneb_font_14,
                                  UI_BTN_PRIMARY, ram_checks_open, NULL, NULL);
    lv_obj_align(run, LV_ALIGN_RIGHT_MID, 0, 0);
#else
    /* Controls */
    lv_obj_t *ctrl_row = ui_create_transparent_box(status_screen, 308, 36);
    lv_obj_set_flex_flow(ctrl_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctrl_row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    pause_resume_btn = ui_create_btn(ctrl_row, 150, 36,
                                     locale_get("print.pause"), &deneb_font_12,
                                     UI_BTN_DEFAULT, control_cb, NULL,
                                     &pause_resume_label);
    set_btn_enabled(pause_resume_btn, 0);

    material_btn = ui_create_btn(ctrl_row, 98, 36, locale_get("menu.material"), &deneb_font_12,
                                 UI_BTN_DEFAULT, material_cb, NULL, NULL);
    lv_obj_set_hidden(material_btn, true);

    stop_btn = ui_create_btn(ctrl_row, 150, 36,
                             locale_get("print.stop"), &deneb_font_12,
                             UI_BTN_DANGER, control_cb, NULL, NULL);
    set_btn_enabled(stop_btn, 0);
#endif

    return status_screen;
}

static void status_destroy(void)
{
#ifndef DENEB_STATUS_ONLY
    cloud_badge = NULL;
    warning_btn = NULL;
    saw_status = lost_status = last_active = show_recovery = false;
#endif
#ifdef DENEB_IMAGE_ADMIN
    remote_badge = NULL;
#endif
#ifdef DENEB_STATUS_ONLY
    ram_checks_close();
#endif
    status_screen = NULL;
    state_badge = NULL;
    state_label = NULL;
    nozzle_temp_label = NULL;
    bed_temp_label = NULL;
    time_left_label = NULL;
    time_total_label = NULL;
    material_label = NULL;
    progress_bar = NULL;
    progress_label = NULL;
    file_label = NULL;
    thumb = NULL;
    pause_resume_btn = NULL;
    pause_resume_label = NULL;
    material_btn = NULL;
    stop_btn = NULL;
    last_badge_state = -1;
    thumb_is_job = 0;
    thumb_inode = 0;
    thumb_mtime = 0;
    thumb_size = 0;
    if (thumb)
        lv_image_set_src(thumb, &deneb_logo_116);
    lv_image_cache_drop(NULL);
    free(active_thumb_map);
    active_thumb_map = NULL;
    active_thumb_dsc.data = NULL;
}

const screen_ops_t screen_status = {
    .name = "menu.status",
    .create = status_create,
    .destroy = status_destroy,
    .show_back = true,
    .refresh = update_status,
    .refresh_period_ms = 250,
};
