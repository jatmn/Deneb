/* SPDX-License-Identifier: MPL-2.0 */
/* Panel reports go through the real touch driver, the pinned LVGL evdev reader
 * and LVGL's release dispatch. Only the device node and the sound player are
 * replaced: a pipe stands in for /dev/input/event0 and submissions are recorded. */
#undef NDEBUG
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "drivers/touch_driver.h"
#include "drivers/touch_sound.h"
#include "lvgl.h"

#include <assert.h>
#include <fcntl.h>
#include <linux/input.h>
#include <string.h>
#include <unistd.h>

enum { WIDTH = 320, HEIGHT = 240, FRAME_MS = 8, MAX_SOUNDS = 8 };

static int device_read = -1, device_write = -1;
static touch_sound_t sounds[MAX_SOUNDS];
static unsigned submitted, starts, stops, clicks, disabled_clicks, row_clicks;

void touch_sound_start(void) { starts++; }
void touch_sound_stop(void) { stops++; }

void touch_sound_submit(touch_sound_t gesture)
{
    assert(submitted < MAX_SOUNDS);
    sounds[submitted++] = gesture;
}

int __wrap_open(const char *path, int flags, ...)
{
    assert(strcmp(path, TOUCH_DEVICE) == 0);
    assert(flags == (O_RDONLY | O_NONBLOCK | O_CLOEXEC));
    assert(device_read >= 0);
    int fd = device_read; /* LVGL's evdev reader owns and closes it. */
    device_read = -1;
    return fd;
}

int __wrap_open64(const char *path, int flags, ...)
{
    return __wrap_open(path, flags);
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}

static void count(lv_event_t *event)
{
    ++*(unsigned *)lv_event_get_user_data(event);
}

static void emit(struct input_event *events, size_t *n, int type, int code, int value)
{
    events[(*n)++] = (struct input_event){.type = type, .code = code, .value = value};
}

/* Write one evdev report in the panel's multitouch layout, then service it as
 * the main loop does when the descriptor is readable. */
static void report(lv_point_t point, bool down, bool first)
{
    int raw_x = point.y + TOUCH_MIN_Y, raw_y = point.x, x, y;
    touch_map_point(raw_x, raw_y, &x, &y);
    assert(x == point.x && y == point.y);

    struct input_event events[8];
    size_t n = 0;
    if (down) {
        if (first) emit(events, &n, EV_ABS, ABS_MT_TRACKING_ID, 1);
        emit(events, &n, EV_ABS, ABS_MT_POSITION_X, raw_x);
        emit(events, &n, EV_ABS, ABS_MT_POSITION_Y, raw_y);
        if (first) emit(events, &n, EV_KEY, BTN_TOUCH, 1);
        emit(events, &n, EV_ABS, ABS_X, raw_x);
        emit(events, &n, EV_ABS, ABS_Y, raw_y);
    } else {
        emit(events, &n, EV_ABS, ABS_MT_TRACKING_ID, -1);
        emit(events, &n, EV_KEY, BTN_TOUCH, 0);
    }
    emit(events, &n, EV_SYN, SYN_REPORT, 0);
    assert(write(device_write, events, n * sizeof(events[0])) == (ssize_t)(n * sizeof(events[0])));
    touch_driver_service_events();
    lv_tick_inc(FRAME_MS);
    lv_timer_handler();
}

static void settle(void)
{
    for (int i = 0; i < 100; i++) {
        lv_tick_inc(FRAME_MS);
        lv_timer_handler();
    }
}

/* Press at from, move to the end point over steps reports, lift, and return
 * what the release submitted. Nothing may be submitted while the finger is down. */
static unsigned gesture(lv_point_t from, lv_point_t to, int steps, touch_sound_t *sound)
{
    submitted = 0;
    report(from, true, true);
    assert(submitted == 0);
    for (int i = 1; i <= steps; i++) {
        lv_point_t at = {from.x + (to.x - from.x) * i / steps, from.y + (to.y - from.y) * i / steps};
        report(at, true, false);
        assert(submitted == 0);
    }
    report(to, false, false);
    unsigned released = submitted;
    if (released && sound) *sound = sounds[0];
    settle();
    assert(submitted == released);
    return released;
}

