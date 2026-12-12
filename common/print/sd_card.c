/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "sd_card.h"
#include "background_action.h"
#include "print_job_file.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

#ifndef DENEB_SD_ROOT
#define DENEB_SD_ROOT ""
#endif

#define SD_SYS DENEB_SD_ROOT "/sys/class/block/mmcblk0"
#define SD_DEVICE DENEB_SD_ROOT "/dev/mmcblk0"
#define SD_SETTINGS DENEB_SD_ROOT "/etc/deneb"
#define SD_RECEIPT SD_SETTINGS "/card.cid"
#define SD_LOCK DENEB_SD_ROOT "/tmp/deneb-maintenance.lock"
#define SD_DATA DENEB_SD_ROOT DENEB_PRINT_JOB_LOCAL_SCAN_DIR
#define SD_SPOOL DENEB_SD_ROOT DENEB_PRINT_JOB_SPOOL_DIR
#define SD_MIN_SECTORS (UINT64_C(4000000000) / 512)
#define SD_READ (O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)

typedef char field_t[64];

/* One bounded, nonempty record, optionally newline-terminated. ENOENT on
 * the receipt is distinct from a corrupt or unreadable settings file. */
static int read_field(int dir, const char *name, field_t out, bool private)
{
    int fd = openat(dir, name, SD_READ);
    if (fd < 0)
        return errno == ENOENT ? 1 : -1;
    struct stat st;
    ssize_t len = -1;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
        (!private || (st.st_uid == geteuid() &&
                      !(st.st_mode & 022) && st.st_nlink == 1))) {
        len = read(fd, out, sizeof(field_t));
        char extra;
        if (len > 0 && read(fd, &extra, 1) != 0)
            len = -1;
    }
    close(fd);
    if (len <= 0 || (size_t)len == sizeof(field_t) || memchr(out, 0, len))
        return -1;
    if (out[len - 1] == '\n')
        --len;
    out[len] = 0;
    return len ? 0 : -1;
}

static int field(int dir, const char *name, field_t out)
{
    return read_field(dir, name, out, false);
}

static int settings_dir(void)
{
    int dir = open(SD_SETTINGS, SD_READ | O_DIRECTORY);
    if (dir < 0)
        return -1;
    struct stat st;
    if (fstat(dir, &st) || st.st_uid != geteuid() || (st.st_mode & 022)) {
        close(dir);
        errno = EACCES;
        return -1;
    }
    return dir;
}

static int receipt_field(field_t saved)
{
    int dir = settings_dir();
    if (dir < 0)
        return errno == ENOENT ? 1 : -1;
    int result = read_field(dir, "card.cid", saved, true);
    close(dir);
    return result;
}

static bool decimal(const char *s, uint64_t *value)
{
    if (!*s || strspn(s, "0123456789") != strlen(s))
        return false;
    errno = 0;
    *value = strtoull(s, NULL, 10);
    return errno == 0;
}

static bool read_dev(int dir, dev_t *device)
{
    field_t buf;
    if (field(dir, "dev", buf))
        return false;
    char *split = strchr(buf, ':');
    if (!split)
        return false;
    *split++ = 0;
    uint64_t major_id, minor_id;
    if (!decimal(buf, &major_id) || !decimal(split, &minor_id))
        return false;
    *device = makedev(major_id, minor_id);
    return major(*device) == major_id && minor(*device) == minor_id &&
           major_id != 0;
}

static bool valid_cid(field_t cid)
{
    if (strlen(cid) != 32)
        return false;
    for (int i = 0; i < 32; i++) {
        if (!isxdigit((unsigned char)cid[i]))
            return false;
        cid[i] = (char)tolower((unsigned char)cid[i]);
    }
    return strspn(cid, "0") != 32 && strspn(cid, "f") != 32;
}

/* An empty prefix is not evidence of a blank card. Fail closed on a single
 * nonzero byte, a short read, or a timeout. The runtime checks never scan. */
