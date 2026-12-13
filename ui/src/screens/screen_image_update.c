/* SPDX-License-Identifier: MPL-2.0
 * Read-only discovery. A trailer marker alone proves neither authenticity
 * nor board compatibility. Never extract, install or run a file from here.
 */
#include "locale.h"
#include "screen_mgr.h"
#include "ui_theme.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef DENEB_USB_ROOTS
#ifdef BACKEND_COMM_STUB
#define DENEB_USB_ROOTS "/dev/null"
#else
#define DENEB_USB_ROOTS "/mnt/sda1", "/mnt/usb", "/media/usb"
#endif
#endif

/* Same outer size limits as the offline image checker. */
static bool candidate_size(const struct stat *st)
{
    return S_ISREG(st->st_mode) && st->st_size > 80 && st->st_size <= 0x1f30000;
}

static int count_candidates(void)
{
    static const char *const roots[] = { DENEB_USB_ROOTS };
    int count = 0, remaining = 128;
    for (size_t i = 0; i < sizeof(roots) / sizeof(*roots); ++i) {
        int fd = open(roots[i], O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) {
            if (errno == ENOENT)
                continue;
            return -1;
        }
        DIR *dir = fdopendir(fd);
        if (!dir) {
            close(fd);
            return -1;
        }
        for (;;) {
            errno = 0;
            struct dirent *entry = readdir(dir);
            if (!entry) {
                if (errno)
                    count = -1;
                break;
            }
            const char *name = entry->d_name;
            if (!strcmp(name, ".") || !strcmp(name, ".."))
                continue;
            struct stat st;
            if (--remaining < 0 || fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW)) {
                count = -1;
                break;
            }
            char marker[8];
            const off_t trailer = sizeof(marker) + 64;
            if (!candidate_size(&st))
                continue;
            int file = openat(fd, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            if (file < 0) {
                count = -1;
                break;
            }
            bool valid = !fstat(file, &st) && candidate_size(&st) &&
                pread(file, marker, sizeof(marker), st.st_size - trailer) == sizeof(marker);
            close(file);
            if (!valid) {
                count = -1;
                break;
            }
            if (!memcmp(marker, "DENEB002", sizeof(marker)))
                ++count;
        }
        closedir(dir);
        if (count < 0)
            break;
    }
    return count;
}

/* One detached reader. Slow media must never block the UI, and a result
 * arriving after the operator leaves must not touch the old LVGL objects. */
enum { SCANNING = -2, UNDISPLAYED = -3 };
static atomic_int result;
static bool requested;
static int displayed;
static lv_obj_t *label, *scan_button;

static void *read_usb(void *unused)
{
    (void)unused;
    atomic_store(&result, count_candidates());
    return NULL;
}

static void refresh_scan(void)
{
    int count = atomic_load(&result);
    if (count == displayed)
        return;
    displayed = count;
    if (count == SCANNING) {
        lv_obj_add_state(scan_button, LV_STATE_DISABLED);
        lv_label_set_text(label, locale_get("update.scanning"));
        return;
    }
    lv_obj_remove_state(scan_button, LV_STATE_DISABLED);
    if (!requested)
        lv_label_set_text(label, locale_get("update.hint"));
    else if (count < 0)
        lv_label_set_text(label, locale_get("update.incomplete"));
    else
        lv_label_set_text_fmt(label, "%s  %d", locale_get("update.count"), count);
}

static void scan_usb(lv_event_t *event)
{
    (void)event;
    /* Only this UI thread can start a reader. Leaving the screen never
     * resets SCANNING, and the worker publishes exactly once, at exit. */
    if (atomic_load(&result) == SCANNING)
        return;
    requested = true;
    displayed = UNDISPLAYED;
    atomic_store(&result, SCANNING);
    pthread_t worker;
    if (pthread_create(&worker, NULL, read_usb, NULL))
        atomic_store(&result, -1);
    else
        pthread_detach(worker);
    refresh_scan();
}

static lv_obj_t *update_create(void)
{
    lv_obj_t *screen = ui_create_screen(10, 0, false);
    lv_obj_t *version = lv_label_create(screen);
    lv_label_set_text_fmt(version, "%s  %s", locale_get("about.version"), DENEB_VERSION);
    lv_obj_set_width(version, 292);
    lv_label_set_long_mode(version, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_color(version, lv_color_hex(UI_COLOR_CYAN), 0);
    lv_obj_align(version, LV_ALIGN_TOP_LEFT, 2, 4);
    requested = false;
    displayed = UNDISPLAYED;
    label = lv_label_create(screen);
    lv_obj_set_style_text_color(label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 2, 36);
    lv_obj_t *notice = lv_label_create(screen);
    lv_label_set_text(notice, locale_get("update.disabled"));
    lv_obj_set_width(notice, 292);
    lv_obj_set_style_text_color(notice, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_align(notice, LV_ALIGN_TOP_LEFT, 2, 70);
    scan_button = ui_create_btn(screen, 292, 40, locale_get("update.rescan"),
                                &deneb_font_14, UI_BTN_DEFAULT, scan_usb, NULL, NULL);
    lv_obj_align(scan_button, LV_ALIGN_BOTTOM_MID, 0, 0);
    return screen;
}

const screen_ops_t screen_update = {
    .name = "maintenance.update_firmware", .create = update_create, .show_back = true,
    .refresh = refresh_scan, .refresh_period_ms = 250,
};
