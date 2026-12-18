/* SPDX-License-Identifier: MPL-2.0 */
/* Check the same assembled jobs as the preflight in test_slicer_profiles.sh. */
#include "print_job_file.h"
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool check_preview(const char *path, bool expected)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "%s: open failed: %s\n", path, strerror(errno));
        return false;
    }
    unsigned char *pixels = deneb_print_job_file_read_gcode_thumbnail_fd(fd);
    bool valid = true;
    if (close(fd) != 0) {
        fprintf(stderr, "%s: close failed: %s\n", path, strerror(errno));
        valid = false;
    }
    if ((pixels != NULL) != expected) {
        fprintf(stderr, "%s: %s thumbnail\n", path, expected ? "missing" : "unexpected");
        valid = false;
    } else if (pixels) {
        /* The optional PNG scales to red above blue in little-endian RGB565. */
        const size_t side = DENEB_THUMB_TARGET_SIZE;
        for (size_t p = 0; p < side * side; ++p) {
            unsigned color = pixels[2 * p] | (pixels[2 * p + 1] << 8);
            unsigned want = p / side < (side + 1) / 2 ? 0xf800 : 0x001f;
            if (color != want) {
                fprintf(stderr, "%s: pixel (%zu, %zu): expected RGB565 0x%04x, got 0x%04x\n",
                        path, p % side, p / side, want, color);
                valid = false;
                break;
            }
        }
    }
    free(pixels);
    return valid;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s WITH_THUMBNAIL WITHOUT_THUMBNAIL\n", argv[0]);
        return EXIT_FAILURE;
    }
    return check_preview(argv[1], true) && check_preview(argv[2], false)
        ? EXIT_SUCCESS : EXIT_FAILURE;
}
