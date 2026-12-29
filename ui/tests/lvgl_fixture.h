/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_LVGL_FIXTURE_H
#define DENEB_TEST_LVGL_FIXTURE_H

#include "../../common/tests/fixture_host.h"
#include "app_fonts.h"
#include "locale.h"
#include "lvgl.h"
#include "screen_mgr.h"
#include "drivers/fb_driver.h"

static const char *const panel_catalogs[] = {"en", "de", "fr", "nl", "zh-Hans", "en-pirate", "en-1337"};

/* Look up the container once. Diagnose an absent parent before asking
 * LVGL to find any of its children. */
#define WITH_WIDGET(parent, find, widget, index) \
    FIXTURE_RESULT(lv_obj_t *parent, find, parent); \
    FIXTURE_RESULT(lv_obj_t *widget, lv_obj_get_child(parent, index), widget)
#define WIDGET_PAIR(parent, first, a, second, b) \
    lv_obj_t *const first##_parent = (parent); \
    lv_obj_t *first = child_at(first##_parent, a); \
    lv_obj_t *second = child_at(first##_parent, b)

/* Optional searches can return NULL. Check required positions before
 * measuring a widget or interpreting a disabled state. */
FIXTURE_MEASUREMENT(inline lv_obj_t *child_at(lv_obj_t *parent, int32_t index),
    lv_obj_t *child = parent ? lv_obj_get_child(parent, index) : NULL,
    FAIL_FIXTURE_IF(!child, "missing child %d of %p\n", (int)index, (void *)parent),
    child)

FIXTURE_PROBE(inline lv_obj_t *row_item(lv_obj_t *page, int32_t row, int32_t index),
    child_at(child_at(page, row), index))

FIXTURE_PROBE(inline lv_obj_t *front_page(void), child_at(lv_screen_active(), -1))

FIXTURE_READING(inline lv_obj_t *caption_of(lv_obj_t *control),
    lv_obj_t *label = child_at(control, 0),
    FIXTURE_REPLY(lv_obj_check_type(label, &lv_label_class), label))

static inline lv_obj_t *fitted_caption(lv_obj_t *button)
{
    FIXTURE_RESULT(lv_obj_t *caption, caption_of(button), lv_obj_get_width(caption) <= lv_obj_get_content_width(button));
    return FIXTURE_REPLY(lv_obj_get_height(caption) <= lv_obj_get_content_height(button), caption);
}

/* LVGL clamps out-of-range input. Deliver the change only for the exact
 * value requested, before a handler has a chance to change the control. */
FIXTURE_SEQUENCE(inline void move_slider(lv_obj_t *slider, int32_t value),
    slider && lv_obj_check_type(slider, &lv_slider_class),
    lv_slider_set_value(slider, value, LV_ANIM_OFF),
    CHECK_THEN(lv_slider_get_value(slider) == value, lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, NULL)))

FIXTURE_READING(inline lv_obj_t *laid_out(lv_obj_t *widget),
    CHECK_THEN(widget, lv_obj_update_layout(widget)),
    widget)

FIXTURE_PROBE(inline lv_obj_t *layout_page(void), laid_out(front_page()))

FIXTURE_SEQUENCE(inline void init_graphics(void), !lv_is_initialized(),
    lv_init(),
    deneb_fonts_init())

FIXTURE_READING(inline lv_display_t *create_panel(void), init_graphics(), lv_display_create(320, 240))

FIXTURE_ACTION(inline void start_framebuffer(void), !lv_is_initialized(),
    EXPECT_AFTER(init_graphics(), !fb_driver_init()))

FIXTURE_SEQUENCE(inline void stop_framebuffer(void), lv_is_initialized(),
    fb_driver_deinit(),
    lv_deinit())

FIXTURE_PROBE(inline lv_obj_t *empty_page(void), lv_obj_create(lv_screen_active()))

FIXTURE_SEQUENCE(inline void open_test_screen(const screen_ops_t *root), root,
    screen_mgr_init(),
    screen_mgr_push(root))

FIXTURE_SEQUENCE(inline void destroy_page(const screen_ops_t *screen, lv_obj_t *page),
    screen && screen->destroy && page,
    screen->destroy(),
    lv_obj_delete(page))

FIXTURE_SEQUENCE(inline void stop_graphics(void), lv_is_initialized(),
    locale_deinit(),
    lv_deinit())

FIXTURE_SEQUENCE(inline void close_panel(lv_display_t *display), display,
    lv_display_delete(display),
    stop_graphics())

FIXTURE_MEASUREMENT(inline int32_t text_width(const char *text, const lv_font_t *font),
    lv_point_t size,
    lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE),
    FIXTURE_REPLY(size.x > 0 && size.y > 0, size.x))

