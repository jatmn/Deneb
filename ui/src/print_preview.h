/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINT_PREVIEW_H
#define DENEB_PRINT_PREVIEW_H

#include "print_job_file.h"
#include "print_job_review.h"
#include "print_profile.h"
#include "print_state_rules.h"
#include "material_catalog.h"
#ifdef DENEB_RAM_PREVIEW
#include "usb_media.h"
#endif
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    char token[65];
    char loaded[64], nozzle[24];
    deneb_print_job_file_metadata_t required;
    bool mismatch, material_mismatch, nozzle_mismatch;
} print_preview_t;

#define USB_PRINT_PREFIX DENEB_PRINT_JOB_USB_SCAN_DIR "/"

/* The G-code name a USB job is saved under: a .ufp archive becomes the
 * .gcode of the same name. False for other names and for motion macros.
 * The importer and both USB lists use it, so they agree on macros. */
static inline bool print_usb_job_name(const char *leaf, char *model, size_t size)
{
    if (deneb_print_job_file_has_extension(leaf, ".ufp")) {
        if (deneb_print_job_file_replace_extension(leaf, ".gcode", model, size))
            return false;
    } else if (!deneb_print_job_file_has_extension(leaf, ".gcode") ||
               snprintf(model, size, "%s", leaf) >= (int)size) {
        return false;
    }
    return !deneb_print_file_is_motion_macro(model);
}

static inline int print_open_beneath(const char *root, const char *relative, int flags)
{
    int dir = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0 || !*relative)
        return dir;
    int fd = deneb_print_job_open_at(dir, relative, flags);
    close(dir);
    return fd;
}

/* Pin preview reads to the opened file, including the archive reader.
 * The caller must keep this descriptor open until the preview is closed. */
static int preview_open_on_drive(const char *root, const char *path, print_preview_t *p, char proc[48],
                                 unsigned long long drive)
{
    memset(p, 0, sizeof(*p));
    bool ufp = deneb_print_job_file_has_extension(path, ".ufp");
    if (!ufp && !deneb_print_job_file_has_extension(path, ".gcode"))
        return -1;
    int fd = root ? print_open_beneath(root, path, O_NONBLOCK) :
                    open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;
#ifdef DENEB_RAM_PREVIEW
    if (!drive || usb_media_id(fd) != drive)
        goto fail;
#else
    (void)drive;
#endif
    snprintf(proc, 48, "/proc/self/fd/%d", fd);
    if (ufp) {
        struct stat st;
        if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0)
            goto fail;
        return fd;
    }

#ifdef DENEB_RAM_PREVIEW
    /* Already in the isolated USB child. */
    if (deneb_print_job_review_worker(fd, &p->required, p->token) < 0)
#else
    if (deneb_print_job_review(fd, &p->required, p->token) < 0)
#endif
        goto fail;
    deneb_print_profile_materials_t materials;
    deneb_print_profile_read_materials(&materials);
    snprintf(p->loaded, sizeof(p->loaded), "%s", materials.confirmed);
    deneb_print_profile_read_loaded_nozzle_size(p->nozzle, sizeof(p->nozzle));
    char size[24];
    p->material_mismatch = *p->required.material_guid &&
        !deneb_print_profile_same_material(p->loaded, p->required.material_guid);
    p->nozzle_mismatch = *p->required.nozzle_size &&
        (deneb_print_profile_normalize_nozzle_size(p->required.nozzle_size, size, sizeof(size)) ||
         strcmp(p->nozzle, size));
    p->mismatch = p->material_mismatch || p->nozzle_mismatch;
    return fd;
fail:
    close(fd);
    return -1;
}

#ifndef DENEB_RAM_PREVIEW
static inline int preview_open(const char *path, print_preview_t *p, char proc[48])
{
    if (deneb_print_job_saved_name(path))
        return preview_open_on_drive(DENEB_PRINT_JOB_LOCAL_SCAN_DIR,
                                     path + strlen(DENEB_PRINT_JOB_LOCAL_SCAN_DIR "/"), p, proc, 0);
    if (!strncmp(path, USB_PRINT_PREFIX, strlen(USB_PRINT_PREFIX)) &&
        strchr(path + strlen(USB_PRINT_PREFIX), '/'))
        return preview_open_on_drive(DENEB_PRINT_JOB_USB_SCAN_DIR,
                                     path + strlen(USB_PRINT_PREFIX), p, proc, 0);
    return preview_open_on_drive(NULL, path, p, proc, 0);
}

static inline bool preview_current(const char *path, const print_preview_t *p)
{
    if (!deneb_print_job_file_has_extension(path, ".gcode"))
        return false;
    print_preview_t now;
    char proc[48];
    int fd = preview_open(path, &now, proc);
    if (fd < 0)
        return false;
    close(fd);
    return !strcmp(now.token, p->token) &&
        deneb_print_profile_same_material(now.loaded, p->loaded) && !strcmp(now.nozzle, p->nozzle) &&
        deneb_print_profile_same_material(now.required.material_guid, p->required.material_guid) &&
        !strcmp(now.required.nozzle_size, p->required.nozzle_size);
}

#endif

#endif
