/* SPDX-License-Identifier: MPL-2.0 */
#include "../src/screens/screen_ram_checks.c"
#include "../src/drivers/touch_driver.c"
#include "drivers/fb_driver.h"

#include <assert.h>
#include <stdarg.h>

static printer_state_t observed = {.connected = true, .flow_ack = 10,
                                   .nozzle_temp_cur = 24, .bed_temp_cur = 23};
static int events[2];
static int event_reader;
static FILE *light, *button;
static bool bad_axis;

const printer_state_t *backend_get_state(void) { return &observed; }

int __wrap_open(const char *path, int flags, ...)
{
    if (!strcmp(path, "/dev/input/event0")) {
        assert(flags == (O_RDONLY | O_CLOEXEC | O_NONBLOCK));
        event_reader = dup(events[0]);
        return event_reader;
    }
    assert(flags == (O_RDONLY | O_CLOEXEC));
    if (!strcmp(path, "/sys/class/gpio/deneb-reset/value")) return dup(fileno(button));
    assert(!strcmp(path, "/sys/class/gpio/deneb-backlight/value"));
    return dup(fileno(light));
}

int __wrap_open64(const char *path, int flags, ...) { return __wrap_open(path, flags); }

int __wrap_ioctl(int fd, unsigned long request, ...)
{
    assert(fd == event_reader);
    assert(request == EVIOCGABS(ABS_X) || request == EVIOCGABS(ABS_Y));
    va_list args;
    va_start(args, request);
    struct input_absinfo *axis = va_arg(args, struct input_absinfo *);
    va_end(args);
    *axis = (struct input_absinfo){.maximum = request == EVIOCGABS(ABS_X) ? 239 : 319,
                                   .value = request == EVIOCGABS(ABS_X) ? 20 : 25};
    if (bad_axis) axis->maximum = 0;
    return 0;
}

static void pin(FILE *fp, bool high)
{
    assert(pwrite(fileno(fp), high ? "1\n" : "0\n", 2, 0) == 2);
}

static void tick(void)
{
    lv_tick_inc(20);
    observed.last_update_ms = lv_tick_get();
    lv_timer_handler();
}

static void report(int type, int code, int value)
{
    struct input_event e = {.type = type, .code = code, .value = value};
    assert(write(events[1], &e, sizeof(e)) == sizeof(e));
}

/* Compare against LVGL's own evdev processing with the production driver
 * configuration, including every raw value on each axis and edge clipping. */
static void check_mapping(void)
{
    assert(touch_driver_init() == 0);
    lv_indev_t *pointer = lv_indev_get_next(NULL);
    assert(pointer && lv_indev_get_type(pointer) == LV_INDEV_TYPE_POINTER);
    for (int i = 0; i < 320; i++) {
        int raw_x = i % 240, raw_y = 319 - i;
        report(EV_ABS, ABS_X, raw_x);
        report(EV_ABS, ABS_Y, raw_y);
        report(EV_KEY, BTN_TOUCH, 1);
        report(EV_SYN, SYN_REPORT, 0);
        touch_driver_service_events();
        lv_point_t actual;
        lv_indev_get_point(pointer, &actual);
        int x, y;
        touch_map_point(raw_x, raw_y, &x, &y);
        assert(x == actual.x && y == actual.y);
    }
    report(EV_KEY, BTN_TOUCH, 0);
    report(EV_SYN, SYN_REPORT, 0);
    touch_driver_service_events();
    touch_driver_deinit();
}

static void tap(int i, int shift)
{
    static const int x[] = {25, 294, 160, 25, 294};
    static const int y[] = {25, 25, 120, 214, 214};
    lv_obj_update_layout(view.panel);
    assert(!lv_obj_is_hidden(view.target));
    lv_area_t dot;
    lv_obj_get_coords(lv_obj_get_child(view.target, 0), &dot);
    assert((dot.x1 + dot.x2) / 2 == x[i] && (dot.y1 + dot.y2) / 2 == y[i]);
    report(EV_ABS, ABS_MT_TRACKING_ID, i);
    /* First contact reuses unchanged coordinates from EVIOCGABS. */
    if (i) {
        report(EV_ABS, ABS_X, y[i] - 5);
        report(EV_ABS, ABS_Y, x[i] + shift);
    }
    report(EV_KEY, BTN_TOUCH, 1);
    report(EV_SYN, SYN_REPORT, 0);
    report(EV_ABS, ABS_Y, x[i]);
    report(EV_SYN, SYN_REPORT, 0);
    tick();
    assert(view.check.down && view.check.point == i);
    report(EV_ABS, ABS_MT_TRACKING_ID, -1);
    report(EV_KEY, BTN_TOUCH, 0);
    report(EV_SYN, SYN_REPORT, 0);
    tick();
    assert(!view.check.down && view.check.point == i + 1);
}

