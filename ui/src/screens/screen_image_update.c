/* SPDX-License-Identifier: MPL-2.0
 * Read-only discovery. Files are identified by content, never by name, with
 * the shared classifier. It reads headers and trailers, and hashes in full
 * only a file with the exact size and magic of a recorded UltiMaker
 * release. A Deneb file is authenticated with usign and the image's trusted
 * key before its record, metadata or payload is read. No result permits extraction,
 * installation or execution from here. The installed image offers the
 * files that may be installed to screen_image_install.c, which copies the
 * chosen file and decides again on that copy.
 */
#include "install_file.h"
#include "locale.h"
#include "screen_image_install.h"
#include "screen_mgr.h"
#include "ui_theme.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef DENEB_USB_MEDIA
#include "usb_child.h"
#include "usb_media.h"
#elif !defined(DENEB_USB_ROOTS)
#ifdef BACKEND_COMM_STUB
#define DENEB_USB_ROOTS "/dev/null"
#else
#define DENEB_USB_ROOTS "/mnt/sda1", "/mnt/usb", "/media/usb"
#endif
#endif
/* Authenticating a Deneb file reads all of it. Allow more time than the
 * other USB children: the printer time is estimated, not measured. */
#ifndef DENEB_UPDATE_SCAN_TIMEOUT_MS
#define DENEB_UPDATE_SCAN_TIMEOUT_MS 30000
#endif

enum { SCANNING = -2, UNDISPLAYED = -3, NO_DRIVE = -4, CHECKING = -5, UPDATE_LIMIT = 128 };
/* A result holds the number of recognized files in the low byte and a mask
 * of the install_file kinds found above it. */
enum { KIND_SHIFT = 8, COUNT_MASK = 0xff };
static atomic_int result;
/* Installable files of the last scan. The worker owns scan_choices until it
 * publishes result. offered belongs to the UI thread. */
static struct install_choice scan_choices[INSTALL_CHOICES], offered[INSTALL_CHOICES];
static int scan_choice_count, offered_count;

static bool scan_result_valid(int value)
{
    int count = value & COUNT_MASK, kinds = value >> KIND_SHIFT;
    return value >= 0 && count <= UPDATE_LIMIT && kinds < 1 << INSTALL_FILE_KINDS &&
           !(kinds & (1 << INSTALL_FILE_UNKNOWN | 1 << INSTALL_FILE_READ_ERROR)) && !count == !kinds;
}

/* Identification reads headers and trailers, so an oversized file
 * can still be named as one that does not fit this printer. */
static bool candidate_size(const struct stat *st)
{
    return S_ISREG(st->st_mode) && st->st_size > 80;
}

struct scan_totals {
    int kinds[INSTALL_FILE_KINDS];
    char installed[INSTALL_FILE_VERSION_SIZE];
    int newer, same, older;
};

/* Only a verified Deneb file for this board reaches here. The signed
 * 0.0.0 of a test image is not evidence of an older release. */
static void count_release(struct scan_totals *totals, const char *offered)
{
    if (!install_file_version_release(totals->installed) || !install_file_version_release(offered))
        return;
    switch (install_file_version_compare(totals->installed, offered)) {
    case 1: ++totals->newer; break;
    case 0: ++totals->same; break;
    case -1: ++totals->older; break;
    }
}

