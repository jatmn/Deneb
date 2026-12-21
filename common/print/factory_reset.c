/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "factory_reset.h"
#include "admin_settings.h"
#include "background_action.h"
#include "material_catalog.h"
#include "print_history.h"
#include "print_record.h"
#include "print_job_file.h"
#include "print_usb_stage.h"
#include "sd_card.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef DENEB_ADMIN_ROOT
#define DENEB_ADMIN_ROOT ""
#endif
#ifndef DENEB_SD_ROOT
#define DENEB_SD_ROOT ""
#endif
#define LOCK DENEB_ADMIN_ROOT "/tmp/deneb-maintenance.lock"
#define MOUNTS DENEB_ADMIN_ROOT "/proc/self/mounts"
#define UPPER DENEB_ADMIN_ROOT "/overlay/upper"
#define ROM DENEB_ADMIN_ROOT "/rom"
#define DISKSEQ DENEB_SD_ROOT "/sys/class/block/mmcblk0/diskseq"
#define CARD DENEB_SD_ROOT DENEB_PRINT_JOB_LOCAL_SCAN_DIR
#define DIR_FLAGS (O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)
#define MAX_DEPTH 32

typedef bool (*match_fn)(const char *name);

static bool any(const char *name)
{
    (void)name;
    return true;
}

static bool starts(const char *name, const char *prefix)
{
    return !strncmp(name, prefix, strlen(prefix));
}

/* The history file and its staging and quarantine names (print_history.c),
 * and the job records with their staging names (print_record.c). */
static bool history(const char *name)
{
    size_t n = strlen(name);
    return !strcmp(name, DENEB_HISTORY_NAME) ||
           !strcmp(name, DENEB_PRINT_RECORD_ACTIVE) ||
           !strcmp(name, "." DENEB_PRINT_RECORD_ACTIVE ".tmp") ||
           !strcmp(name, DENEB_PRINT_RECORD_INTERRUPTED) ||
           !strcmp(name, "." DENEB_PRINT_RECORD_INTERRUPTED ".tmp") ||
           starts(name, DENEB_HISTORY_NAME ".corrupt-") ||
           (starts(name, "." DENEB_HISTORY_NAME ".") && n > 4 && !strcmp(name + n - 4, ".tmp"));
}

static bool clear(int dir, int depth, match_fn match);

/* One scan of dir. Returns the number of entries removed, or -1. Never
 * follows a link or enters another filesystem. */
static int sweep(int dir, int depth, match_fn match)
{
    struct stat top;
    int scan = openat(dir, ".", DIR_FLAGS);
    if (scan < 0 || fstat(scan, &top)) {
        if (scan >= 0)
            close(scan);
        return -1;
    }
    DIR *entries = fdopendir(scan);
    if (!entries) {
        close(scan);
        return -1;
    }
    int removed = 0;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(entries);
        if (!e) {
            if (errno)
                removed = -1;
            break;
        }
        const char *name = e->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..") || !match(name))
            continue;
        struct stat st;
        bool ok = !fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW);
        if (ok && S_ISDIR(st.st_mode)) {
            int child = st.st_dev == top.st_dev && depth < MAX_DEPTH ?
                        openat(dir, name, DIR_FLAGS) : -1;
            ok = child >= 0 && clear(child, depth + 1, any);
            if (child >= 0)
                close(child);
            ok = ok && !unlinkat(dir, name, AT_REMOVEDIR);
        } else if (ok) {
            ok = !unlinkat(dir, name, 0);
        }
        if (!ok) {
            removed = -1;
            break;
        }
        ++removed;
    }
    closedir(entries);
    return removed;
}

/* Repeat until a scan finds nothing to remove. The directory stays. */
static bool clear(int dir, int depth, match_fn match)
{
    for (int pass = 0; pass < 3; ++pass) {
        int removed = sweep(dir, depth, match);
        if (removed <= 0)
            return !removed;
    }
    return false;
}

static bool clear_named(int volume, const char *name)
{
    int dir = openat(volume, name, DIR_FLAGS);
    if (dir < 0)
        return errno == ENOENT;
    bool ok = clear(dir, 0, any) && !fsync(dir);
    close(dir);
    return ok;
}

