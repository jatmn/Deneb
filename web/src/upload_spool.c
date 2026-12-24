/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "api_print_job.h"
#include "print_spool_space.h"
#include "sd_card.h"
#include "print_job_review.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

#ifdef DENEB_IMAGE_STORAGE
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

int api_upload_spool_space(const api_print_upload_t *upload, size_t bytes)
{
    return deneb_print_spool_space(upload->volume_fd, bytes);
}

#define STAGE_PREFIX ".upload-"
#define STAGE_FILE "job"
enum { MAX_RECLAIMED = 64 };

/* Exactly what mkdtemp makes of the stager's template. */
static bool staging_name(const char *name)
{
    size_t n = sizeof(STAGE_PREFIX) - 1;
    if (strncmp(name, STAGE_PREFIX, n))
        return false;
    for (int i = 0; i < 6; ++i)
        if (!isalnum((unsigned char)name[n++]))
            return false;
    return !name[n];
}

/* Remove one staging folder, but only a private folder of this service that
 * holds nothing except the staged file. Anything else in it stays. */
static bool reclaim_folder(int spool, const char *name)
{
    int folder = deneb_print_job_open_at(spool, name, O_DIRECTORY);
    if (folder < 0)
        return false;
    DIR *entries = fdopendir(folder);
    if (!entries) {
        close(folder);
        return false;
    }
    struct stat st;
    bool job = false;
    bool ours = !fstat(folder, &st) && st.st_uid == geteuid() && !(st.st_mode & 077);
    while (ours) {
        errno = 0;
        struct dirent *entry = readdir(entries);
        if (!entry) {
            ours = !errno;
            break;
        }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        ours = job = !strcmp(entry->d_name, STAGE_FILE) &&
                     !fstatat(folder, STAGE_FILE, &st, AT_SYMLINK_NOFOLLOW) &&
                     S_ISREG(st.st_mode) && st.st_nlink == 1;
    }
    bool removed = ours && (!job || !unlinkat(folder, STAGE_FILE, 0)) &&
                   !unlinkat(spool, name, AT_REMOVEDIR);
    closedir(entries);
    return removed;
}

/* Remove what a power loss or an abrupt exit left of earlier uploads. The
 * lock is taken only once a candidate exists. Whoever gets it knows that no
 * upload still uses the folder.
 *
 * Until publication the leftover is a file nobody was offered. Afterwards it
 * is the previous print of a name that already holds the new file. That file
 * was checked and synced before one rename exchanged the two, so removing
 * the leftover never removes the only complete copy of a saved print.
 *
 * FAT has no such rename. A power cut can write one of its two directory
 * entries, and then the leftover and the saved print share their data.
 * Removing either frees both, so leftovers on a FAT card stay. */