static int count_roots(const char *const *roots, size_t length, unsigned long long drive,
                       struct stat *opened_roots, struct scan_totals *totals)
{
    int count = 0, kinds = 0, remaining = UPDATE_LIMIT;
    scan_choice_count = 0;
    for (size_t i = 0; i < length; ++i) {
        int fd = open(roots[i], O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) {
            if (!drive && errno == ENOENT)
                continue;
            return -1;
        }
        if (opened_roots && fstat(fd, &opened_roots[i])) {
            close(fd);
            return -1;
        }
#ifdef DENEB_USB_MEDIA
        if (usb_media_id(fd) != drive) {
            close(fd);
            return -1;
        }
#endif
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
            /* A failed open, stat or trailer read marks the whole scan
             * incomplete, and so does a read error in the header or the
             * hash of a file of a recorded UltiMaker size. Other files that
             * cannot be identified are unknown and not counted. */
            char marker[8];
            const off_t trailer = sizeof(marker) + 64;
            if (!candidate_size(&st))
                continue;
            int file = openat(fd, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            if (file < 0) {
                count = -1;
                break;
            }
            struct stat opened;
            bool valid = !fstat(file, &opened) && candidate_size(&opened) &&
                opened.st_dev == st.st_dev && opened.st_ino == st.st_ino &&
                opened.st_size == st.st_size &&
#ifdef DENEB_USB_MEDIA
                usb_media_on_mount(file) &&
#endif
                pread(file, marker, sizeof(marker), st.st_size - trailer) == sizeof(marker);
            enum install_file_kind kind = valid ? install_file_identify(file, (uint64_t)st.st_size)
                                                : INSTALL_FILE_UNKNOWN;
            /* The classifier checks the signature before it reads the
             * record, metadata or payload of a Deneb file. A check that cannot run gives no
             * verdict: the scan is incomplete. */
            if (kind == INSTALL_FILE_DENEB_UNVERIFIED) {
                struct install_file_usign usign = {DENEB_USIGN, DENEB_UPDATE_KEY, false};
                const struct install_file_verifier verifier = {install_file_usign_verify, &usign};
                struct install_file_report report;
                kind = install_file_classify(file, &verifier, &report);
                if (usign.error)
                    kind = INSTALL_FILE_READ_ERROR;
                else if (totals && kind == INSTALL_FILE_DENEB_SIGNED_VALID)
                    count_release(totals, report.os);
            }
            close(file);
            if (!valid || kind == INSTALL_FILE_READ_ERROR) {
                count = -1;
                break;
            }
            if (kind != INSTALL_FILE_UNKNOWN) {
                ++count;
                kinds |= 1 << kind;
                if (totals)
                    ++totals->kinds[kind];
                /* Remember the first few that may be installed. */
                if (install_choice_kind(kind) && scan_choice_count < INSTALL_CHOICES && install_choice_name(name)) {
                    struct install_choice *choice = &scan_choices[scan_choice_count++];
                    *choice = (struct install_choice){.kind = kind, .root = drive ? NULL : roots[i], .drive = drive};
                    snprintf(choice->name, sizeof(choice->name), "%s", name);
                }
            }
        }
#ifdef DENEB_USB_MEDIA
        if (usb_media_id(fd) != drive)
            count = -1;
#endif
        if (closedir(dir) || count < 0)
            return -1;
    }
    return count | kinds << KIND_SHIFT;
}

#ifdef DENEB_USB_MEDIA
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
/* A private scan for the installed Web worker. Only content verdicts
 * cross the pipe. Never return a path, drive ID or install choice. */
int usb_web_updates_child(bool versions)
{
    int root = usb_media_import_root();
    if (root < 0)
        return root == USB_MEDIA_BUSY ? 3 : 2;
    unsigned long long drive = usb_media_id(root);
    char dir[64];
    snprintf(dir, sizeof(dir), "/proc/self/fd/%d/.", root);
    const char *path = dir;
    struct scan_totals scan = {0};
    if (versions)
        install_file_read_version(DENEB_VERSION_FILE, scan.installed);
    int result = drive ? count_roots(&path, 1, drive, NULL, &scan) : -1;
    usb_media_import_done(root);
    const int *totals = scan.kinds;
    if (!scan_result_valid(result) || totals[INSTALL_FILE_DENEB_UNVERIFIED])
        return 1;

    /* Keep the original six-field response for older Web workers. If
     * the running version changed during a scan, discard all ordering. */
    char order[80] = "";
    if (versions) {
        char current[INSTALL_FILE_VERSION_SIZE];
        if (!install_file_read_version(DENEB_VERSION_FILE, current) || strcmp(current, scan.installed))
            scan.newer = scan.same = scan.older = 0;
        int unordered = totals[INSTALL_FILE_DENEB_SIGNED_VALID] - scan.newer - scan.same - scan.older;
        int len = snprintf(order, sizeof(order), ",\"newer\":%d,\"same\":%d,\"older\":%d,\"unordered\":%d",
                           scan.newer, scan.same, scan.older, unordered);
        if (len <= 0 || (size_t)len >= sizeof(order))
            return 1;
    }
    char reply[192];
    int n = snprintf(reply, sizeof(reply),
        "{\"signed\":%d,\"bad_signature\":%d,\"wrong_board\":%d,\"stock\":%d,\"raw\":%d,\"legacy\":%d%s}",
        totals[INSTALL_FILE_DENEB_SIGNED_VALID], totals[INSTALL_FILE_DENEB_BAD_SIGNATURE],
        totals[INSTALL_FILE_WRONG_BOARD_OR_LAYOUT], totals[INSTALL_FILE_STOCK_ULTIMAKER],
        totals[INSTALL_FILE_RAW_OPENWRT], totals[INSTALL_FILE_LEGACY_DENEB_PACKAGE], order);
    return n <= 0 || (size_t)n >= sizeof(reply) || write(STDOUT_FILENO, reply, n) != n;
}
#endif