/* Remove only an abandoned USB staging file, by the importer's own rule,
 * then its folder if nothing else is in it. Anything else under that
 * name belongs to someone else and stays. */
static bool clear_usb_stage(int volume)
{
    int dir = deneb_print_job_usb_stage_reclaim(volume);
    if (dir < 0)
        return errno == ENOENT || errno == ENOTDIR || errno == ELOOP || errno == EXDEV;
    bool ok = !fsync(dir);
    close(dir);
    return (!unlinkat(volume, DENEB_PRINT_JOB_USB_STAGE_NAME, AT_REMOVEDIR) ||
            errno == ENOTEMPTY || errno == EEXIST) && ok;
}

/* The caller, not another process, must hold the lock exclusively. A shared
 * probe fails with EWOULDBLOCK only while an exclusive owner exists. */
static bool locked(void)
{
    int probe = deneb_background_action_share(LOCK);
    if (probe >= 0) {
        close(probe);
        return false;
    }
    return errno == EWOULDBLOCK;
}

static uint64_t disk_sequence(void)
{
    char text[24];
    int fd = open(DISKSEQ, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return 0;
    ssize_t n = read(fd, text, sizeof(text) - 1);
    close(fd);
    if (n <= 0 || text[0] < '1' || text[0] > '9')
        return 0;
    text[n] = 0;
    char *end;
    errno = 0;
    unsigned long long value = strtoull(text, &end, 10);
    return errno || (*end && strcmp(end, "\n")) ? 0 : value;
}

static uint64_t card_token(void)
{
    uint64_t seq = disk_sequence();
    if (!seq || deneb_sd_inspect(NULL, false) != DENEB_SD_READY || disk_sequence() != seq)
        return 0;
    return seq;
}

/* The accepted card's data volume, pinned and checked against the token. */
static int card_volume(uint64_t card)
{
    int volume = open(CARD, DIR_FLAGS);
    if (volume < 0)
        return -1;
    struct stat pinned, now;
    if (card_token() != card || fstat(volume, &pinned) ||
        stat(CARD, &now) || pinned.st_dev != now.st_dev || pinned.st_ino != now.st_ino) {
        close(volume);
        return -1;
    }
    return volume;
}

static bool erase_card(enum deneb_reset_step step, uint64_t card)
{
    int volume = card_volume(card);
    if (volume < 0)
        return false;
    bool ok;
    switch (step) {
    case DENEB_RESET_PRINT_FILES:
        ok = clear_named(volume, DENEB_PRINT_JOB_SPOOL_NAME) &&
             clear_usb_stage(volume) &&
             (!unlinkat(volume, ".deneb-web-receipts", 0) || errno == ENOENT);
        break;
    case DENEB_RESET_PRINT_HISTORY:
        ok = clear(volume, 0, history);
        break;
    case DENEB_RESET_MATERIAL_CATALOG:
        ok = clear_named(volume, DENEB_MATERIAL_CATALOG_NAME);
        break;
    default:
        ok = clear_named(volume, "deneb-logs");
        break;
    }
    ok = !fsync(volume) && ok;
    close(volume);
    return ok && card_token() == card;
}

/* OpenWrt mounts the flash overlay on / with this upper directory. Refuse
 * a RAM system or any other root. The last mount on / is the visible one. */
static int open_upper(void)
{
    FILE *mounts = fopen(MOUNTS, "re");
    if (!mounts)
        return -1;
    char line[512];
    bool overlay = false;
    while (fgets(line, sizeof(line), mounts)) {
        char dir[64], type[16], options[384];
        if (sscanf(line, "%*s %63s %15s %383s", dir, type, options) != 3 || strcmp(dir, "/"))
            continue;
        char wrapped[sizeof(options) + 2];
        snprintf(wrapped, sizeof(wrapped), ",%s,", options);
        overlay = !strcmp(type, "overlay") && strstr(wrapped, ",upperdir=/overlay/upper,");
    }
    fclose(mounts);
    return overlay ? open(UPPER, DIR_FLAGS) : -1;
}

static bool absent(int dir, const char *name)
{
    struct stat st;
    return fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) && errno == ENOENT;
}