void api_upload_spool_reclaim(int spool)
{
    struct statfs fs;
    if (fstatfs(spool, &fs) || fs.f_type == MSDOS_SUPER_MAGIC)
        return;
    int scan = openat(spool, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *entries = scan < 0 ? NULL : fdopendir(scan);
    if (!entries) {
        if (scan >= 0)
            close(scan);
        return;
    }
    struct dirent *entry;
    for (int removed = 0; removed < MAX_RECLAIMED && (entry = readdir(entries));) {
        if (!staging_name(entry->d_name))
            continue;
        if (flock(spool, LOCK_EX | LOCK_NB))
            break;
        if (reclaim_folder(spool, entry->d_name)) {
            fprintf(stderr, "deneb-api: removed interrupted upload %s\n", entry->d_name);
            ++removed;
        }
    }
    closedir(entries);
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
    api_upload_spool_reclaim(upload->spool_fd);

    /* mkdtemp and the shared UFP extractor require a path. Linux resolves
     * this one through the open spool even if the mount disappears. */
    char dir[sizeof(upload->staged_directory)];
    int n = snprintf(dir, sizeof(dir), "/proc/self/fd/%d/" STAGE_PREFIX "XXXXXX", upload->spool_fd);
    if (n < 0 || (size_t)n >= sizeof(dir) || !mkdtemp(dir))
        return -1;
    memcpy(upload->staged_directory, dir, (size_t)n + 1);
    snprintf(upload->staged_gcode, sizeof(upload->staged_gcode), "%s/" STAGE_FILE, dir);
    return 0;
}

#endif

bool api_upload_spool_reprint_current(const api_print_upload_t *upload)
{
    /* The native JOB needs a public path, but the worker reviewed one
     * entry in the locked spool. Require both to name that same entry. */
    const char *name = upload->storage.filename;
    char path[sizeof(upload->storage.dest_path)];
    if (!*name || *name == '.' || strchr(name, '/') || strchr(name, '\\') ||
        deneb_print_job_file_spool_path(name, path, sizeof(path)) ||
        strcmp(path, upload->storage.dest_path))
        return false;
#ifdef DENEB_IMAGE_STORAGE
    if (!api_upload_spool_current(upload))
        return false;
    int dir = upload->spool_fd;
#else
    int dir = open(DENEB_PRINT_JOB_SPOOL_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dir < 0)
        return false;
#endif
    int fd = openat(dir, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
#ifndef DENEB_IMAGE_STORAGE
    close(dir);
#endif
    bool current = fd >= 0 && deneb_print_job_identity_current(fd, &upload->original);
    if (fd >= 0) close(fd);
    return current;
}

static int destination(const api_print_upload_t *upload, const char **name)
{
#ifdef DENEB_IMAGE_STORAGE
    *name = upload->storage.filename;
    return upload->spool_fd;
#else
    *name = upload->storage.dest_path;
    return AT_FDCWD;
#endif
}

int api_upload_spool_rollback(api_print_upload_t *upload)
{
    const char *name;
    int dir = destination(upload, &name);
    if (!upload->replaced)
        return unlinkat(dir, name, 0);
    if (!renameat(AT_FDCWD, upload->staged_gcode, dir, name))
        return 0;

    /* A media error must not turn release into deletion of the old copy.
     * Its own name keeps it out of later cleanup too. A card that refuses
     * even this rename still has the complete new file under the job's name. */
    int error = errno;
    char kept[sizeof(upload->staged_directory) + sizeof("/previous")];
    snprintf(kept, sizeof(kept), "%s/previous", upload->staged_directory);
    bool renamed = !renameat(AT_FDCWD, upload->staged_gcode, AT_FDCWD, kept);
    fprintf(stderr, "deneb-api: could not restore %s from %s: %s\n",
            name, renamed ? kept : upload->staged_gcode, strerror(error));
    upload->staged_gcode[0] = '\0';
    return -1;
}

upload_publish_result_t api_upload_spool_publish(api_print_upload_t *upload)
{
#ifdef DENEB_IMAGE_STORAGE
    if (!api_upload_spool_current(upload))
        return UPLOAD_PUBLISH_FAILED;
#endif
    const char *name;
    int dir = destination(upload, &name);
    /* Retain the previous regular file in the private staging directory
     * until registration settles. Never fall back to destructive replacement. */
    if (renameat2(AT_FDCWD, upload->staged_gcode, dir, name, RENAME_NOREPLACE)) {
        struct stat st;
        if (errno != EEXIST || fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) ||
            !S_ISREG(st.st_mode) ||
            renameat2(AT_FDCWD, upload->staged_gcode, dir, name, RENAME_EXCHANGE))
            return UPLOAD_PUBLISH_FAILED;
        upload->replaced = true;
    }
#ifdef DENEB_IMAGE_STORAGE
    if (!api_upload_spool_current(upload))
        return api_upload_spool_rollback(upload) < 0 ?
            UPLOAD_ROLLBACK_FAILED : UPLOAD_PUBLISH_FAILED;
#endif
    return UPLOAD_PUBLISHED;
}

void api_upload_spool_release(const api_print_upload_t *upload)
{
    if (upload->staged_gcode[0])
        unlink(upload->staged_gcode);
    if (upload->staged_directory[0])
        rmdir(upload->staged_directory);
#ifdef DENEB_IMAGE_STORAGE
    if (upload->spool_fd >= 0)
        close(upload->spool_fd);
#endif
}
