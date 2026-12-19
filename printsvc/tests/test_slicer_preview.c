/* SPDX-License-Identifier: MPL-2.0 */
/* Check the same assembled jobs as the preflight in test_slicer_profiles.sh:
 * their preview, and the material and nozzle the review compares. */
#include "print_job_file.h"
#include "print_job_review.h"
#include "print_profile.h"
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

/* Read the job as the touchscreen review does. An empty guid means the job
 * must not name a material. */
static bool check_review(const char *path, const char *guid, const char *nozzle,
                         const char *label)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "%s: open failed: %s\n", path, strerror(errno));
        return false;
    }
    deneb_print_job_file_metadata_t meta;
    char token[65];
    deneb_print_job_file_metadata_init(&meta);
    bool valid = deneb_print_job_review(fd, &meta, token) >= 0;
    if (!valid)
        fprintf(stderr, "%s: review failed\n", path);
    if (close(fd) != 0) {
        fprintf(stderr, "%s: close failed: %s\n", path, strerror(errno));
        valid = false;
    }
    if (!valid)
        return false;
    if (strcmp(meta.material_guid, guid)) {
        fprintf(stderr, "%s: material: expected '%s', got '%s'\n", path, guid,
                meta.material_guid);
        valid = false;
    }
    /* An empty size would normalize to the default nozzle. */
    char size[sizeof(meta.nozzle_size)];
    if (!meta.nozzle_size[0] ||
        deneb_print_profile_normalize_nozzle_size(meta.nozzle_size, size, sizeof(size)) ||
        strcmp(size, nozzle)) {
        fprintf(stderr, "%s: nozzle: expected '%s', got '%s'\n", path, nozzle,
                meta.nozzle_size);
        valid = false;
    }
    if (*guid) {
        const char *listed = deneb_print_profile_material_label_from_guid(guid);
        if (!listed || strcmp(listed, label)) {
            fprintf(stderr, "%s: %s: expected '%s', Deneb lists '%s'\n", path, guid,
                    label, listed ? listed : "nothing");
            valid = false;
        }
    }
    return valid;
}

int main(int argc, char **argv)
{
    if (argc == 6 && !strcmp(argv[1], "--review"))
        return check_review(argv[2], argv[3], argv[4], argv[5]) ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc != 3) {
        fprintf(stderr, "Usage: %s WITH_THUMBNAIL WITHOUT_THUMBNAIL\n"
                "       %s --review JOB MATERIAL_GUID NOZZLE MATERIAL_LABEL\n",
                argv[0], argv[0]);
        return EXIT_FAILURE;
    }
    return check_preview(argv[1], true) && check_preview(argv[2], false)
        ? EXIT_SUCCESS : EXIT_FAILURE;
}
