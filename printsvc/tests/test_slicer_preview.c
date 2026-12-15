/* SPDX-License-Identifier: MPL-2.0 */
/* Check the same assembled jobs as the preflight in test_slicer_profiles.sh. */
#include "print_job_file.h"
#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>

static bool check_preview(const char *path, bool expected)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    unsigned char *pixels = deneb_print_job_file_read_gcode_thumbnail_fd(fd);
    bool valid = close(fd) == 0 && (pixels != NULL) == expected;

    /* The optional PNG scales to red above blue in little-endian RGB565. */
    if (valid && pixels) {
        for (size_t p = 0; p < 116 * 116; ++p) {
            unsigned color = pixels[2 * p] | (pixels[2 * p + 1] << 8);
            if (color != (p < 58 * 116 ? 0xf800 : 0x001f)) {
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
    return argc == 3 && check_preview(argv[1], true) && check_preview(argv[2], false)
        ? EXIT_SUCCESS : EXIT_FAILURE;
}
