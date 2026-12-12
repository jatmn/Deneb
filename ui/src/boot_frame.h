/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_BOOT_FRAME_H
#define DENEB_BOOT_FRAME_H

/* Shared by the MT7628 first frame, OpenWrt boot hooks and LVGL.
 * All three use the panel's native little-endian RGB565 layout. */
enum {
    DENEB_FB_WIDTH = 320,
    DENEB_FB_HEIGHT = 240,
    DENEB_LOGO_SIDE = 116,
    DENEB_LOGO_Y = 20,
    DENEB_BAR_WIDTH = 196,
    DENEB_BAR_HEIGHT = 5,
    DENEB_BAR_FILL = 0x3dff,  /* UI_COLOR_CYAN */
    DENEB_BAR_TRACK = 0x2168, /* UI_COLOR_TRACK */
    DENEB_BAR_X = (DENEB_FB_WIDTH - DENEB_BAR_WIDTH) / 2,
    DENEB_BAR_Y = 177
};

typedef enum {
    DENEB_BOOT_PANEL = 1,
    DENEB_BOOT_PREINIT,
    DENEB_BOOT_SERVICES,
    DENEB_BOOT_TOUCH,
    DENEB_BOOT_BACKEND,
    DENEB_BOOT_SETTINGS,
    DENEB_BOOT_STEPS = DENEB_BOOT_SETTINGS
} deneb_boot_stage_t;

static inline unsigned short deneb_bar_pixel(unsigned int x, unsigned int stage)
{
    return x < DENEB_BAR_WIDTH * stage / DENEB_BOOT_STEPS ? DENEB_BAR_FILL : DENEB_BAR_TRACK;
}

static inline void deneb_boot_bar(unsigned short *pixels, unsigned int stage)
{
    unsigned int x, y;

    for (y = DENEB_BAR_Y; y < DENEB_BAR_Y + DENEB_BAR_HEIGHT; ++y)
        for (x = 0; x < DENEB_BAR_WIDTH; ++x)
            pixels[y * DENEB_FB_WIDTH + DENEB_BAR_X + x] = deneb_bar_pixel(x, stage);
}

/* Only advance an intact early bar. Services can follow the first frame
 * directly if fb0 was unavailable during preinit. */
static inline void deneb_boot_advance(unsigned short *pixels, deneb_boot_stage_t stage)
{
    unsigned int x, y;
    const unsigned short *bar = pixels + DENEB_BAR_Y * DENEB_FB_WIDTH + DENEB_BAR_X;
    unsigned int previous = bar[DENEB_BAR_WIDTH / DENEB_BOOT_STEPS] == DENEB_BAR_FILL
                              ? DENEB_BOOT_PREINIT : DENEB_BOOT_PANEL;
    if (stage <= previous || stage > DENEB_BOOT_SERVICES)
        return;
    for (y = 0; y < DENEB_BAR_HEIGHT; ++y)
        for (x = 0; x < DENEB_BAR_WIDTH; ++x)
            if (bar[y * DENEB_FB_WIDTH + x] != deneb_bar_pixel(x, previous))
                return;
    deneb_boot_bar(pixels, stage);
}

static inline void deneb_boot_frame(unsigned short *pixels, const unsigned char *logo)
{
    unsigned int i, x, y;

    for (i = 0; i < DENEB_FB_WIDTH * DENEB_FB_HEIGHT; ++i)
        pixels[i] = 0x0862; /* UI_COLOR_BG */
    for (y = 0; y < DENEB_LOGO_SIDE; ++y) {
        unsigned int row = (DENEB_LOGO_Y + y) * DENEB_FB_WIDTH +
                           (DENEB_FB_WIDTH - DENEB_LOGO_SIDE) / 2;
        for (x = 0; x < DENEB_LOGO_SIDE; ++x) {
            i = 2 * (y * DENEB_LOGO_SIDE + x);
            pixels[row + x] = logo[i] | (logo[i + 1] << 8);
        }
    }
    deneb_boot_bar(pixels, DENEB_BOOT_PANEL);
}

#endif