struct choice_packet {
    int count, kinds[INSTALL_CHOICES];
    char names[INSTALL_CHOICES][INSTALL_NAME];
};

/* Never publish this mount. Acquire a separate detached
 * read-only mount in the same kind of short-lived child for this scan. */
int usb_update_child(const char *drive)
{
    char root[64];
    unsigned long long expected = usb_media_root(drive, root, sizeof(root));
    if (!expected)
        return 1;
    const char *path = root;
    int count = count_roots(&path, 1, expected, NULL, NULL);
    /* A second packet names the files that may be installed. */
    struct choice_packet packet = {.count = scan_choice_count};
    for (int i = 0; i < scan_choice_count; ++i) {
        packet.kinds[i] = scan_choices[i].kind;
        memcpy(packet.names[i], scan_choices[i].name, INSTALL_NAME);
    }
    return count < 0 || send(STDOUT_FILENO, &count, sizeof(count), MSG_NOSIGNAL | MSG_DONTWAIT)
        != sizeof(count) || send(STDOUT_FILENO, &packet, sizeof(packet), MSG_NOSIGNAL | MSG_DONTWAIT)
        != sizeof(packet);
}

static unsigned long long update_drive;
static pid_t update_pending;
static atomic_bool update_cancel;

/* Every named file must be a kind the count reports, with a plain name. */
static bool choices_valid(const struct choice_packet *packet, int count)
{
    if (packet->count < 0 || packet->count > INSTALL_CHOICES)
        return false;
    for (int i = 0; i < packet->count; ++i)
        if (!install_choice_kind(packet->kinds[i]) || !(count >> KIND_SHIFT & 1 << packet->kinds[i]) ||
            !memchr(packet->names[i], 0, INSTALL_NAME) || !install_choice_name(packet->names[i]))
            return false;
    return true;
}

static int count_candidates(void)
{
    char id[32];
    snprintf(id, sizeof(id), "%llu", update_drive);
    char *const args[] = {"deneb-ui", "--scan-usb-updates", id, NULL};
    scan_choice_count = 0;
    int fd = usb_child_scan_for(args, &update_pending, &update_cancel, DENEB_UPDATE_SCAN_TIMEOUT_MS);
    if (fd < 0)
        return -1;
    int count;
    struct choice_packet packet;
    bool ok = recv(fd, &count, sizeof(count), MSG_DONTWAIT | MSG_TRUNC) == sizeof(count) &&
              scan_result_valid(count) &&
              recv(fd, &packet, sizeof(packet), MSG_DONTWAIT | MSG_TRUNC) == sizeof(packet) &&
              choices_valid(&packet, count);
    close(fd);
    if (!ok)
        return -1;
    for (int i = 0; i < packet.count; ++i) {
        scan_choices[i] = (struct install_choice){.kind = packet.kinds[i], .drive = update_drive};
        memcpy(scan_choices[i].name, packet.names[i], INSTALL_NAME);
    }
    scan_choice_count = packet.count;
    return count;
}

static void cancel_update(void)
{
    if (atomic_load(&result) == CHECKING)
        atomic_store(&result, -1);
    atomic_store(&update_cancel, true);
    usb_media_lookup_end();
}
#else
static int count_candidates(void)
{
    static const char *const roots[] = { DENEB_USB_ROOTS };
    enum { ROOT_COUNT = sizeof(roots) / sizeof(*roots) };
    struct stat scanned[ROOT_COUNT] = {0};
    int count = count_roots(roots, ROOT_COUNT, 0, scanned, NULL);
    if (count < 0)
        return -1;
    /* A reader can finish on a detached directory. Recheck all names
     * after the last scan, including paths absent when we reached them. */
    for (size_t i = 0; i < ROOT_COUNT; ++i) {
        struct stat current;
        if (lstat(roots[i], &current)) {
            if (!scanned[i].st_mode && errno == ENOENT)
                continue;
            return -1;
        }
        if (!S_ISDIR(scanned[i].st_mode) || !S_ISDIR(current.st_mode) ||
            current.st_dev != scanned[i].st_dev || current.st_ino != scanned[i].st_ino)
            return -1;
    }
    return count;
}
#endif

