/* SPDX-License-Identifier: MPL-2.0 */
/* Check the same assembled jobs as the preflight in test_slicer_profiles.sh:
 * their preview, and the material and nozzle the review compares. */
#include "print_job_file.h"
#include "print_job_review.h"
#include "print_profile.h"
#include "../../common/tests/fixture_host.h"

FIXTURE_MEASUREMENT(int open_job(const char *path),
    int fd = open(path, O_RDONLY),
    if (fd < 0)
        fprintf(stderr, "%s: open failed: %s\n", path, strerror(errno)),
    fd)

static bool check_preview(const char *path, bool expected)
{
    int fd = open_job(path);
    if (fd < 0)
        return false;
    unsigned char *pixels = deneb_print_job_file_read_gcode_thumbnail_fd(fd);
    unsigned faults = 0;
    COUNT_FAULT_IF(faults, close(fd), "%s: close failed: %s\n", path, strerror(errno));
    COUNT_FAULT_IF(faults, (pixels != NULL) != expected, "%s: %s thumbnail\n", path, expected ? "missing" : "unexpected");
    if (pixels && expected) {
        /* The optional PNG scales to red above blue in little-endian RGB565. */
        const size_t side = DENEB_THUMB_TARGET_SIZE;
        for (size_t p = 0; p < side * side; ++p) {
            unsigned color = pixels[2 * p] | (pixels[2 * p + 1] << 8);
            unsigned want = p / side < (side + 1) / 2 ? 0xf800 : 0x001f;
            if (color != want) {
                fprintf(stderr, "%s: pixel (%zu, %zu): expected RGB565 0x%04x, got 0x%04x\n",
                        path, p % side, p / side, want, color);
                ++faults;
                break;
            }
        }
    }
    free(pixels);
    return !faults;
}

/* Read the job as the touchscreen review does. An empty guid means the job
 * must not name a material. */
static bool check_review(const char *path, const char *guid, const char *nozzle,
                         const char *label)
{
    int fd = open_job(path);
    if (fd < 0)
        return false;
    char token[65];
    FIXTURE_INIT(deneb_print_job_file_metadata_t, meta, deneb_print_job_file_metadata_init);
    unsigned faults = 0;
    COUNT_FAULT_IF(faults, deneb_print_job_review(fd, &meta, token) < 0, "%s: review failed\n", path);
    COUNT_FAULT_IF(faults, close(fd), "%s: close failed: %s\n", path, strerror(errno));
    if (faults)
        return false;
    COUNT_FAULT_IF(faults, strcmp(meta.material_guid, guid),
                   "%s: material: expected '%s', got '%s'\n", path, guid, meta.material_guid);
    /* An empty size would normalize to the default nozzle. */
    char size[sizeof(meta.nozzle_size)];
    COUNT_FAULT_IF(faults, !meta.nozzle_size[0] ||
                   deneb_print_profile_normalize_nozzle_size(meta.nozzle_size, TEXT_BUFFER(size)) ||
                   strcmp(size, nozzle), "%s: nozzle: expected '%s', got '%s'\n", path, nozzle, meta.nozzle_size);
    if (*guid) {
        const char *listed = deneb_print_profile_material_label_from_guid(guid);
        COUNT_FAULT_IF(faults, !listed || strcmp(listed, label),
                       "%s: %s: expected '%s', Deneb lists '%s'\n", path, guid, label, listed ? listed : "nothing");
    }
    return !faults;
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
