/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_LVGL_FIXTURE_H
#define DENEB_TEST_LVGL_FIXTURE_H

#include "../../common/tests/fixture_host.h"
#include "app_fonts.h"
#include "locale.h"
#include "lvgl.h"
#include "screen_mgr.h"
#include "drivers/fb_driver.h"

/* Look up the container once. Diagnose an absent parent before asking
 * LVGL to find any of its children. */
#define WITH_WIDGET(parent, find, widget, index) \
    FIXTURE_RESULT(lv_obj_t *parent, find, parent); \
    FIXTURE_RESULT(lv_obj_t *widget, lv_obj_get_child(parent, index), widget)
#define WIDGET_PAIR(parent, first, a, second, b) \
    FIXTURE_RESULT(lv_obj_t *first, lv_obj_get_child(parent, a), first); \
    FIXTURE_RESULT(lv_obj_t *second, lv_obj_get_child(parent, b), second)

static inline void init_graphics(void)
{
    lv_init();
    deneb_fonts_init();
}

static inline lv_display_t *create_panel(void)
{
    init_graphics();
    return lv_display_create(320, 240);
}

static inline void start_framebuffer(void)
{
    EXPECT_AFTER(init_graphics(), !fb_driver_init());
}

static inline lv_obj_t *empty_page(void)
{
    return lv_obj_create(lv_screen_active());
}

static inline void open_test_screen(const screen_ops_t *root)
{
    screen_mgr_init();
    screen_mgr_push(root);
}

static inline void destroy_page(const screen_ops_t *screen, lv_obj_t *page)
{
    screen->destroy();
    lv_obj_delete(page);
}

static inline void stop_graphics(void)
{
    locale_deinit();
    lv_deinit();
}

static inline void close_panel(lv_display_t *display)
{
    lv_display_delete(display);
    stop_graphics();
}

static inline lv_area_t widget_bounds(const lv_obj_t *widget)
{
    lv_area_t box;
    lv_obj_get_coords(widget, &box);
    return box;
}

static inline bool showing(const char *name)
{
    return !strcmp(screen_mgr_current_name(), name);
}

static inline bool label_reads(lv_obj_t *label, const char *text)
{
    return !strcmp(lv_label_get_text(label), text);
}

static inline void assert_label(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text))
        fprintf(stderr, "Expected %s, got %s\n", text, lv_label_get_text(label));
    assert(strcmp(lv_label_get_text(label), text) == 0);
}

static inline void finish_frame(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    CHECK_THEN(area && pixels, lv_display_flush_ready(display));
}

static inline void advance_ui(uint32_t ms)
{
    lv_tick_inc(ms);
    lv_timer_handler();
}

/* Poll a screen owner after giving its worker a millisecond to run. */
static inline void poll_screen_worker(void (*refresh)(void))
{
    usleep(1000);
    refresh();
}

/* On timer-driven pages, worker scheduling and the LVGL clock are independent. */
static inline void tick_after_worker(unsigned delay_us, uint32_t elapsed_ms)
{
    usleep(delay_us);
    advance_ui(elapsed_ms);
}

/* One 320 x 240 display per fixture. Its buffer must survive the last refresh. */
static inline void setup_test_display(lv_display_t *display, lv_display_flush_cb_t flush)
{
    static uint16_t buffer[320 * 40];
    CHECK_THEN(display, lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565));
    lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
}

/* A hidden page may still have the same text as the active one. Only
 * searches of the complete widget tree include hidden descendants. */