FIXTURE_MEASUREMENT(inline lv_area_t widget_bounds(const lv_obj_t *widget),
    lv_area_t box,
    lv_obj_get_coords(widget, &box),
    box)

static inline lv_area_t panel_bounds(const lv_obj_t *widget, int32_t top)
{
    lv_area_t box = widget_bounds(widget);
    return FIXTURE_REPLY(box.x1 >= 0 && box.x2 < 320 && box.y1 >= top && box.y2 < 240, box);
}

FIXTURE_PROBE(inline bool showing(const char *name), !strcmp(screen_mgr_current_name(), name))

FIXTURE_PROBE(inline bool label_reads(lv_obj_t *label, const char *text),
    !strcmp(lv_label_get_text(label), text))

FIXTURE_SEQUENCE(inline void assert_label(lv_obj_t *label, const char *text), label && text,
    const char *actual = lv_label_get_text(label),
    FAIL_FIXTURE_IF(strcmp(actual, text), "Expected %s, got %s\n", text, actual))

FIXTURE_ACTION(inline void finish_frame(lv_display_t *display, const lv_area_t *area, uint8_t *pixels), display,
    CHECK_THEN(area && pixels, lv_display_flush_ready(display)))

FIXTURE_SEQUENCE(inline void advance_ui(uint32_t ms), lv_display_get_default(),
    lv_tick_inc(ms),
    lv_timer_handler())

/* A held worker must reach the intended operation before the panel acts.
 * A second worker cannot satisfy the same request or pass it unnoticed. */
enum { WORK_FREE, WORK_REQUESTED, WORK_PAUSED };
FIXTURE_SEQUENCE(inline void pause_if_requested(atomic_int *state), state,
    int expected = WORK_REQUESTED,
    if (atomic_compare_exchange_strong(state, &expected, WORK_PAUSED))
        SLEEP_WHILE(*state == WORK_PAUSED, 1000);
    else
        assert(expected == WORK_FREE))

/* Poll a screen owner after giving its worker a millisecond to run. */
FIXTURE_SEQUENCE(inline void poll_screen_worker(void (*refresh)(void)), refresh,
    usleep(1000),
    refresh())

/* On timer-driven pages, worker scheduling and the LVGL clock are independent. */
FIXTURE_SEQUENCE(inline void tick_after_worker(unsigned delay_us, int frames, uint32_t elapsed_ms), frames > 0,
    usleep(delay_us),
    RUN_STEPS(frames, advance_ui(elapsed_ms)))

/* One 320 x 240 display per fixture. Its buffer must survive the last refresh. */
static inline lv_display_t *setup_test_display(lv_display_t *display, lv_display_flush_cb_t flush)
{
    static uint16_t buffer[320 * 40];
    CHECK_THEN(display, lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565));
    lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    return display;
}

/* A hidden page may still have the same text as the active one. Only
 * searches of the complete widget tree include hidden descendants. */
static inline lv_obj_t *find_widget(lv_obj_t *object, const lv_obj_class_t *type,
                                    const char *text, bool visible_only)
{
    if (visible_only && lv_obj_is_hidden(object))
        return NULL;
    if (lv_obj_check_type(object, type)) {
        /* A subtree without the label cannot contain a matching button either. */
        if (type != &lv_label_class)
            return (!text || find_widget(object, &lv_label_class, text, visible_only)) ? object : NULL;
        if (label_reads(object, text))
            return object;
    }
    for (uint32_t i = 0, n = lv_obj_get_child_count(object); i < n; i++) {
        lv_obj_t *found = find_widget(lv_obj_get_child(object, i), type, text, visible_only);
        if (found)
            return found;
    }
    return NULL;
}

FIXTURE_PROBE(inline bool has_text(lv_obj_t *object, const char *text),
    find_widget(object, &lv_label_class, text, false) != NULL)

FIXTURE_PROBE(inline lv_obj_t *find_label(lv_obj_t *object, const char *text),
    find_widget(object, &lv_label_class, text, true))

FIXTURE_PROBE(inline lv_obj_t *visible_label(const char *text), find_label(lv_screen_active(), text))

FIXTURE_PROBE(inline lv_obj_t *active_label(const char *key), visible_label(locale_get(key)))