static lv_obj_t *place(lv_obj_t *obj, int x, int y, int w, int h)
{
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    return obj;
}

int main(void)
{
    int pipe_fds[2];
    assert(pipe2(pipe_fds, O_CLOEXEC | O_NONBLOCK) == 0);
    device_read = pipe_fds[0];
    device_write = pipe_fds[1];

    lv_init();
    lv_display_t *display = lv_display_create(WIDTH, HEIGHT);
    static uint16_t buffer[WIDTH * 40];
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);

    /* Leave no object under empty space: LVGL makes screens and the bottom layer clickable. */
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_clickable(screen, false);
    lv_obj_set_scrollable(screen, false);
    lv_obj_set_clickable(lv_layer_bottom(), false);

    lv_obj_t *button = place(lv_button_create(screen), 10, 10, 80, 40);
    lv_obj_add_event_cb(button, count, LV_EVENT_CLICKED, &clicks);
    lv_obj_t *disabled = place(lv_button_create(screen), 100, 10, 80, 40);
    lv_obj_add_state(disabled, LV_STATE_DISABLED);
    lv_obj_add_event_cb(disabled, count, LV_EVENT_CLICKED, &disabled_clicks);
    lv_obj_t *slider = place(lv_slider_create(screen), 20, 90, 160, 16);
    lv_slider_set_range(slider, 0, 100);
    lv_slider_set_value(slider, 10, LV_ANIM_OFF);

    lv_obj_t *list = place(lv_obj_create(screen), 200, 60, 110, 170);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    for (int i = 0; i < 8; i++) {
        lv_obj_t *row = place(lv_button_create(list), 0, i * 45, 80, 40);
        lv_obj_add_event_cb(row, count, LV_EVENT_CLICKED, &row_clicks);
    }

    assert(touch_driver_init() == 0);
    assert(device_read == -1 && touch_driver_get_fd() == pipe_fds[0]);
    assert(starts == 1);
    lv_refr_now(display);

    touch_sound_t sound = 0;

    /* A tap, including jitter below the scroll limit, plays one tap. */
    assert(gesture((lv_point_t){40, 30}, (lv_point_t){40, 30}, 0, &sound) == 1);
    assert(sound == SOUND_TAP && clicks == 1);
    assert(gesture((lv_point_t){40, 30}, (lv_point_t){44, 33}, 3, &sound) == 1);
    assert(sound == SOUND_TAP && clicks == 2);

    /* Dragging a list row scrolls the list and plays one swipe, not a tap. */
    assert(lv_obj_get_scroll_y(list) == 0);
    assert(gesture((lv_point_t){240, 200}, (lv_point_t){240, 110}, 9, &sound) == 1);
    assert(sound == SOUND_SWIPE);
    assert(lv_obj_get_scroll_y(list) > 0 && row_clicks == 0);

    /* Dragging the slider moves it and plays one slider sound. */
    assert(gesture((lv_point_t){40, 98}, (lv_point_t){150, 98}, 10, &sound) == 1);
    assert(sound == SOUND_SLIDER && lv_slider_get_value(slider) > 50);

    /* A disabled target and empty space submit nothing, tapped or dragged. */
    assert(gesture((lv_point_t){140, 30}, (lv_point_t){140, 30}, 0, NULL) == 0);
    assert(gesture((lv_point_t){140, 30}, (lv_point_t){20, 30}, 6, NULL) == 0);
    assert(disabled_clicks == 0 && clicks == 2);
    assert(gesture((lv_point_t){60, 200}, (lv_point_t){60, 200}, 0, NULL) == 0);
    assert(gesture((lv_point_t){60, 200}, (lv_point_t){60, 140}, 6, NULL) == 0);

    touch_driver_deinit();
    assert(stops == 1 && touch_driver_get_fd() == -1);
    close(device_write);
    lv_deinit();
    return 0;
}
