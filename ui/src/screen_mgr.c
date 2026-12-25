/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Screen manager. LVGL v9 API.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "ui_watch.h"

#include <stdio.h>
#include <string.h>

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
#include "digital_factory_transfer.h"
static deneb_df_transfer_t transfer;
#endif

static const screen_ops_t *stack[SCREEN_STACK_MAX];
static lv_obj_t *screen_objs[SCREEN_STACK_MAX];
static int stack_top = -1;
static lv_obj_t *header_bar = NULL;
static lv_obj_t *header_title = NULL;
static lv_obj_t *back_btn = NULL;
static lv_timer_t *refresh_timer = NULL;

static void update_header(void);
static void finish_transition(uint32_t start);
static void back_btn_click_cb(lv_event_t *e);

static void refresh_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    stack[stack_top]->refresh();
}

static uint32_t begin_transition(void)
{
    uint32_t start = lv_tick_get();
    if (refresh_timer)
        lv_timer_pause(refresh_timer);
    return start;
}

/* Includes layout and synchronous framebuffer flushes, even for redraws
 * outside a page transition. LVGL uses CLOCK_MONOTONIC on the printer. */
static void watch_refresh(lv_event_t *event)
{
    static uint32_t start;
    static ui_watch_t warning;
    if (lv_event_get_code(event) == LV_EVENT_REFR_START)
        start = lv_tick_get();
    else
        ui_watch_elapsed(&warning, "render", start, lv_tick_get());
}

static void refresh_visible_screen(void)
{
    const screen_ops_t *ops = stack[stack_top];

    if (!ops->refresh)
        return;

    ops->refresh();
    if (!refresh_timer) {
        refresh_timer = lv_timer_create(refresh_timer_cb, ops->refresh_period_ms, NULL);
    } else {
        lv_timer_set_period(refresh_timer, ops->refresh_period_ms);
        lv_timer_reset(refresh_timer);
        lv_timer_resume(refresh_timer);
    }
}

