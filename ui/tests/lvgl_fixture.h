/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_LVGL_FIXTURE_H
#define DENEB_TEST_LVGL_FIXTURE_H

#include "lvgl.h"
#include <assert.h>
#include <string.h>

static inline void finish_frame(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    assert(area && pixels);
    lv_display_flush_ready(display);
}

/* One 320 x 240 display per fixture. Its buffer must survive the last refresh. */
static inline void setup_test_display(lv_display_t *display, lv_display_flush_cb_t flush)
{
    static uint16_t buffer[320 * 40];
    assert(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
}

/* A hidden page may still have the same text as the active one. */
static inline lv_obj_t *find_label(lv_obj_t *object, const char *text)
{
    if (lv_obj_is_hidden(object))
        return NULL;
    if (lv_obj_check_type(object, &lv_label_class) && !strcmp(lv_label_get_text(object), text))
        return object;
    for (uint32_t i = 0; i < lv_obj_get_child_count(object); i++) {
        lv_obj_t *label = find_label(lv_obj_get_child(object, i), text);
        if (label)
            return label;
    }
    return NULL;
}

static inline lv_obj_t *visible_button(const char *text)
{
    lv_obj_t *label = find_label(lv_screen_active(), text);
    assert(label);
    lv_obj_t *button = lv_obj_get_parent(label);
    assert(lv_obj_check_type(button, &lv_button_class));
    return button;
}

#endif
