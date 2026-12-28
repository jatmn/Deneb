/* SPDX-License-Identifier: MPL-2.0 */
#include "../../common/tests/fixture_host.h"
#include "../src/screens/screen_ram_checks.c"
/* Included for the built-in table: every check.* line is measured below. */
#include "../src/locale.c"
#include "../src/drivers/touch_driver.c"
#include "drivers/fb_driver.h"

static printer_state_t observed = {.connected = true, .flow_ack = 10,
                                   .nozzle_temp_cur = 24, .bed_temp_cur = 23};
static int events[2];
static int event_reader;
static FILE *light, *button;
static bool bad_axis;

const printer_state_t *backend_get_state(void) { return &observed; }

int __real_open(const char *path, int flags, ...);

int __wrap_open(const char *path, int flags, ...)
{
    /* The catalog directory, when a test changes the language. */
    if (flags & O_DIRECTORY) return __real_open(path, flags);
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
        EXPECT_AFTER(touch_map_point(raw_x, raw_y, &x, &y), x == actual.x && y == actual.y);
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
    EXPECT_AFTER(lv_obj_update_layout(view.panel), !lv_obj_is_hidden(view.target));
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
    EXPECT_AFTER(tick(), view.check.down && view.check.point == i);
    report(EV_ABS, ABS_MT_TRACKING_ID, -1);
    report(EV_KEY, BTN_TOUCH, 0);
    report(EV_SYN, SYN_REPORT, 0);
    EXPECT_AFTER(tick(), !view.check.down && view.check.point == i + 1);
}

static void pass(int shift)
{
    pin(button, true);
    ram_checks_open(NULL);
    EXPECT_AFTER(tick(), view.touch_fd == -1 && view.check.step == RAM_LINK);
    observed.flow_ack++;
    EXPECT_AFTER(tick(), !strcmp(lv_label_get_text(view.stage), "TOUCH     1 / 5"));
    assert(!strcmp(lv_label_get_text(view.prompt), "Tap the gold dot"));
    for (int i = 0; i < 5; ++i) tap(i, i == 2 ? shift : 0);
    assert(view.check.max_dx == shift && view.check.max_dy == 0);
    assert(view.check.misses == (shift > 15));
    assert(!strcmp(lv_label_get_text(view.prompt), "Release reset"));
    for (int i = 0; i < 10; ++i) tick();
    pin(button, false);
    EXPECT_AFTER(tick(), !strcmp(lv_label_get_text(view.prompt), "Tap reset briefly"));
    assert(!strcmp(lv_label_get_text(view.stage), "RESET     1 / 2"));
    assert(!strcmp(lv_label_get_text(view.detail), "Use the physical button"));
    pin(button, true);
    tick();
    lv_tick_inc(120);
    EXPECT_AFTER(tick(), view.check.max_gap_ms == 140 && !view.check.armed && !view.check.short_ms);
    assert(!strcmp(lv_label_get_text(view.reading), "Sampling gap - try again"));
    pin(button, false);
    tick();
    pin(button, true);
    for (int i = 0; i < 20; ++i) tick();
    pin(button, false);
    tick();
    EXPECT_AFTER(tick(), view.check.short_ms == 400 && view.check.step == RAM_LONG);
    assert(!strcmp(lv_label_get_text(view.stage), "RESET     2 / 2"));
    assert(!strcmp(lv_label_get_text(view.reading), "Tap   400 ms"));
    pin(button, true);
    for (int i = 0; i <= 325; ++i) {
        if (i % 50 == 0) observed.flow_ack++;
        tick();
    }
    assert(!strcmp(lv_label_get_text(view.prompt), "Release reset"));
    assert(!strcmp(lv_label_get_text(view.reading), "Held   6.5 s"));
    assert(lv_bar_get_value(view.hold) == 65);
    pin(button, false);
    tick();
    EXPECT_AFTER(tick(), view.check.long_ms == 6520 && view.check.step == RAM_VERIFY);
    observed.flow_ack++;
    EXPECT_AFTER(tick(), view.check.step == RAM_DONE && !view.timer && view.button_fd < 0 && view.touch_fd < 0);
    assert(!strcmp(lv_label_get_text(view.stage), shift > 15 ? "TOUCH MISSED" : "CHECKS PASSED"));
    assert(!strcmp(lv_label_get_text(view.prompt), shift > 15 ? "Touch   4 / 5   within 15 px" :
                                                               "Touch   5 / 5   within 15 px"));
    assert(!strcmp(lv_label_get_text(view.reading), "Reset   400 ms   /   6520 ms"));
    const char *summary = lv_label_get_text(view.detail);
    assert(!strncmp(summary, "Link OK    |    ", 16) && strstr(summary, " MiB available"));
    ram_checks_close();
}

