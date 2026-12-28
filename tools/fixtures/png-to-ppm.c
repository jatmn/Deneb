/* SPDX-License-Identifier: MPL-2.0 */
/* Decode one screenshot on stdin for byte comparison with the source pixels. */
#include <stdio.h>
#include <stdlib.h>

#include "lodepng.h"

int main(void)
{
    static unsigned char png[1u << 20];
    unsigned char *rgb = NULL;
    unsigned width = 0;
    unsigned height = 0;
    size_t size = fread(png, 1, sizeof(png), stdin);

    if (fgetc(stdin) != EOF || ferror(stdin) ||
        lodepng_decode24(&rgb, &width, &height, png, size) != 0)
        return 1;
    size_t pixels = (size_t)width * height * 3u;
    printf("P6\n%u %u\n255\n", width, height);
    int failed = fwrite(rgb, 1, pixels, stdout) != pixels;
    free(rgb);
    return failed;
}
