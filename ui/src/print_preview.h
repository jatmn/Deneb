/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINT_PREVIEW_H
#define DENEB_PRINT_PREVIEW_H

#include "print_job_file.h"
#include "print_profile.h"
#include "print_state_rules.h"
#include "material_catalog.h"
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    struct stat file;
    char loaded[64], nozzle[24];
    deneb_print_job_file_metadata_t required;
    bool mismatch;
} print_preview_t;

/* Pin preview reads to the opened file, including the archive reader.
 * The caller must keep this descriptor open until the preview is closed. */
static int preview_open(const char *path, print_preview_t *p, char proc[48])
{
    memset(p, 0, sizeof(*p));
    bool ufp = deneb_print_job_file_has_extension(path, ".ufp");
    if (!ufp && !deneb_print_job_file_has_extension(path, ".gcode"))
        return -1;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;
    snprintf(proc, 48, "/proc/self/fd/%d", fd);
    if (fstat(fd, &p->file) || !S_ISREG(p->file.st_mode) || !p->file.st_size)
        goto fail;
    if (ufp)
        return fd;

    char prefix[512];
    ssize_t n = pread(fd, prefix, sizeof(prefix), 0);
    if (n <= 0 || memchr(prefix, 0, n) || (n >= 2 && !memcmp(prefix, "PK", 2)) ||
        deneb_print_job_file_metadata_load(proc, &p->required) < 0)
        goto fail;
    deneb_print_profile_read_loaded_material_guid(p->loaded, sizeof(p->loaded));
    deneb_print_profile_read_loaded_nozzle_size(p->nozzle, sizeof(p->nozzle));
    char size[24];
    p->mismatch = (*p->required.material_guid && strcmp(p->loaded, p->required.material_guid)) ||
        (*p->required.nozzle_size &&
         (deneb_print_profile_normalize_nozzle_size(p->required.nozzle_size, size, sizeof(size)) ||
          strcmp(p->nozzle, size)));
    return fd;
fail:
    close(fd);
    return -1;
}

static bool preview_current(const char *path, const print_preview_t *p)
{
    if (!deneb_print_job_file_has_extension(path, ".gcode"))
        return false;
    print_preview_t now;
    char proc[48];
    int fd = preview_open(path, &now, proc);
    if (fd < 0)
        return false;
    close(fd);
    return now.file.st_dev == p->file.st_dev && now.file.st_ino == p->file.st_ino &&
        now.file.st_size == p->file.st_size &&
        now.file.st_mtim.tv_sec == p->file.st_mtim.tv_sec &&
        now.file.st_mtim.tv_nsec == p->file.st_mtim.tv_nsec &&
        now.file.st_ctim.tv_sec == p->file.st_ctim.tv_sec &&
        now.file.st_ctim.tv_nsec == p->file.st_ctim.tv_nsec &&
        !strcmp(now.loaded, p->loaded) && !strcmp(now.nozzle, p->nozzle) &&
        !strcmp(now.required.material_guid, p->required.material_guid) &&
        !strcmp(now.required.nozzle_size, p->required.nozzle_size);
}

static unsigned char *preview_image(const char *proc)
{
    char dir[] = "/tmp/deneb-preview-XXXXXX";
    if (!mkdtemp(dir))
        return NULL;
    char path[64];
    snprintf(path, sizeof(path), "%s/preview", dir);
    unsigned char *pixels = NULL;
    if (!deneb_print_job_file_extract_ufp_thumbnail(proc, path)) {
        const size_t bytes = 116 * 116 * 2;
        int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd >= 0) {
            pixels = malloc(bytes);
            if (pixels && read(fd, pixels, bytes) != (ssize_t)bytes) {
                free(pixels);
                pixels = NULL;
            }
            close(fd);
        }
    }
    unlink(path);
    rmdir(dir);
    return pixels;
}
#endif
