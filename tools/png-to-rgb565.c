/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Host build tool: convert the 320x240 Deneb boot splash PNG to the raw
 * RGB565 little-endian image the ILI9341 framebuffer accepts directly:
 *
 *     cat deneb-splash.rgb565 > /dev/fb0
 *
 * Output is exactly 320 * 240 * 2 = 153,600 bytes. Alpha is ignored and each
 * channel is truncated to 5/6/5 bits. tools/build-get-started.sh compiles
 * this file with the vendored LodePNG decoder; tools/build-ssh-bootstrap.ps1
 * holds the equivalent Windows conversion. Both are checked against
 * assets/branding/deneb-splash.rgb565.sha256.
 */

#include <stdio.h>
#include <stdlib.h>

#include "lodepng.h"

#define SPLASH_WIDTH 320u
#define SPLASH_HEIGHT 240u
#define SPLASH_PIXELS (SPLASH_WIDTH * SPLASH_HEIGHT)

int main(int argc, char **argv)
{
    static unsigned char rgb565[SPLASH_PIXELS * 2u];
    unsigned char *rgba = NULL;
    unsigned width = 0;
    unsigned height = 0;
    unsigned error;
    size_t i;
    FILE *out;

    if (argc != 3) {
        fprintf(stderr, "usage: %s input.png output.rgb565\n", argv[0]);
        return 2;
    }

    error = lodepng_decode32_file(&rgba, &width, &height, argv[1]);
    if (error != 0) {
        fprintf(stderr, "png-to-rgb565: cannot decode %s: %s\n", argv[1],
                lodepng_error_text(error));
        free(rgba);
        return 1;
    }
    if (width != SPLASH_WIDTH || height != SPLASH_HEIGHT) {
        fprintf(stderr, "png-to-rgb565: %s is %ux%u, expected %ux%u\n",
                argv[1], width, height, SPLASH_WIDTH, SPLASH_HEIGHT);
        free(rgba);
        return 1;
    }

    for (i = 0; i < SPLASH_PIXELS; i++) {
        unsigned r = rgba[i * 4u];
        unsigned g = rgba[i * 4u + 1u];
        unsigned b = rgba[i * 4u + 2u];
        unsigned pixel = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);

        rgb565[i * 2u] = (unsigned char)(pixel & 0xffu);
        rgb565[i * 2u + 1u] = (unsigned char)(pixel >> 8);
    }
    free(rgba);

    out = fopen(argv[2], "wb");
    if (out == NULL) {
        perror(argv[2]);
        return 1;
    }
    if (fwrite(rgb565, 1, sizeof(rgb565), out) != sizeof(rgb565)) {
        perror(argv[2]);
        fclose(out);
        return 1;
    }
    if (fclose(out) != 0) {
        perror(argv[2]);
        return 1;
    }
    return 0;
}