static void pass(int shift)
{
    pin(button, true);
    ram_checks_open(NULL);
    tick();
    assert(view.touch_fd == -1 && view.check.step == RAM_LINK);
    observed.flow_ack++;
    tick();
    for (int i = 0; i < 5; ++i) tap(i, i == 2 ? shift : 0);
    assert(view.check.max_dx == shift && view.check.max_dy == 0);
    assert(view.check.misses == (shift > 15));
    assert(!strcmp(lv_label_get_text(view.prompt), "Release reset"));
    for (int i = 0; i < 10; ++i) tick();
    pin(button, false);
    tick();
    assert(!strcmp(lv_label_get_text(view.prompt), "Tap reset briefly"));
    pin(button, true);
    tick();
    lv_tick_inc(120);
    tick();
    assert(view.check.max_gap_ms == 140 && !view.check.armed && !view.check.short_ms);
    assert(!strcmp(lv_label_get_text(view.reading), "Sampling gap - try again"));
    pin(button, false);
    tick();
    pin(button, true);
    for (int i = 0; i < 20; ++i) tick();
    pin(button, false);
    tick();
    tick();
    assert(view.check.short_ms == 400 && view.check.step == RAM_LONG);
    pin(button, true);
    for (int i = 0; i <= 325; ++i) {
        if (i % 50 == 0) observed.flow_ack++;
        tick();
    }
    assert(!strcmp(lv_label_get_text(view.prompt), "Release reset"));
    assert(lv_bar_get_value(view.hold) == 65);
    pin(button, false);
    tick();
    tick();
    assert(view.check.long_ms == 6520 && view.check.step == RAM_VERIFY);
    observed.flow_ack++;
    tick();
    assert(view.check.step == RAM_DONE && !view.timer && view.button_fd < 0 && view.touch_fd < 0);
    assert(!strcmp(lv_label_get_text(view.stage), shift > 15 ? "TOUCH MISSED" : "CHECKS PASSED"));
    ram_checks_close();
}

static void failures(void)
{
    ram_checks_t c = {.step = RAM_SHORT};
    ram_check_reset(&c, false, 20);
    ram_check_reset(&c, true, 40);
    ram_check_reset(&c, false, 180);
    assert(c.step == RAM_SHORT && !c.short_ms);
    c = (ram_checks_t){.step = RAM_LONG, .armed = true, .high = true,
                       .edge = 100, .last_sample = 6590};
    ram_check_reset(&c, false, 6610);
    assert(c.step == RAM_LONG && !c.long_ms);
    c = (ram_checks_t){.step = RAM_TOUCH};
    struct input_event e = {.type = EV_SYN, .code = SYN_DROPPED};
    assert(ram_check_touch(&c, &e));
    e = (struct input_event){.type = EV_ABS, .code = ABS_MT_TRACKING_ID, .value = 1};
    assert(!ram_check_touch(&c, &e));
    e.value++;
    assert(ram_check_touch(&c, &e));

    printer_state_t s = observed;
    c = (ram_checks_t){.ack = s.flow_ack, .started = UINT32_MAX - 100, .last_ack_at = UINT32_MAX - 100};
    s.last_update_ms = 0;
    assert(!ram_check_status(&c, &s, 10));
    assert(ram_check_status(&c, &s, 4900));
    c.last_ack_at = 5000;
    assert(ram_check_status(&c, &s, 5000));
    s.last_update_ms = 5000;
    assert(!ram_check_status(&c, &s, 5000));
    s.manual_state = DENEB_MANUAL_RUNNING;
    assert(ram_check_status(&c, &s, 5000));
    s.manual_state = DENEB_MANUAL_CANCELLING;
    assert(ram_check_status(&c, &s, 5000));
    s.manual_state = DENEB_MANUAL_NONE;
    strcpy(s.current_req, DENEB_PRINT_REQ_MANUAL_HEATING);
    assert(ram_check_status(&c, &s, 5000));
    strcpy(s.current_req, DENEB_PRINT_REQ_MANUAL_STOPPING);
    assert(ram_check_status(&c, &s, 5000));
    s.current_req[0] = 0;
    assert(!ram_check_status(&c, &s, 5000));
    s.has_error = true;
    assert(ram_check_status(&c, &s, 5000));
    s.has_error = false;
    s.bed_temp_set = 50;
    assert(ram_check_status(&c, &s, 5000));
    s.bed_temp_set = 0;
    s.nozzle_temp_missing = true;
    assert(ram_check_status(&c, &s, 5000));
    s.nozzle_temp_missing = false;
    s.flow_ack--;
    assert(ram_check_status(&c, &s, 5000));
    s.flow_ack++;
    c.last_ack_at = s.last_update_ms = 180000;
    assert(ram_check_status(&c, &s, 180000));

    bad_axis = true;
    ram_checks_open(NULL);
    observed.flow_ack++;
    tick();
    assert(!view.timer && !strcmp(lv_label_get_text(view.prompt), "Check touch input"));
    ram_checks_close();
    bad_axis = false;
    pin(light, false);
    ram_checks_open(NULL);
    assert(!view.timer && !strcmp(lv_label_get_text(view.prompt), "Check backlight"));
    ram_checks_close();
    pin(light, true);
    ram_checks_open(NULL);
    view.check.step = RAM_VERIFY;
    pin(button, true);
    observed.flow_ack++;
    tick();
    assert(!view.timer && !strcmp(lv_label_get_text(view.prompt), "Reset pressed again"));
    ram_checks_close();
    pin(button, false);
    ram_checks_open(NULL);
    observed.flow_ack++;
    tick();
    assert(view.touch_fd >= 0);
    lv_obj_send_event(lv_obj_get_child(view.panel, 4), LV_EVENT_CLICKED, NULL);
    assert(!view.panel && !view.timer && view.touch_fd < 0 && view.button_fd < 0);
}

int main(void)
{
    light = tmpfile();
    button = tmpfile();
    assert(light && button && pipe(events) == 0);
    assert(fcntl(events[0], F_SETFL, O_NONBLOCK) == 0);
    pin(light, true);
    lv_init();
    deneb_fonts_init();
    assert(fb_driver_init() == 0);
    pass(15);
    pass(16);
    failures();
    check_mapping();
    fb_driver_deinit();
    lv_deinit();
    fclose(light);
    fclose(button);
    close(events[0]);
    close(events[1]);
    return 0;
}
