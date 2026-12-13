/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Host build tool: convert the 320x240 Deneb boot splash PNG on stdin to the
 * raw RGB565 little-endian image the ILI9341 framebuffer accepts directly:
 *
 *     png-to-rgb565 < deneb-boot-320x240.png > deneb-splash.rgb565
 *     cat deneb-splash.rgb565 > /dev/fb0
 *
 * The default build accepts only the 320x240 splash. The logo generator
 * builds a separate 116x116 converter with DENEB_HOME_MARK. Both require
 * non-interlaced 8-bit RGB or RGBA, discard alpha and truncate to 5/6/5.
 *
 * tools/build-get-started.sh compiles this file with the vendored LodePNG
 * decoder, and tools/png-to-rgb565-selftest.sh holds it to generated fixtures.
 */

#include <stdio.h>
#include <stdlib.h>

#include "lodepng.h"

#ifdef DENEB_HOME_MARK
#define IMAGE_WIDTH 116u
#define IMAGE_HEIGHT 116u
#else
#define IMAGE_WIDTH 320u
#define IMAGE_HEIGHT 240u
#endif
#define IMAGE_PIXELS (IMAGE_WIDTH * IMAGE_HEIGHT)
/* Far above any 320x240 8-bit PNG; bounds the read from stdin. */
#define MAX_PNG_BYTES (4u * 1024u * 1024u)

static int fail(const char *message)
{
    fprintf(stderr, "png-to-rgb565: %s\n", message);
    return 1;
}

int main(void)
{
    static unsigned char png[MAX_PNG_BYTES + 1u];
    static unsigned char rgb565[IMAGE_PIXELS * 2u];
    const LodePNGColorMode *color;
    LodePNGState state;
    unsigned char *rgba = NULL;
    unsigned width = 0;
    unsigned height = 0;
    unsigned error;
    size_t png_size;
    size_t i;

    png_size = fread(png, 1, sizeof(png), stdin);
    if (ferror(stdin))
        return fail("cannot read the PNG from stdin");
    if (png_size > MAX_PNG_BYTES)
        return fail("the PNG on stdin is too large");

    lodepng_state_init(&state);
    error = lodepng_inspect(&width, &height, &state, png, png_size);
    if (error != 0) {
        lodepng_state_cleanup(&state);
        return fail(lodepng_error_text(error));
    }
    color = &state.info_png.color;
    if (width != IMAGE_WIDTH || height != IMAGE_HEIGHT ||
        color->bitdepth != 8 ||
        (color->colortype != LCT_RGB && color->colortype != LCT_RGBA) ||
        state.info_png.interlace_method != 0) {
        lodepng_state_cleanup(&state);
        fprintf(stderr, "png-to-rgb565: need %ux%u, 8-bit RGB or RGBA, non-interlaced\n",
                IMAGE_WIDTH, IMAGE_HEIGHT);
        return 1;
    }

    /* A fresh state decodes to 8-bit RGBA. */
    error = lodepng_decode(&rgba, &width, &height, &state, png, png_size);
    lodepng_state_cleanup(&state);
    if (error != 0) {
        free(rgba);
        return fail(lodepng_error_text(error));
    }

    for (i = 0; i < IMAGE_PIXELS; i++) {
        unsigned r = rgba[i * 4u];
        unsigned g = rgba[i * 4u + 1u];
        unsigned b = rgba[i * 4u + 2u];
        unsigned pixel = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);

        rgb565[i * 2u] = (unsigned char)(pixel & 0xffu);
        rgb565[i * 2u + 1u] = (unsigned char)(pixel >> 8);
    }
    free(rgba);

    if (fwrite(rgb565, 1, sizeof(rgb565), stdout) != sizeof(rgb565) ||
        fflush(stdout) != 0)
        return fail("cannot write the RGB565 image to stdout");
    return 0;
}
