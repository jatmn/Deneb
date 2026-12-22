/* SPDX-License-Identifier: MPL-2.0 */
/* Read-only checks for the status-only RAM image. */
#include "screen_ram_checks.h"
#include "ram_checks.h"
#include "locale.h"
#include "drivers/touch_driver.h"
#include "ui_theme.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static struct {
    ram_checks_t check;
    int touch_fd, button_fd;
    unsigned available_kib;
    lv_obj_t *panel, *stage, *prompt, *detail, *reading, *target, *hold;
    lv_timer_t *timer;
} view;

static int read_pin(int fd)
{
    char data[3];
    if (lseek(fd, 0, SEEK_SET) != 0 || read(fd, data, sizeof(data)) != 2 ||
        data[1] != '\n' || (data[0] != '0' && data[0] != '1'))
        return -1;
    return data[0] - '0';
}

static unsigned available_memory(void)
{
    FILE *fp = fopen("/proc/meminfo", "r");
    if (!fp) return 0;
    char line[128];
    unsigned kib = 0;
    while (fgets(line, sizeof(line), fp))
        if (sscanf(line, "MemAvailable: %u kB", &kib) == 1) break;
    fclose(fp);
    return kib;
}

static const char *open_inputs(void)
{
    view.available_kib = available_memory();
    if (!view.available_kib) return "check.memory";
    int light = open("/sys/class/gpio/deneb-backlight/value", O_RDONLY | O_CLOEXEC);
    if (light < 0) return "check.backlight_missing";
    int on = read_pin(light);
    close(light);
    if (on != 1) return "check.backlight";
    view.button_fd = open("/sys/class/gpio/deneb-reset/value", O_RDONLY | O_CLOEXEC);
    if (view.button_fd < 0 || read_pin(view.button_fd) < 0) return "check.reset_missing";

    return NULL;
}

