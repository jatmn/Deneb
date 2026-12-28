/* SPDX-License-Identifier: MPL-2.0 */
#include "../../common/tests/fixture_host.h"
#include "idle_display.h"
#include "backend_comm.h"
#include "screen_mgr.h"
#include "lvgl_fixture.h"

static printer_state_t status = {.connected = true, .current_req = "Idle"};
static const char *page = "menu.status";
static bool blocked, stopping, pressed;
static unsigned taps, frames;
static uint16_t pixel;

const printer_state_t *backend_get_state(void) { return &status; }
int backend_print_start_allowed(void) { return !blocked; }
int backend_is_stop_print_inflight(void) { return stopping; }
int backend_has_stoppable_print_context(void) { return status.is_printing || status.is_paused; }
const char *screen_mgr_current_name(void) { return page; }

static void tap(lv_event_t *e)
{
    (void)e;
    taps++;
}

static void read_point(lv_indev_t *device, lv_indev_data_t *data)
{
    (void)device;
    data->point = (lv_point_t){20, 20};
    data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    if (!area->x1 && !area->y1) {
        frames++;
        memcpy(&pixel, pixels, sizeof(pixel));
    }
    lv_display_flush_ready(display);
}

static uint16_t advance(uint32_t ms)
{
    advance_ui(ms);
    lv_refr_now(lv_display_get_default());
    return pixel;
}

static void press(lv_indev_t *device, bool down)
{
    pressed = down;
    lv_indev_read(device);
    advance(250);
}

int main(void)
{
    lv_init();
    setup_test_display(lv_display_create(320, 240), flush);
    lv_obj_t *button = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(button);
    lv_obj_set_size(button, 320, 240);
    lv_obj_set_style_bg_color(button, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_set_clickable(button, true);
    lv_obj_add_event_cb(button, tap, LV_EVENT_CLICKED, NULL);
    lv_indev_t *device = lv_indev_create();
    lv_indev_set_type(device, LV_INDEV_TYPE_POINTER);
    lv_indev_set_mode(device, LV_INDEV_MODE_EVENT);
    lv_indev_set_read_cb(device, read_point);
    EXPECT_AFTER(idle_display_start(), advance(59750) == 0xffff);
    uint16_t first = advance(250);
    uint16_t second = advance(60000);
    uint16_t third = advance(60000);
    assert(0xffff > first && first > second && second > third && third > 0);
    EXPECT_AFTER(frames = 0, advance(60000) == third && frames == 0);
    EXPECT_AFTER(press(device, true), pixel == 0xffff);
    press(device, true);
    EXPECT_AFTER(press(device, false), !taps);
    press(device, true);
    EXPECT_AFTER(press(device, false), taps == 1);

    /* A busy or unavailable printer wakes immediately on the next tick
     * and starts a new idle interval before it may dim again. */
    bool *busy[] = {&blocked, &stopping, &status.has_error, &status.is_paused,
                    &status.is_printing, &status.native_active, &status.native_stop_allowed,
                    &status.nozzle_temp_missing, &status.bed_temp_missing};
    for (size_t i = 0; i < sizeof(busy) / sizeof(busy[0]); ++i) {
        assert(advance(60000) == first);
        EXPECT_AFTER(*busy[i] = true, advance(250) == 0xffff);
        assert(advance(180000) == 0xffff);
        *busy[i] = false;
    }
    assert(advance(60000) == first);
    EXPECT_AFTER(status.connected = false, advance(250) == 0xffff);
    status.connected = true;
    EXPECT_AFTER(status.nozzle_temp_set = 190, advance(180000) == 0xffff);
    status.nozzle_temp_set = 0;
    EXPECT_AFTER(status.bed_temp_cur = 60, advance(180000) == 0xffff);
    status.bed_temp_cur = 23;
    EXPECT_AFTER(page = "app.name", advance(60000) == first);
    EXPECT_AFTER(page = "notice.title", advance(250) == 0xffff);
    strcpy(status.current_req, "Prepare");
    EXPECT_AFTER(page = "menu.status", advance(180000) == 0xffff && taps == 1);

    /* A finished job retains Complete even after both heaters cool. */
    strcpy(status.current_req, DENEB_PRINT_REQ_COMPLETE);
    for (unsigned home = 0; home < 2; ++home) {
        page = home ? "app.name" : "menu.status";
        EXPECT_AFTER(status.nozzle_temp_cur = 50, advance(180000) == 0xffff);
        EXPECT_AFTER(status.nozzle_temp_cur = 23, advance(59750) == 0xffff);
        assert(advance(250) == first);
        assert(advance(60000) == second);
        assert(advance(60000) == third);
        EXPECT_AFTER(status.bed_temp_cur = 50, advance(250) == 0xffff);
        status.bed_temp_cur = 23;
        EXPECT_AFTER(status.nozzle_temp_missing = true, advance(180000) == 0xffff);
        status.nozzle_temp_missing = false;
    }
    lv_deinit();
    return 0;
}