static deneb_sd_state_t inspect_bytes(int fd, uint64_t bytes)
{
    unsigned char block[16384];
    struct timespec started, now;
    if (!bytes || clock_gettime(CLOCK_MONOTONIC, &started))
        return DENEB_SD_UNKNOWN;
    while (bytes) {
        size_t n = bytes < sizeof(block) ? (size_t)bytes : sizeof(block);
        if (read(fd, block, n) != (ssize_t)n ||
            clock_gettime(CLOCK_MONOTONIC, &now) || now.tv_sec - started.tv_sec >= 600)
            return DENEB_SD_UNKNOWN;
        if (block[0] || memcmp(block, block + 1, n - 1))
            return DENEB_SD_NO_VOLUME;
        bytes -= n;
    }
    return DENEB_SD_EMPTY;
}

static deneb_sd_state_t check_blank(int dir, uint64_t sectors)
{
    dev_t disk;
    if (!read_dev(dir, &disk))
        return DENEB_SD_UNKNOWN;
    int fd = open(SD_DEVICE, SD_READ);
    if (fd < 0)
        return DENEB_SD_UNKNOWN;
    struct stat st;
    deneb_sd_state_t state = DENEB_SD_UNKNOWN;
    if (!fstat(fd, &st) && S_ISBLK(st.st_mode) && st.st_rdev == disk &&
        lseek(fd, 0, SEEK_END) == (off_t)(sectors * 512) &&
        lseek(fd, 0, SEEK_SET) == 0)
        state = inspect_bytes(fd, sectors * 512);
    close(fd);
    return state;
}

static bool writable_directory(const char *path, dev_t dev, bool optional)
{
    int fd = open(path, SD_READ | O_DIRECTORY);
    if (fd < 0)
        return optional && errno == ENOENT;
    struct stat st;
    struct statvfs fs;
    bool ok = !fstat(fd, &st) && st.st_dev == dev &&
              !fstatvfs(fd, &fs) && !(fs.f_flag & ST_RDONLY) &&
              fs.f_bavail && faccessat(fd, ".", W_OK | X_OK, 0) == 0;
    close(fd);
    return ok;
}

/* Only the volume actually backing the application's paths is eligible.
 * A writable directory on the internal overlay must never pass. */
static deneb_sd_state_t inspect_card(DIR *card, deneb_sd_info_t *out, bool deep,
                                     field_t cid)
{
    int dir = dirfd(card);
    field_t value, saved;
    if (field(dir, "device/type", value) || strcmp(value, "SD") ||
        field(dir, "size", value) || !decimal(value, &out->sectors) ||
        !out->sectors || out->sectors > INT64_MAX / 512 ||
        field(dir, "device/cid", cid) || !valid_cid(cid))
        return DENEB_SD_UNKNOWN;
    if (out->sectors < SD_MIN_SECTORS)
        return DENEB_SD_TOO_SMALL;

    int receipt = receipt_field(saved);
    if (receipt < 0 || (!receipt && !valid_cid(saved)))
        return DENEB_SD_UNKNOWN;
    if (!receipt && strcmp(cid, saved))
        return DENEB_SD_CHANGED;
    if (field(dir, "ro", value))
        return DENEB_SD_UNKNOWN;
    if (strcmp(value, "0"))
        return !strcmp(value, "1") ? DENEB_SD_READ_ONLY : DENEB_SD_UNKNOWN;

    const char prefix[] = "mmcblk0p";
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(card);
        if (!entry) {
            if (errno)
                return DENEB_SD_UNKNOWN;
            break;
        }
        if (strncmp(entry->d_name, prefix, sizeof(prefix) - 1))
            continue;
        uint64_t index;
        const char *number = entry->d_name + sizeof(prefix) - 1;
        if (!decimal(number, &index) || !index || index > UINT32_MAX)
            return DENEB_SD_UNKNOWN;
        int part = openat(dir, entry->d_name, SD_READ | O_DIRECTORY);
        if (part < 0)
            return DENEB_SD_UNKNOWN;
        dev_t device;
        bool valid = !field(part, "partition", value) && !strcmp(value, number) &&
                     read_dev(part, &device) && !field(part, "ro", value);
        close(part);
        if (!valid || (strcmp(value, "0") && strcmp(value, "1")))
            return DENEB_SD_UNKNOWN;
        out->partitions++;
        if (strcmp(value, "0") || !writable_directory(SD_DATA, device, false) ||
            !writable_directory(SD_SPOOL, device, true))
            continue;
        if (out->data_partition)
            return DENEB_SD_UNKNOWN;
        out->data_partition = (unsigned)index;
    }
    if (!out->partitions && deep)
        return check_blank(dir, out->sectors);
    if (!out->data_partition)
        return DENEB_SD_NO_VOLUME;
    return receipt ? DENEB_SD_FIRST_USE : DENEB_SD_READY;
}