static const char *open_touch(void)
{
    /* Start with a fresh queue after the link check. Never grab the device from LVGL. */
    int fd = open(TOUCH_DEVICE, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    view.touch_fd = fd;
    struct input_absinfo x, y;
    if (fd < 0 || ioctl(fd, EVIOCGABS(ABS_X), &x) || ioctl(fd, EVIOCGABS(ABS_Y), &y) ||
        x.minimum != 0 || x.maximum != TOUCH_RAW_MAX_X ||
        y.minimum != 0 || y.maximum != TOUCH_RAW_MAX_Y)
        return "check.touch_input";
    view.check.x = x.value;
    view.check.y = y.value;
    return NULL;
}

static const char *read_touch(void)
{
    struct input_event events[64];
    ssize_t n = read(view.touch_fd, events, sizeof(events));
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return NULL;
    if (n <= 0 || (size_t)n % sizeof(*events)) return "check.touch_read";
    int point = view.check.point;
    for (size_t i = 0; i < (size_t)n / sizeof(*events); ++i) {
        const char *error = ram_check_touch(&view.check, &events[i]);
        if (error) return error;
        if (view.check.point != point && view.check.down)
            return "check.touch_wait";
    }
    return NULL;
}

static void stop_sampling(void)
{
    if (view.timer) lv_timer_delete(view.timer);
    view.timer = NULL;
    if (view.touch_fd >= 0) close(view.touch_fd);
    if (view.button_fd >= 0) close(view.button_fd);
    view.touch_fd = view.button_fd = -1;
}

void ram_checks_close(void)
{
    if (!view.panel) return;
    stop_sampling();
    lv_obj_delete(view.panel);
    view.panel = NULL;
}

static void leave(lv_event_t *event)
{
    (void)event;
    ram_checks_close();
}

static void text(lv_obj_t *label, const char *value)
{
    if (strcmp(lv_label_get_text(label), value))
        lv_label_set_text(label, value);
}

static void show(lv_obj_t *label, const char *key)
{
    text(label, locale_get(key));
}

/* Put one or two numbers into the %s placeholders of a translated line. */
static void numbers(lv_obj_t *label, const char *key, int count, unsigned first, unsigned second)
{
    char a[12], b[12], value[192];
    snprintf(a, sizeof(a), "%u", first);
    snprintf(b, sizeof(b), "%u", second);
    if (count == 2)
        locale_format_ss(value, sizeof(value), key, a, b);
    else
        locale_format_s(value, sizeof(value), key, a);
    text(label, value);
}

/* error is a locale key. The log keeps the built-in English text. */
static void finish(const char *error)
{
    ram_checks_t *c = &view.check;
    stop_sampling();
    lv_obj_set_hidden(view.target, true);
    lv_obj_set_hidden(view.hold, true);
    bool pass = !error && !c->misses;
    show(view.stage, error ? "check.stopped" : pass ? "check.passed" : "check.missed");
    lv_obj_set_style_text_color(view.stage, lv_color_hex(pass ? UI_COLOR_OK : UI_COLOR_WARN), 0);
    if (error) {
        show(view.prompt, error);
        text(view.reading, "");
        show(view.detail, "check.retry");
    } else {
        numbers(view.prompt, "check.touch_score_fmt", 2, RAM_POINTS - c->misses, RAM_POINTS);
        numbers(view.reading, "check.reset_times_fmt", 2, c->short_ms, c->long_ms);
        numbers(view.detail, "check.summary_fmt", 1, view.available_kib / 1024, 0);
    }
    fprintf(stderr, "ram-check result=%s released=%d misses=%d max_dx=%d max_dy=%d "
            "short_ms=%u long_ms=%u ack=%d updates=%d max_gap_ms=%u\n",
            error ? locale_english(error) : pass ? "pass" : "touch-miss", c->point, c->misses,
            c->max_dx, c->max_dy, (unsigned)c->short_ms, (unsigned)c->long_ms,
            c->ack, c->updates, (unsigned)c->max_gap_ms);
}

static void refresh(lv_timer_t *timer)
{
    (void)timer;
    ram_checks_t *c = &view.check;
    uint32_t now = lv_tick_get();
    /* Include the sample on the tick that receives the final acknowledgement. */
    if (c->step == RAM_VERIFY) {
        int high = read_pin(view.button_fd);
        if (high != 0) {
            finish(high < 0 ? "check.reset_read" : "check.reset_again");
            return;
        }
    }
    const char *error = ram_check_status(c, backend_get_state(), now);
    if (error || c->step == RAM_DONE) {
        finish(error);
        return;
    }
    if (c->step == RAM_LINK) return;
    if (c->step == RAM_TOUCH) {
        int previous = c->point;
        error = view.touch_fd < 0 ? open_touch() : read_touch();
        if (error) {
            finish(error);
            return;
        }
        if (c->step == RAM_TOUCH) {
            if (previous != c->point || lv_obj_is_hidden(view.target)) {
                numbers(view.stage, "check.touch_stage_fmt", 2, c->point + 1, RAM_POINTS);
                show(view.prompt, "check.tap_dot");
                show(view.detail, "check.lift");
                lv_obj_set_pos(view.target, ram_targets[c->point][0] - 18,
                               ram_targets[c->point][1] - 18);
                lv_obj_set_hidden(view.target, false);
            }
            return;
        }
        lv_obj_set_hidden(view.target, true);
        close(view.touch_fd);
        view.touch_fd = -1;
    }
    if (c->step == RAM_VERIFY) return;
    int high = read_pin(view.button_fd);
    if (high < 0) {
        finish("check.reset_read");
        return;
    }
    ram_check_reset(c, high, now);
    if (c->step == RAM_VERIFY) {
        lv_obj_set_hidden(view.hold, true);
        show(view.stage, "check.controller");
        show(view.prompt, "check.reports");
        text(view.reading, "");
        show(view.detail, "check.leave_reset");
        return;
    }
    bool brief = c->step == RAM_SHORT;
    uint32_t held = now - c->edge;
    lv_obj_set_hidden(view.hold, brief);
    if (!brief)
        lv_bar_set_value(view.hold, c->high ? (int)(held / 100) : 0, LV_ANIM_OFF);
    numbers(view.stage, "check.reset_stage_fmt", 2, brief ? 1 : 2, 2);
    if ((!c->armed && high) || (c->high && (brief || held >= RAM_HOLD_MS))) {
        show(view.prompt, "check.release");
    } else {
        show(view.prompt, brief ? "check.tap_reset" : "check.hold_reset");
    }
    if (c->interrupted)
        show(view.reading, "check.gap");
    else if (c->high)
        numbers(view.reading, "check.held_fmt", 2, held / 1000, held / 100 % 10);
    else if (!brief)
        numbers(view.reading, "check.tap_fmt", 1, c->short_ms, 0);
    else
        text(view.reading, "");
    show(view.detail, brief ? "check.button" : "check.hold_time");
}

static lv_obj_t *line(int y, const lv_font_t *font, uint32_t color, const char *value)
{
    lv_obj_t *label = lv_label_create(view.panel);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_text(label, value);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

void ram_checks_open(lv_event_t *event)
{
    (void)event;
    if (view.panel) return;
    view.touch_fd = view.button_fd = -1;
    uint32_t now = lv_tick_get();
    view.check = (ram_checks_t){.started = now, .last_ack_at = now,
                                .ack = backend_get_state()->flow_ack};
    view.panel = ui_create_transparent_box(lv_layer_top(), 320, 240);
    lv_obj_set_style_bg_color(view.panel, lv_color_hex(UI_COLOR_BG), 0);
    lv_obj_set_style_bg_opa(view.panel, LV_OPA_COVER, 0);
    lv_obj_set_clickable(view.panel, true);
    view.stage = line(21, &deneb_font_12, UI_COLOR_CYAN, locale_get("check.controller"));
    view.prompt = line(61, &deneb_font_16, UI_COLOR_TEXT, locale_get("check.reports"));
    view.reading = line(110, &deneb_font_16, UI_COLOR_GOLD, "");
    view.detail = line(157, &deneb_font_14, UI_COLOR_TEXT_DIM, locale_get("check.idle"));
    lv_obj_t *back = ui_create_btn(view.panel, 146, 34, locale_get("check.back"), &deneb_font_14,
                                   UI_BTN_DEFAULT, leave, NULL, NULL);
    lv_obj_align(back, LV_ALIGN_BOTTOM_MID, 0, -12);
    view.hold = lv_bar_create(view.panel);
    lv_obj_set_size(view.hold, 200, 6);
    lv_obj_align(view.hold, LV_ALIGN_TOP_MID, 0, 139);
    lv_bar_set_range(view.hold, 0, RAM_HOLD_MS / 100);
    lv_obj_set_style_bg_color(view.hold, lv_color_hex(UI_COLOR_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_color(view.hold, lv_color_hex(UI_COLOR_CYAN), LV_PART_INDICATOR);
    lv_obj_set_hidden(view.hold, true);
    view.target = ui_create_transparent_box(view.panel, 37, 37);
    lv_obj_set_style_border_width(view.target, 2, 0);
    lv_obj_set_style_border_color(view.target, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_set_style_radius(view.target, LV_RADIUS_CIRCLE, 0);
    lv_obj_t *dot = ui_create_transparent_box(view.target, 11, 11);
    lv_obj_set_style_bg_color(dot, lv_color_hex(UI_COLOR_GOLD), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(dot);
    lv_obj_set_hidden(view.target, true);

    const char *error = open_inputs();
    if (!error) {
        fprintf(stderr, "ram-check start available_kib=%u ack=%d\n", view.available_kib, view.check.ack);
        view.timer = lv_timer_create(refresh, RAM_POLL_MS, NULL);
        if (!view.timer) error = "check.timer";
    }
    if (error) finish(error);
}
