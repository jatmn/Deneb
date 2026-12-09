/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Host documentation tool: convert one binary PPM screenshot written by
 * `deneb-ui --screenshot-dir` to PNG with the vendored LodePNG encoder:
 *
 *     ppm-to-png < screen.ppm > screen.png
 *
 * tools/convert-ui-screenshots.sh compiles this file and runs it once per
 * screenshot. tools/ppm-to-png-selftest.sh checks that it is lossless.
 */

#include <stdio.h>
#include <stdlib.h>

#include "lodepng.h"

#define MAX_DIMENSION 4096u

static int fail(const char *message)
{
    fprintf(stderr, "ppm-to-png: %s\n", message);
    return 1;
}

int main(void)
{
    unsigned char *rgb;
    unsigned char *png = NULL;
    size_t png_size = 0;
    size_t size;
    unsigned width = 0;
    unsigned height = 0;
    unsigned maxval = 0;
    unsigned error;
    int separator;

    /* deneb-ui writes "P6\n<width> <height>\n255\n" and then RGB bytes. */
    if (scanf("P6 %u %u %u", &width, &height, &maxval) != 3 ||
        maxval != 255 || width == 0 || height == 0 ||
        width > MAX_DIMENSION || height > MAX_DIMENSION)
        return fail("unsupported PPM header");
    separator = getchar();
    if (separator != '\n' && separator != ' ' && separator != '\t' &&
        separator != '\r')
        return fail("unsupported PPM header");

    size = (size_t)width * height * 3u;
    rgb = malloc(size);
    if (rgb == NULL || fread(rgb, 1, size, stdin) != size) {
        free(rgb);
        return fail("truncated pixel data");
    }

    error = lodepng_encode24(&png, &png_size, rgb, width, height);
    free(rgb);
    if (error != 0) {
        free(png);
        return fail(lodepng_error_text(error));
    }
    if (fwrite(png, 1, png_size, stdout) != png_size || fflush(stdout) != 0) {
        free(png);
        return fail("cannot write the PNG to stdout");
    }
    free(png);
    return 0;
}