static deneb_sd_state_t inspect(deneb_sd_info_t *out, bool check_empty, field_t cid)
{
    deneb_sd_info_t info = {0};
    DIR *card = opendir(SD_SYS);
    deneb_sd_state_t state = DENEB_SD_UNKNOWN;
    if (card) {
        struct stat before, after;
        state = inspect_card(card, &info, check_empty, cid);
        if (fstat(dirfd(card), &before) || stat(SD_SYS, &after) ||
            before.st_dev != after.st_dev || before.st_ino != after.st_ino)
            state = DENEB_SD_UNKNOWN;
        closedir(card);
    } else if (errno == ENOENT)
        state = DENEB_SD_MISSING;
    if (out)
        *out = info;
    return state;
}

deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *out, bool check_empty)
{
    field_t cid;
    return inspect(out, check_empty, cid);
}

/* Publish a complete receipt without ever replacing an existing one.
 * Another process can win the race. Always check the published identity
 * and backing volume again before admitting work. */
static deneb_sd_state_t accept_first(void)
{
    field_t cid, current;
    deneb_sd_state_t state = inspect(NULL, false, cid);
    if (state != DENEB_SD_FIRST_USE)
        return state;
    if (mkdir(SD_SETTINGS, 0700) && errno != EEXIST)
        return DENEB_SD_UNKNOWN;
    int dir = settings_dir();
    if (dir < 0)
        return DENEB_SD_UNKNOWN;
    bool ok = false;
    char name[64];
    snprintf(name, sizeof(name), ".card-%ld.tmp", (long)getpid());
    int fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0) {
        bool written = write(fd, cid, 32) == 32 && !fsync(fd);
        if (!close(fd) && written &&
            inspect(NULL, false, current) == DENEB_SD_FIRST_USE &&
            !strcmp(cid, current))
            ok = !linkat(dir, name, dir, "card.cid", 0) || errno == EEXIST;
        if (unlinkat(dir, name, 0) || fsync(dir))
            ok = false;
    }
    close(dir);
    if (!ok)
        return DENEB_SD_UNKNOWN;
    return deneb_sd_inspect(NULL, false);
}

deneb_sd_state_t deneb_sd_prepare(void)
{
    int fd = deneb_background_action_share(SD_LOCK);
    if (fd < 0)
        return DENEB_SD_UNKNOWN;
    deneb_sd_state_t state = accept_first();
    close(fd);
    return state;
}

void deneb_sd_release(deneb_sd_lease_t *lease)
{
    if (lease->volume >= 0)
        close(lease->volume);
    if (lease->lock >= 0)
        close(lease->lock);
    *lease = (deneb_sd_lease_t)DENEB_SD_LEASE_INIT;
}

int deneb_sd_acquire(deneb_sd_lease_t *lease)
{
    *lease = (deneb_sd_lease_t)DENEB_SD_LEASE_INIT;
    lease->lock = deneb_background_action_share(SD_LOCK);
    if (lease->lock < 0)
        return -1;
    lease->volume = open(SD_DATA, SD_READ | O_DIRECTORY);
    struct stat pinned, current;
    if (lease->volume < 0 || accept_first() != DENEB_SD_READY ||
        fstat(lease->volume, &pinned) ||
        fstatat(AT_FDCWD, SD_DATA, &current, AT_SYMLINK_NOFOLLOW) ||
        pinned.st_dev != current.st_dev || pinned.st_ino != current.st_ino) {
        deneb_sd_release(lease);
        return -1;
    }
    return 0;
}
