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
#include <linux/openat2.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

typedef struct {
    char token[65];
    char loaded[64], nozzle[24];
    deneb_print_job_file_metadata_t required;
    bool mismatch, material_mismatch, nozzle_mismatch;
} print_preview_t;

#define USB_PRINT_PREFIX DENEB_PRINT_JOB_USB_SCAN_DIR "/"

/* Anchor both listing and review to the USB owner's mount. O_NOFOLLOW
 * alone would still follow a replaced directory on the way to the job. */
static inline int print_open_beneath(const char *root, const char *relative, int flags)
{
    int dir = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0 || !*relative)
        return dir;
    struct open_how how = {
        .flags = flags | O_RDONLY | O_CLOEXEC | O_NOFOLLOW,
        .resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_XDEV
    };
    int fd = syscall(SYS_openat2, dir, relative, &how, sizeof(how));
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
    deneb_print_profile_read_loaded_material_guid(p->loaded, sizeof(p->loaded));
    deneb_print_profile_read_loaded_nozzle_size(p->nozzle, sizeof(p->nozzle));
    char size[24];
    p->material_mismatch = *p->required.material_guid && strcmp(p->loaded, p->required.material_guid);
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
        !strcmp(now.loaded, p->loaded) && !strcmp(now.nozzle, p->nozzle) &&
        !strcmp(now.required.material_guid, p->required.material_guid) &&
        !strcmp(now.required.nozzle_size, p->required.nozzle_size);
}

#endif

#endif