static inline lv_obj_t *find_widget(lv_obj_t *object, const lv_obj_class_t *type,
                                    const char *text, bool visible_only)
{
    if (visible_only && lv_obj_is_hidden(object))
        return NULL;
    if (lv_obj_check_type(object, type)) {
        if (type == &lv_label_class) {
            if (!strcmp(lv_label_get_text(object), text))
                return object;
        } else if (!text || find_widget(object, &lv_label_class, text, visible_only)) {
            return object;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(object); i++) {
        lv_obj_t *found = find_widget(lv_obj_get_child(object, i), type, text, visible_only);
        if (found)
            return found;
    }
    return NULL;
}

static inline bool has_text(lv_obj_t *object, const char *text)
{
    return find_widget(object, &lv_label_class, text, false) != NULL;
}

static inline lv_obj_t *find_label(lv_obj_t *object, const char *text)
{
    return find_widget(object, &lv_label_class, text, true);
}

static inline lv_obj_t *visible_label(const char *text)
{
    return find_label(lv_screen_active(), text);
}

static inline lv_obj_t *active_label(const char *key)
{
    return visible_label(locale_get(key));
}

static inline bool shows_key(const char *key)
{
    return active_label(key) != NULL;
}

static inline lv_obj_t *require_label(lv_obj_t *root, const char *text)
{
    FIXTURE_RESULT(lv_obj_t *label, find_label(root, text), label);
    return label;
}

static inline lv_obj_t *button_in(lv_obj_t *root, const char *text)
{
    lv_obj_t *button = lv_obj_get_parent(require_label(root, text));
    return FIXTURE_REPLY(lv_obj_check_type(button, &lv_button_class), button);
}

static inline lv_obj_t *visible_button(const char *text)
{
    return button_in(lv_screen_active(), text);
}

static inline lv_obj_t *active_button(const char *key)
{
    return visible_button(locale_get(key));
}

/* Some refusal tests deliberately send clicks to disabled controls. A handler
 * can replace the screen, so never inspect the target after delivery. */
static inline void send_click(lv_obj_t *target)
{
    CHECK_THEN(target, lv_obj_send_event(target, LV_EVENT_CLICKED, NULL));
}

#define EXPECT_CLICK(target, effect) do { \
    send_click(target); \
    assert((effect) && "after clicking " #target); \
} while (0)

/* Report the injected value together with the button that consumed it. */
#define EXPECT_CLICK_WITH(target, field, value, effect) \
    EXPECT_AFTER(INPUT_STEP(field, value, send_click(target)), effect)

/* A render or navigation step can replace every widget on the page.
 * Diagnose the resulting stack without keeping pointers to the old page. */
#define CHECK_SCREEN(condition, when, expected) do { \
    if (!(condition)) { \
        const char *page_name = screen_mgr_current_name(); \
        fprintf(stderr, "%s:%d: %s: %s on screen %s (depth %d), expected %s\n", \
                __FILE__, __LINE__, __func__, when, page_name ? page_name : "(unnamed)", screen_mgr_depth(), expected); \
        abort(); \
    } \
} while (0)
#define EXPECT_SCREEN(action, effect) do { \
    action; \
    CHECK_SCREEN((effect), "after " #action, #effect); \
} while (0)
#define EXPECT_SCREEN_WITH(field, value, action, effect) \
    EXPECT_SCREEN(INPUT_STEP(field, value, action), effect)
#define EXPECT_SCREEN_OVERRIDE(field, value, reset, action, effect) do { \
    EXPECT_SCREEN_WITH(field, value, action, effect); \
    (field) = (reset); \
} while (0)

/* Check the page reached by a last interaction before leaving it. */
#define EXPECT_AND_POP(action, effect) do { \
    EXPECT_SCREEN(action, effect); \
    screen_mgr_pop(); \
} while (0)
#define CHECK_AND_POP(check) do { \
    CHECK_SCREEN((check), "before pop", #check); \
    screen_mgr_pop(); \
} while (0)

#define EXPECT_LABEL(label, text, effect) EXPECT_STRING(lv_label_get_text(label), text, effect)
#define EXPECT_OPEN(screen, effect) EXPECT_SCREEN(screen_mgr_push(&(screen)), effect)
#define EXPECT_LAYOUT(object, effect) EXPECT_SCREEN(lv_obj_update_layout(object), effect)

static inline void tap_enabled(lv_obj_t *button)
{
    CHECK_THEN(!lv_obj_is_disabled(button), send_click(button));
}

static inline void tap_key(const char *key)
{
    tap_enabled(active_button(key));
}

#endif