static bool listed(const char *const *keys, size_t count, const char *key)
{
    for (size_t i = 0; i < count; ++i)
        if (!strcmp(keys[i], key)) return true;
    return false;
}

/* The lines are single and centred, so a long translation would run off the
 * 320 px panel. Measure every check.* text in every language with its font
 * and the longest numbers a run can show, and the Home row that opens the
 * checks: a notice beside the 115 px Run checks button in a 308 px row. The
 * Temperature page has one such line too, as wide as its cards. */
static void check_widths(void)
{
    static const char *const languages[] = {"en", "nl", "de", "fr", "zh-Hans", "en-pirate", "en-1337"};
    static const char *const stage[] = {"check.stopped", "check.passed", "check.missed",
        "check.controller", "check.touch_stage_fmt", "check.reset_stage_fmt"};
    static const char *const detail[] = {"check.retry", "check.summary_fmt", "check.lift",
        "check.leave_reset", "check.button", "check.hold_time", "check.idle", "check.back"};
    static const char *const notice[] = {"preview.home", "preview.status_only"};
    lv_obj_t *label = lv_label_create(lv_screen_active());
    int measured = 0;
    for (size_t i = 0; i < sizeof(languages) / sizeof(*languages); ++i) {
        EXPECT_RESULT(locale_set(languages[i]), 0, !strcmp(languages[i], "en") || catalog);
        for (int j = 0; j < EN_DEFAULT_COUNT; ++j) {
            const char *key = en_defaults[j].key;
            const lv_font_t *font = &deneb_font_16;
            int room = 320;
            if (listed(notice, sizeof(notice) / sizeof(*notice), key)) {
                font = &deneb_font_12;
                room = 308 - 115;
            } else if (!strcmp(key, "preview.run_checks")) {
                font = &deneb_font_14;
                room = 115 - 12;
            } else if (!strcmp(key, "temp.auto_off")) {
                font = &deneb_font_12;
                room = 304;
            } else if (strncmp(key, "check.", 6)) {
                continue;
            } else if (listed(stage, sizeof(stage) / sizeof(*stage), key)) {
                font = &deneb_font_12;
            } else if (listed(detail, sizeof(detail) / sizeof(*detail), key)) {
                font = &deneb_font_14;
                /* Back to status sits in a 146 px button with 6 px padding. */
                if (!strcmp(key, "check.back")) room = 146 - 12;
            }
            char value[192];
            /* Tap counts have one digit. A time can use all 180 seconds of a run.
             * A line without two numbers reports the unused values. The text is complete. */
            const char *number = strstr(key, "touch_s") || strstr(key, "_stage") ? "5" : "180000";
            locale_format_ss(value, sizeof(value), key, number, number);
            lv_obj_set_style_text_font(label, font, 0);
            lv_label_set_text(label, value);
            lv_obj_update_layout(label);
            if (lv_obj_get_width(label) > room)
                fprintf(stderr, "%s %s: %d px of %d\n", languages[i], key,
                        (int)lv_obj_get_width(label), room);
            assert(lv_obj_get_width(label) <= room);
            measured++;
        }
    }
    assert(measured == 7 * (44 + 4));
    lv_obj_delete(label);
}

/* The screen follows the chosen language. The log line keeps the English text. */
static void translated(void)
{
    assert(!locale_set("de"));
    pin(light, false);
    int saved = dup(STDERR_FILENO);
    FILE *log = tmpfile();
    assert(saved >= 0 && log && dup2(fileno(log), STDERR_FILENO) >= 0);
    ram_checks_open(NULL);
    assert(dup2(saved, STDERR_FILENO) >= 0 && !close(saved));
    char line[256] = "";
    EXPECT_AFTER(rewind(log), fgets(line, sizeof(line), log));
    assert(!fclose(log));
    assert(strstr(line, "ram-check result=Check backlight released=0 "));
    assert(!view.timer && !strcmp(lv_label_get_text(view.stage), "PRÜFUNG GESTOPPT"));
    assert(!strcmp(lv_label_get_text(view.prompt), "Hintergrundlicht prüfen"));
    assert(!strcmp(lv_label_get_text(view.detail), "Vor neuem Versuch zurück zum Status"));
    lv_obj_t *back = lv_obj_get_child(view.panel, 4);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(back, 0)), "Zum Status"));
    ram_checks_close();
    pin(light, true);
    pin(button, true);
    EXPECT_AFTER(ram_checks_open(NULL), view.timer && !strcmp(lv_label_get_text(view.stage), "CONTROLLER"));
    assert(!strcmp(lv_label_get_text(view.prompt), "Live-Meldungen werden geprüft"));
    assert(!strcmp(lv_label_get_text(view.detail), "Drucker im Leerlauf lassen"));
    observed.flow_ack++;
    EXPECT_AFTER(tick(), !strcmp(lv_label_get_text(view.stage), "BERÜHRUNG     1 / 5"));
    assert(!strcmp(lv_label_get_text(view.prompt), "Goldenen Punkt antippen"));
    ram_checks_close();
    pin(button, false);
    assert(!locale_set("en"));
}