FIXTURE_PROBE(inline bool shows_key(const char *key), active_label(key) != NULL)

FIXTURE_MEASUREMENT(inline lv_obj_t *require_label(lv_obj_t *root, const char *text),
    lv_obj_t *label = root && text ? find_label(root, text) : NULL,
    FAIL_FIXTURE_IF(!label, "missing label %s under %p\n", text ? text : "(null)", (void *)root), label)

FIXTURE_PROBE(inline lv_obj_t *require_visible(const char *text), require_label(lv_screen_active(), text))

FIXTURE_READING(inline lv_obj_t *button_parent(lv_obj_t *label),
    lv_obj_t *button = lv_obj_get_parent(label),
    FIXTURE_REPLY(button && lv_obj_check_type(button, &lv_button_class), button))

FIXTURE_PROBE(inline lv_obj_t *visible_button(const char *text), button_parent(require_visible(text)))

FIXTURE_PROBE(inline lv_obj_t *active_button(const char *key), visible_button(locale_get(key)))

FIXTURE_PROBE(inline bool key_disabled(const char *key), lv_obj_is_disabled(active_button(key)))

/* Some refusal tests deliberately send clicks to disabled controls. A handler
 * can replace the screen, so never inspect the target after delivery. */
FIXTURE_ACTION(inline void send_click(lv_obj_t *target), target,
    lv_obj_send_event(target, LV_EVENT_CLICKED, NULL))

#define EXPECT_CLICK(target, effect) EXPECT_AFTER(send_click(target), effect)

/* Report the injected value together with the button that consumed it. */
#define EXPECT_CLICK_WITH(target, field, value, effect) \
    EXPECT_AFTER(INPUT_STEP(field, value, send_click(target)), effect)

/* A render or navigation step can replace every widget on the page.
 * Diagnose the resulting stack without keeping pointers to the old page. */
FIXTURE_READING(inline const char *diagnostic_page(void),
    const char *name = screen_mgr_current_name(),
    name ? name : "(unnamed)")

#define CHECK_SCREEN(condition, when, expected) \
    FAIL_FIXTURE_IF(!(condition), "%s on screen %s (depth %d), expected %s\n", \
                    when, diagnostic_page(), screen_mgr_depth(), expected)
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

/* A refresh can replace the labels. Resolve the fields after the action
 * and read them in order, with no intervening refresh. */
typedef struct { lv_obj_t *label; const char *text; } panel_field_t;
#define CHECK_FRAME(...) do { \
    const __auto_type frame_ = &((const panel_field_t[]){__VA_ARGS__}); \
    RUN_TABLE(i_, *frame_, assert_label((*frame_)[i_].label, (*frame_)[i_].text)); \
} while (0)
#define EXPECT_FRAME(action, ...) do { \
    action; \
    CHECK_FRAME(__VA_ARGS__); \
} while (0)

#define EXPECT_LABEL(label, text, effect) EXPECT_STRING(lv_label_get_text(label), text, effect)
#define EXPECT_OPEN(screen, effect) EXPECT_SCREEN(screen_mgr_push(&(screen)), effect)
#define EXPECT_LAYOUT(object, effect) EXPECT_SCREEN(lv_obj_update_layout(object), effect)

/* Both mismatch pages share this comparison. Only network jobs look up
 * the installed material on a worker. USB reviews must already know it. */
static inline void conflict_row(const char *type, const char *loaded, const char *target, void (*poll)(void))
{
    lv_obj_t *line = lv_obj_get_parent(require_visible(type));
    WIDGET_PAIR(line, left, 1, right, 2);
    if (poll)
        STEP_WHILE(3000, !label_reads(left, loaded),
                   EXPECT_AFTER(poll(), lv_obj_get_parent(require_visible(type)) == line && child_at(line, 1) == left));
    EXPECT_AFTER(lv_obj_update_layout(line), lv_obj_get_parent(require_visible(type)) == line);
    assert(child_at(line, 1) == left && child_at(line, 2) == right);
    EXPECT_LABEL(left, loaded, label_reads(right, target));
    assert(lv_obj_get_x(left) == lv_obj_get_x(require_visible("Installed")));
    assert(lv_obj_get_x(right) == lv_obj_get_x(require_visible("File requires")));
}

FIXTURE_ACTION(inline void tap_enabled(lv_obj_t *button), button && !lv_obj_is_disabled(button), send_click(button))

FIXTURE_ACTION(inline void tap_key(const char *key), key, tap_enabled(active_button(key)))

#endif
