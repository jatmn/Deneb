/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Stub framebuffer driver for host-side build testing.
 * On the real target, fb_driver.c (with Linux fb.h) is used instead.
 */

#include "fb_driver.h"
#include "fb_draw_buffer.h"
#include <stdio.h>
#include <string.h>

static lv_display_t *disp = NULL;
static uint16_t frame[FB_WIDTH * FB_HEIGHT];
_Alignas(LV_DRAW_BUF_ALIGN) static uint8_t buf[FB_DRAW_BYTES];

static void fb_flush_cb(lv_display_t *d, const lv_area_t *area, uint8_t *px_map)
{
    const lv_color_format_t cf = lv_display_get_color_format(d);
    const uint32_t px_size = lv_color_format_get_size(cf);
    const int32_t row_width = lv_area_get_width(area);
    const uint32_t row_bytes = row_width * px_size;
    const uint32_t src_stride =
        lv_draw_buf_width_to_stride((uint32_t)row_width, cf);
    const uint8_t *src_row = px_map;

    for (int32_t y = area->y1; y <= area->y2; y++) {
        uint16_t *dst = &frame[(size_t)y * FB_WIDTH + (size_t)area->x1];
        memcpy(dst, src_row, row_bytes);
        src_row += src_stride;
    }

    lv_display_flush_ready(d);
}

int fb_driver_init(void)
{
    memset(frame, 0, sizeof(frame));

    disp = lv_display_create(FB_WIDTH, FB_HEIGHT);
    if (!disp) return -1;

    lv_display_set_color_format(disp, FB_COLOR_FORMAT);
    lv_display_set_flush_cb(disp, fb_flush_cb);
    lv_display_set_buffers(disp, buf, NULL, sizeof(buf),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);

    fprintf(stderr, "fb_driver: stub initialized (host build)\n");
    return 0;
}

#ifdef DENEB_IMAGE_BOOT
void fb_driver_present(void)
{
    lv_refr_now(disp);
}
#endif

void fb_driver_deinit(void)
{
    if (disp) {
        lv_display_delete(disp);
        disp = NULL;
    }
}

int fb_driver_empty_rows(void)
{
    size_t i = FB_WIDTH * FB_HEIGHT - 1;
    uint16_t color = frame[i];
    while (i && frame[i - 1] == color)
        i--;
    return FB_HEIGHT - 1 - (int)((i ? i - 1 : 0) / FB_WIDTH);
}

int fb_driver_save_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;

    int ok = fprintf(f, "P6\n%d %d\n255\n", FB_WIDTH, FB_HEIGHT) > 0;
    for (int y = 0; ok && y < FB_HEIGHT; y++) {
        unsigned char row[FB_WIDTH][3];
        for (int x = 0; x < FB_WIDTH; x++) {
            uint16_t c = frame[y * FB_WIDTH + x];
            row[x][0] = ((c >> 11) & 0x1f) * 255 / 31;
            row[x][1] = ((c >> 5) & 0x3f) * 255 / 63;
            row[x][2] = (c & 0x1f) * 255 / 31;
        }
        ok = fwrite(row, 1, sizeof(row), f) == sizeof(row);
    }
    return fclose(f) == 0 && ok ? 0 : -1;
}