/* One detached reader. Slow media must never block the UI, and a result
 * arriving after the operator leaves must not touch the old LVGL objects. */
static bool requested;
static int displayed;
static lv_obj_t *label, *notice, *scan_button;
#ifndef DENEB_RAM_PREVIEW
/* The installed image offers the files it may install. A RAM preview never
 * installs. */
#define OFFER_INSTALL 1
static lv_obj_t *install_button;

static void open_installer(lv_event_t *event)
{
    (void)event;
    if (offered_count > 0)
        image_install_offer(offered, offered_count);
}

static void offer(int count)
{
    /* A published result means the worker has finished with the list. */
    offered_count = 0;
    if (count >= 0) {
        offered_count = scan_choice_count;
        memcpy(offered, scan_choices, sizeof(offered));
    }
    if (offered_count > 0)
        lv_obj_remove_state(install_button, LV_STATE_DISABLED);
    else
        lv_obj_add_state(install_button, LV_STATE_DISABLED);
}
#endif

/* Name each refused kind found. UltiMaker firmware is a return to stock,
 * so it replaces the notice with a red warning. Nothing here installs: the
 * install screen copies the chosen file and decides on that copy. */
static void show_found(int found)
{
    static const struct { enum install_file_kind kind; const char *key; } refused[] = {
        {INSTALL_FILE_DENEB_BAD_SIGNATURE, "update.bad_signature"},
        {INSTALL_FILE_WRONG_BOARD_OR_LAYOUT, "update.wrong_board"},
        {INSTALL_FILE_RAW_OPENWRT, "update.openwrt"},
        {INSTALL_FILE_LEGACY_DENEB_PACKAGE, "update.legacy"},
    };
    char text[512];
    int kinds = found >> KIND_SHIFT;
    int used = snprintf(text, sizeof(text), "%s  %d", locale_get("update.count"), found & COUNT_MASK);
    /* A valid signature only names the file. Installation stays off. */
    if (kinds & 1 << INSTALL_FILE_DENEB_SIGNED_VALID && used >= 0 && (size_t)used < sizeof(text))
        used += snprintf(text + used, sizeof(text) - (size_t)used, "\n%s", locale_get("update.signed"));
    const char *separator = "\n";
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i) {
        if (!(kinds & 1 << refused[i].kind) || used < 0 || (size_t)used >= sizeof(text))
            continue;
        used += snprintf(text + used, sizeof(text) - (size_t)used, "%s%s%s", separator,
                         *separator == '\n' ? locale_get("update.refused") : "",
                         locale_get(refused[i].key));
        separator = ", ";
    }
    lv_label_set_text(label, text);
    if (kinds & 1 << INSTALL_FILE_STOCK_ULTIMAKER) {
        lv_label_set_text(notice, locale_get("update.stock_warning"));
        lv_obj_set_style_text_color(notice, lv_color_hex(UI_COLOR_DANGER), 0);
    }
}

static void place_notice(void)
{
    lv_obj_align_to(notice, label, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 12);
}

static void *read_usb(void *unused)
{
    (void)unused;
    atomic_store(&result, count_candidates());
    return NULL;
}

static void start_reader(void)
{
#ifdef DENEB_USB_MEDIA
    /* A cold identity helper may need many UI ticks. Keep checking, before
     * opening any volume, until it answers or the lookup gives up. */
    update_drive = 0;
    usb_lookup_t lookup = usb_media_lookup(&update_drive);
    if (lookup == USB_LOOKUP_PENDING)
        return;
    if (lookup == USB_LOOKUP_FAILED || !update_drive) {
        atomic_store(&result, lookup == USB_LOOKUP_READY ? NO_DRIVE : -1);
        return;
    }
    atomic_store(&update_cancel, false);
#endif
    atomic_store(&result, SCANNING);
    pthread_t worker;
    if (pthread_create(&worker, NULL, read_usb, NULL))
        atomic_store(&result, -1);
    else
        pthread_detach(worker);
}