static void failures(void)
{
    ram_checks_t c = {.step = RAM_SHORT};
    ram_check_reset(&c, false, 20);
    ram_check_reset(&c, true, 40);
    EXPECT_AFTER(ram_check_reset(&c, false, 180), c.step == RAM_SHORT && !c.short_ms);
    c = (ram_checks_t){.step = RAM_LONG, .armed = true, .high = true,
                       .edge = 100, .last_sample = 6590};
    EXPECT_AFTER(ram_check_reset(&c, false, 6610), c.step == RAM_LONG && !c.long_ms);
    c = (ram_checks_t){.step = RAM_TOUCH};
    struct input_event e = {.type = EV_SYN, .code = SYN_DROPPED};
    assert(ram_check_touch(&c, &e));
    e = (struct input_event){.type = EV_ABS, .code = ABS_MT_TRACKING_ID, .value = 1};
    assert(!ram_check_touch(&c, &e));
    e.value++;
    assert(ram_check_touch(&c, &e));

    printer_state_t s = observed;
    c = (ram_checks_t){.ack = s.flow_ack, .started = UINT32_MAX - 100, .last_ack_at = UINT32_MAX - 100};
    EXPECT_AFTER(s.last_update_ms = 0, !ram_check_status(&c, &s, 10));
    assert(ram_check_status(&c, &s, 4900));
    EXPECT_AFTER(c.last_ack_at = 5000, ram_check_status(&c, &s, 5000));
    EXPECT_AFTER(s.last_update_ms = 5000, !ram_check_status(&c, &s, 5000));
    EXPECT_AFTER(s.manual_state = DENEB_MANUAL_RUNNING, ram_check_status(&c, &s, 5000));
    EXPECT_AFTER(s.manual_state = DENEB_MANUAL_CANCELLING, ram_check_status(&c, &s, 5000));
    s.manual_state = DENEB_MANUAL_NONE;
    EXPECT_AFTER(strcpy(s.current_req, DENEB_PRINT_REQ_MANUAL_HEATING), ram_check_status(&c, &s, 5000));
    EXPECT_AFTER(strcpy(s.current_req, DENEB_PRINT_REQ_MANUAL_STOPPING), ram_check_status(&c, &s, 5000));
    EXPECT_AFTER(s.current_req[0] = 0, !ram_check_status(&c, &s, 5000));
    EXPECT_AFTER(s.has_error = true, ram_check_status(&c, &s, 5000));
    s.has_error = false;
    EXPECT_AFTER(s.bed_temp_set = 50, ram_check_status(&c, &s, 5000));
    s.bed_temp_set = 0;
    EXPECT_AFTER(s.nozzle_temp_missing = true, ram_check_status(&c, &s, 5000));
    s.nozzle_temp_missing = false;
    s.flow_ack--;
    assert(ram_check_status(&c, &s, 5000));
    s.flow_ack++;
    c.last_ack_at = s.last_update_ms = 180000;
    assert(ram_check_status(&c, &s, 180000));

    bad_axis = true;
    ram_checks_open(NULL);
    observed.flow_ack++;
    EXPECT_AFTER(tick(), !view.timer && !strcmp(lv_label_get_text(view.prompt), "Check touch input"));
    ram_checks_close();
    bad_axis = false;
    pin(light, false);
    EXPECT_AFTER(ram_checks_open(NULL), !view.timer && !strcmp(lv_label_get_text(view.prompt), "Check backlight"));
    ram_checks_close();
    pin(light, true);
    ram_checks_open(NULL);
    view.check.step = RAM_VERIFY;
    pin(button, true);
    observed.flow_ack++;
    EXPECT_AFTER(tick(), !view.timer && !strcmp(lv_label_get_text(view.prompt), "Reset pressed again"));
    ram_checks_close();
    pin(button, false);
    ram_checks_open(NULL);
    observed.flow_ack++;
    EXPECT_AFTER(tick(), view.touch_fd >= 0);
    lv_obj_send_event(lv_obj_get_child(view.panel, 4), LV_EVENT_CLICKED, NULL);
    assert(!view.panel && !view.timer && view.touch_fd < 0 && view.button_fd < 0);
}

int main(int argc, char **argv)
{
    /* Before any language is loaded a key is shown as it is, as on the other screens. */
    const char unloaded[] = "check.reports";
    assert(locale_get(unloaded) == unloaded);
    assert(argc == 2 && !chdir(argv[1]) && !locale_init("en"));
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
    translated();
    check_widths();
    check_mapping();
    locale_deinit();
    fb_driver_deinit();
    lv_deinit();
    fclose(light);
    fclose(button);
    close(events[0]);
    close(events[1]);
    return 0;
}