void screen_mgr_init(void)
{
    stack_top = -1;
    memset(stack, 0, sizeof(stack));
    memset(screen_objs, 0, sizeof(screen_objs));

    lv_display_t *display = lv_display_get_default();
    if (lv_display_add_event_cb(display, watch_refresh, LV_EVENT_REFR_START, NULL))
        lv_display_add_event_cb(display, watch_refresh, LV_EVENT_REFR_READY, NULL);

    header_bar = lv_obj_create(lv_screen_active());
    lv_obj_set_size(header_bar, UI_SCREEN_W, UI_HEADER_H);
    lv_obj_align(header_bar, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(header_bar, lv_color_hex(UI_COLOR_HEADER), 0);
    lv_obj_set_style_bg_opa(header_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(header_bar, 0, 0);
    lv_obj_set_style_border_color(header_bar, lv_color_hex(UI_COLOR_HEADER_BORDER), 0);
    lv_obj_set_style_border_width(header_bar, 1, 0);
    lv_obj_set_style_border_side(header_bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_pad_hor(header_bar, 6, 0);
    lv_obj_set_style_pad_ver(header_bar, 3, 0);
    lv_obj_set_style_text_font(header_bar, &deneb_font_14, 0);
    lv_obj_remove_flag(header_bar, LV_OBJ_FLAG_SCROLLABLE);

    back_btn = lv_button_create(header_bar);
    lv_obj_set_size(back_btn, 44, 24);
    lv_obj_align(back_btn, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_bg_color(back_btn, lv_color_hex(UI_COLOR_CARD_ALT), 0);
    lv_obj_set_style_bg_color(back_btn, lv_color_hex(UI_COLOR_BTN_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(UI_COLOR_BTN_BORDER), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, UI_RADIUS_BTN, 0);
    lv_obj_set_style_shadow_width(back_btn, 0, 0);
    lv_obj_set_style_pad_all(back_btn, 0, 0);
    lv_obj_t *back_label = lv_label_create(back_btn);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_color(back_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(back_label, &deneb_font_14, 0);
    lv_obj_center(back_label);
    lv_obj_add_event_cb(back_btn, back_btn_click_cb, LV_EVENT_CLICKED, NULL);

    header_title = lv_label_create(header_bar);
    lv_obj_set_style_text_color(header_title, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(header_title, &deneb_font_14, 0);
    lv_obj_align(header_title, LV_ALIGN_CENTER, 0, 0);

    lv_obj_add_flag(header_bar, LV_OBJ_FLAG_HIDDEN);
}

void screen_mgr_push(const screen_ops_t *ops)
{
    if (stack_top >= SCREEN_STACK_MAX - 1) {
        fprintf(stderr, "screen_mgr: stack full, cannot push %s\n", ops->name);
        return;
    }

    uint32_t start = begin_transition();
    if (stack_top >= 0 && screen_objs[stack_top]) {
        /* An incoming notice must not leave a top-layer editor over it. */
        lv_obj_send_event(screen_objs[stack_top], LV_EVENT_CANCEL, NULL);
        lv_obj_add_flag(screen_objs[stack_top], LV_OBJ_FLAG_HIDDEN);
    }

    stack_top++;
    stack[stack_top] = ops;
    screen_objs[stack_top] = ops->create();
    lv_obj_set_style_text_font(screen_objs[stack_top], &deneb_font_14, 0);

    refresh_visible_screen();
    update_header();
    finish_transition(start);
}

void screen_mgr_pop(void)
{
    if (stack_top <= 0) {
        fprintf(stderr, "screen_mgr: cannot pop root screen\n");
        return;
    }

    uint32_t start = begin_transition();
    if (stack[stack_top]->destroy)
        stack[stack_top]->destroy();
    if (screen_objs[stack_top]) {
        lv_obj_delete(screen_objs[stack_top]);
        screen_objs[stack_top] = NULL;
    }
    stack[stack_top] = NULL;
    stack_top--;

    if (screen_objs[stack_top])
        lv_obj_remove_flag(screen_objs[stack_top], LV_OBJ_FLAG_HIDDEN);

    refresh_visible_screen();
    update_header();
    finish_transition(start);
}

void screen_mgr_replace(const screen_ops_t *ops)
{
    if (stack_top < 0) {
        screen_mgr_push(ops);
        return;
    }

    uint32_t start = begin_transition();
    if (stack[stack_top]->destroy)
        stack[stack_top]->destroy();
    if (screen_objs[stack_top]) {
        lv_obj_delete(screen_objs[stack_top]);
        screen_objs[stack_top] = NULL;
    }

    stack[stack_top] = ops;
    screen_objs[stack_top] = ops->create();
    lv_obj_set_style_text_font(screen_objs[stack_top], &deneb_font_14, 0);

    refresh_visible_screen();
    update_header();
    finish_transition(start);
}

void screen_mgr_rebuild_stack(void)
{
    if (stack_top < 0)
        return;

    uint32_t start = begin_transition();
    for (int i = 0; i <= stack_top; i++) {
        if (stack[i] && stack[i]->destroy)
            stack[i]->destroy();
        if (screen_objs[i]) {
            lv_obj_delete(screen_objs[i]);
            screen_objs[i] = NULL;
        }
    }

    for (int i = 0; i <= stack_top; i++) {
        if (!stack[i] || !stack[i]->create)
            continue;

        screen_objs[i] = stack[i]->create();
        lv_obj_set_style_text_font(screen_objs[i], &deneb_font_14, 0);

        if (i < stack_top)
            lv_obj_add_flag(screen_objs[i], LV_OBJ_FLAG_HIDDEN);
    }

    refresh_visible_screen();
    update_header();
    finish_transition(start);
}

const char *screen_mgr_current_name(void)
{
    if (stack_top >= 0 && stack[stack_top])
        return stack[stack_top]->name;
    return "(none)";
}

int screen_mgr_depth(void)
{
    return stack_top + 1;
}

bool screen_mgr_contains(const screen_ops_t *ops)
{
    for (int i = 0; i <= stack_top; i++)
        if (stack[i] == ops)
            return true;
    return false;
}

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
static void show_transfer(deneb_df_transfer_t next)
{
    /* Keep the notice legible on a panel that was idle before the download. */
    if (next != DENEB_DF_TRANSFER_NONE)
        lv_display_trigger_activity(lv_display_get_default());
    if (next == transfer) return;
    if (next == DENEB_DF_TRANSFER_NONE) {
        update_header();
        return;
    }

    transfer = next;
    const char *key = next == DENEB_DF_TRANSFER_RECEIVING ? "digital_factory.receiving" :
                      next == DENEB_DF_TRANSFER_FAILED ? "digital_factory.receive_failed" :
                      "digital_factory.check_jobs";
    lv_obj_set_style_text_font(header_title, &deneb_font_12, 0);
    lv_obj_set_style_text_color(header_title, lv_color_hex(
        next == DENEB_DF_TRANSFER_RECEIVING ? UI_COLOR_CYAN : UI_COLOR_WARN), 0);
    /* Center the message in the space to the right of Back. */
    if (stack_top > 0 && stack[stack_top]->show_back)
        lv_obj_align(header_title, LV_ALIGN_CENTER, lv_obj_get_width(back_btn) / 2, 0);
    lv_label_set_text_fmt(header_title, "%s - %s", locale_get("digital_factory.title"), locale_get(key));
}

void screen_mgr_update_transfer(bool idle)
{
    const char *page = screen_mgr_current_name();
    if (strcmp(page, "app.name") && strcmp(page, "menu.status") &&
        strcmp(page, "settings.digital_factory"))
        return;

    show_transfer(idle ? deneb_df_transfer_read() : DENEB_DF_TRANSFER_NONE);
}

#ifdef BACKEND_COMM_STUB
void screen_mgr_transfer_example(deneb_df_transfer_t example)
{
    show_transfer(example);
}
#endif
#endif

static void update_header(void)
{
    if (stack_top < 0) {
        lv_obj_add_flag(header_bar, LV_OBJ_FLAG_HIDDEN);
        return;
    }

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
    if (transfer != DENEB_DF_TRANSFER_NONE) {
        transfer = DENEB_DF_TRANSFER_NONE;
        lv_obj_set_style_text_font(header_title, &deneb_font_14, 0);
        lv_obj_set_style_text_color(header_title, lv_color_hex(UI_COLOR_TEXT), 0);
    }
#endif
    lv_obj_remove_flag(header_bar, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(header_title, locale_get(stack[stack_top]->name));

    if (stack_top > 0 && stack[stack_top]->show_back) {
        lv_obj_remove_flag(back_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(header_title, LV_ALIGN_CENTER, 16, 0);
    } else {
        lv_obj_add_flag(back_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(header_title, LV_ALIGN_CENTER, 0, 0);
    }
}

static void finish_transition(uint32_t start)
{
    static ui_watch_t warning;
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    ui_watch_elapsed(&warning, "page", start, lv_tick_get());
}

static void back_btn_click_cb(lv_event_t *e)
{
    (void)e;
    screen_mgr_pop();
}
