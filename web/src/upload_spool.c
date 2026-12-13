/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "api_print_job.h"
#include "sd_card.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

/* The path passed over IPC must work in the print service. Only the API's
 * private staging paths can refer to its own descriptors. */
static bool same_directory(int fd, const char *path, dev_t device)
{
    struct stat pinned, current;
    return fstat(fd, &pinned) == 0 && pinned.st_dev == device &&
           lstat(path, &current) == 0 && S_ISDIR(current.st_mode) &&
           current.st_dev == pinned.st_dev && current.st_ino == pinned.st_ino;
}

bool api_upload_spool_current(const api_print_upload_t *upload)
{
    struct stat volume;
    return deneb_sd_inspect(NULL, false) == DENEB_SD_READY &&
           fstat(upload->volume_fd, &volume) == 0 &&
           same_directory(upload->volume_fd, DENEB_PRINT_JOB_LOCAL_SCAN_DIR, volume.st_dev) &&
           same_directory(upload->spool_fd, DENEB_PRINT_JOB_SPOOL_DIR, volume.st_dev);
}

/* Called by the staging worker. Check the pinned volume in allocation units
 * to avoid overflowing a byte counter on the 32-bit target. */
int api_upload_spool_space(const api_print_upload_t *upload, size_t bytes)
{
    struct statvfs fs;
    if (fstatvfs(upload->volume_fd, &fs) < 0 || !fs.f_frsize)
        return -1;
    /* Leave at least 1 MiB for metadata after staging. */
    size_t unit = fs.f_frsize;
    size_t reserve = 1 + (1024U * 1024U - 1) / unit;
    return fs.f_bavail >= reserve &&
        fs.f_bavail - reserve >= bytes / unit + (bytes % unit != 0);
}

int api_upload_spool_stage(api_print_upload_t *upload)
{
    if (mkdirat(upload->volume_fd, DENEB_PRINT_JOB_SPOOL_NAME, 0755) < 0 && errno != EEXIST)
        return -1;
    upload->spool_fd = openat(upload->volume_fd, DENEB_PRINT_JOB_SPOOL_NAME,
                              O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    /* Lock the directory itself before measuring free blocks. Keep the
     * descriptor through publication or rollback, including commit failures.
     * The API already queues staging work, but a second owner must fail
     * closed even if it has a different socket or process. */
    if (upload->spool_fd < 0 || flock(upload->spool_fd, LOCK_EX | LOCK_NB) < 0 ||
        !api_upload_spool_current(upload))
        return -1;

    /* mkdtemp and the shared UFP extractor require a path. Linux resolves
     * this one through the open spool even if the mount disappears. */
    char dir[sizeof(upload->staged_directory)];
    int n = snprintf(dir, sizeof(dir), "/proc/self/fd/%d/.upload-XXXXXX", upload->spool_fd);
    if (n < 0 || (size_t)n >= sizeof(dir) || !mkdtemp(dir))
        return -1;
    memcpy(upload->staged_directory, dir, (size_t)n + 1);
    snprintf(upload->staged_gcode, sizeof(upload->staged_gcode), "%s/job", dir);
    return 0;
}

int api_upload_spool_publish(const api_print_upload_t *upload)
{
    if (!api_upload_spool_current(upload) ||
        renameat(AT_FDCWD, upload->staged_gcode, upload->spool_fd, upload->storage.filename) != 0)
        return -1;
    if (!api_upload_spool_current(upload)) {
        unlinkat(upload->spool_fd, upload->storage.filename, 0);
        return -1;
    }
    return 0;
}

void api_upload_spool_release(const api_print_upload_t *upload)
{
    if (upload->staged_gcode[0])
        unlink(upload->staged_gcode);
    if (upload->staged_directory[0])
        rmdir(upload->staged_directory);
    if (upload->spool_fd >= 0)
        close(upload->spool_fd);
}