static void refresh_scan(void)
{
#ifdef DENEB_USB_MEDIA
    if (atomic_load(&result) == CHECKING)
        start_reader();
#endif
    int count = atomic_load(&result);
#ifdef DENEB_USB_MEDIA
    if (count != SCANNING)
        usb_child_finished(&update_pending);
    if (requested && count >= 0) {
        unsigned long long drive = update_drive;
        usb_lookup_t lookup = usb_media_lookup(&drive);
        /* Wait for a late identity reply, but never publish a new
         * count before the disk is confirmed again. */
        if (lookup == USB_LOOKUP_PENDING)
            return;
        if (lookup == USB_LOOKUP_FAILED || drive != update_drive) {
            count = lookup == USB_LOOKUP_READY && !drive ? NO_DRIVE : -1;
            atomic_store(&result, count);
        }
    }
#endif
    if (count == displayed)
        return;
    displayed = count;
#ifdef OFFER_INSTALL
    offer(requested ? count : -1);
#endif
    lv_label_set_text(notice, locale_get("update.disabled"));
    lv_obj_set_style_text_color(notice, lv_color_hex(UI_COLOR_WARN), 0);
    if (count == SCANNING || count == CHECKING) {
        lv_obj_add_state(scan_button, LV_STATE_DISABLED);
        lv_label_set_text(label, locale_get("update.scanning"));
        place_notice();
        return;
    }
    lv_obj_remove_state(scan_button, LV_STATE_DISABLED);
    if (!requested)
        lv_label_set_text(label, locale_get("update.hint"));
#ifdef DENEB_USB_MEDIA
    else if (count == NO_DRIVE)
        lv_label_set_text(label, locale_get("preview.no_usb"));
#endif
    else if (count < 0)
        lv_label_set_text(label, locale_get("update.incomplete"));
    else
        show_found(count);
    place_notice();
}

static void scan_usb(lv_event_t *event)
{
    (void)event;
    /* Only this UI thread can start a reader. Leaving the screen never
     * resets SCANNING, and the worker publishes exactly once, at exit. */
    int count = atomic_load(&result);
    if (count == SCANNING || count == CHECKING)
        return;
    requested = true;
    displayed = UNDISPLAYED;
#ifdef DENEB_USB_MEDIA
    /* This page polls while it shows a count. The stick may have changed
     * since its last request, so scan only a drive read after this tap. */
    usb_media_lookup_fresh();
    atomic_store(&result, CHECKING);
#else
    start_reader();
#endif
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
    lv_obj_set_width(label, 292);
    lv_obj_set_style_text_font(label, &deneb_font_12, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 2, 30);
    notice = lv_label_create(screen);
    lv_label_set_text(notice, locale_get("update.disabled"));
    lv_obj_set_width(notice, 292);
    lv_obj_set_style_text_font(notice, &deneb_font_12, 0);
    lv_obj_set_style_text_color(notice, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_align(notice, LV_ALIGN_TOP_LEFT, 2, 70);
#ifdef OFFER_INSTALL
    scan_button = ui_create_btn(screen, 142, 40, locale_get("update.rescan"),
                                &deneb_font_14, UI_BTN_DEFAULT, scan_usb, NULL, NULL);
    lv_obj_align(scan_button, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    install_button = ui_create_btn(screen, 142, 40, locale_get("install.open"),
                                   &deneb_font_14, UI_BTN_PRIMARY, open_installer, NULL, NULL);
    lv_obj_align(install_button, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    offer(-1);
#else
    scan_button = ui_create_btn(screen, 292, 40, locale_get("update.rescan"),
                                &deneb_font_14, UI_BTN_DEFAULT, scan_usb, NULL, NULL);
    lv_obj_align(scan_button, LV_ALIGN_BOTTOM_MID, 0, 0);
#endif
    return screen;
}

#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
/* Feed the same result presenter without opening a USB drive. */
static lv_obj_t *scan_example(void)
{
    lv_obj_t *screen = update_create();
    show_found(2 | ((1 << INSTALL_FILE_STOCK_ULTIMAKER |
                     1 << INSTALL_FILE_LEGACY_DENEB_PACKAGE) << KIND_SHIFT));
    place_notice();
    return screen;
}

const screen_ops_t screen_scan_example = {
    .name = "maintenance.update_firmware", .create = scan_example, .show_back = true
};
#endif

const screen_ops_t screen_update = {
    .name = "maintenance.update_firmware", .create = update_create, .show_back = true,
#ifdef DENEB_USB_MEDIA
    .destroy = cancel_update,
#endif
    .refresh = refresh_scan, .refresh_period_ms = 250,
};