static bool has_overlay(void)
{
    int upper = open_upper();
    if (upper < 0)
        return false;
    close(upper);
    return true;
}

/* The image's own root entry, which image/files/etc/shadow sets to the
 * default password. Only a set, unlocked hash is checked here. */
static bool image_root_entry(void)
{
    FILE *shadow = fopen(ROM "/etc/shadow", "re");
    if (!shadow)
        return false;
    bool ok = false;
    char line[256];
    while (fgets(line, sizeof(line), shadow)) {
        if (starts(line, "root:")) {
            size_t n = strcspn(line + 5, ":\n");
            ok = n > 1 && line[5] != '*' && line[5] != '!' && line[5 + n] == ':';
            break;
        }
    }
    fclose(shadow);
    return ok;
}

static bool image_web_visible(void)
{
    char target[32];
    ssize_t n = readlink(ROM "/www/deneb", target, sizeof(target));
    return n == sizeof("../usr/share/deneb/www") - 1 &&
           !memcmp(target, "../usr/share/deneb/www", (size_t)n);
}

static bool image_needs_setup(void)
{
    int rom = open(ROM, DIR_FLAGS);
    if (rom < 0)
        return false;
    bool ok = absent(rom, "etc/deneb/setup-v1.complete");
    close(rom);
    return ok;
}

/* No established safe command restores the controller's stored settings
 * (no M502/M500 path). No image build supplies one; host tests may. With
 * apply false it only reports whether the step can run. */
#ifdef DENEB_RESET_CONTROLLER_FIXTURE
bool deneb_reset_controller_fixture(bool apply);
#define controller_defaults deneb_reset_controller_fixture
#else
static bool controller_defaults(bool apply)
{
    (void)apply;
    return false;
}
#endif

/* Every read-only precondition, checked before the prompt offers Confirm
 * and again under the lock before the first step changes anything. */
uint64_t deneb_factory_reset_card(void)
{
    if (!controller_defaults(false) || !has_overlay() || !image_root_entry() ||
        !image_web_visible() || !image_needs_setup())
        return 0;
    return card_token();
}

/* Like OpenWrt's firstboot on a mounted overlay, but through the filesystem
 * only. The next start runs from the read-only defaults and first-boot
 * scripts again. Nothing writes a flash device. */
static bool linux_defaults(void)
{
    int upper = open_upper();
    if (upper < 0)
        return false;
    bool ok = clear(upper, 0, any) && !syncfs(upper);
    close(upper);
    return ok;
}

/* The overlay keeps none of these, so the image's defaults apply. */
static bool upper_lacks(const char *a, const char *b)
{
    int upper = open_upper();
    if (upper < 0)
        return false;
    bool ok = absent(upper, a) && (!b || absent(upper, b));
    close(upper);
    return ok;
}

bool deneb_factory_reset_step(enum deneb_reset_step step, uint64_t card)
{
    if (!card || !locked())
        return false;
    switch (step) {
    case DENEB_RESET_SSH_OFF:
        return deneb_reset_ssh_off();
    case DENEB_RESET_PRINTER_DEFAULTS:
        return controller_defaults(true);
    case DENEB_RESET_PRINT_FILES:
    case DENEB_RESET_PRINT_HISTORY:
    case DENEB_RESET_MATERIAL_CATALOG:
    case DENEB_RESET_LOGS:
        return erase_card(step, card);
    case DENEB_RESET_LINUX_DEFAULTS:
        return linux_defaults();
    case DENEB_RESET_SSH_PASSWORD:
        return upper_lacks("etc/shadow", NULL) && image_root_entry();
    case DENEB_RESET_WEB_DEFAULTS:
        /* Web pages visible, no Web sign-in settings or TLS identity kept. */
        return upper_lacks("www/deneb", "etc/deneb") && image_web_visible();
    case DENEB_RESET_REQUIRE_SETUP:
        return upper_lacks("etc/deneb/setup-v1.complete", NULL) && image_needs_setup();
    case DENEB_RESET_RESTART:
        return deneb_reset_restart();
    }
    return false;
}
