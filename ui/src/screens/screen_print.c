/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Print screen - file browser + print control. LVGL v9.
 * Wired to backend ZMQ IPC.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "backend_comm.h"
#include "print_job_file.h"
#include "print_preview.h"
#include "preview_menu.h"
#ifdef DENEB_RAM_PREVIEW
#include "usb_media.h"
#include "usb_child.h"
#include <pthread.h>
#include <spawn.h>
#include <sys/socket.h>
static unsigned long long listed_drive;
static bool scanning, discard_scan, retry_listing, retry_review;
static bool start_scan(const char *name);
static bool listing_blocked(void);
static void populate_usb_list(unsigned long long drive);
#endif
#include "misc/cache/instance/lv_image_cache.h"
#include "print_state_rules.h"
#include "print_utf8.h"
#ifdef DENEB_IMAGE_STORAGE
#include "storage_prompt.h"
#endif
#include "ui_theme.h"
#include "lvgl.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_obj_t *print_screen = NULL;
static lv_obj_t *file_list = NULL;
static lv_obj_t *status_msg = NULL;
static lv_obj_t *preview_label = NULL;
#ifndef DENEB_RAM_PREVIEW
static lv_obj_t *time_left_label = NULL;
#endif

#define MAX_FILES 32
#define MAX_FILENAME 64
#define MAX_FILE_PATH 128

static char selected_path[MAX_FILE_PATH];
static char selected_name[MAX_FILENAME];
static lv_obj_t *file_buttons[MAX_FILES];
static int selected_idx = -1;

extern const screen_ops_t screen_material;

typedef struct {
    char name[MAX_FILENAME];
    char path[MAX_FILE_PATH];
} print_file_entry_t;

static print_file_entry_t *file_entries = NULL;
static int file_count = 0;

#ifndef DENEB_RAM_PREVIEW
static void set_label_if_changed(lv_obj_t *label, const char *text)
{
    const char *current = lv_label_get_text(label);
    if (!current || strcmp(current, text) != 0)
        lv_label_set_text(label, text);
}

static void format_duration(int seconds, char *out, size_t out_sz)
{
    int hours;
    int minutes;

    if (!out || out_sz == 0)
        return;
    if (seconds <= 0) {
        snprintf(out, out_sz, "--:--");
        return;
    }

    hours = seconds / 3600;
    minutes = (seconds % 3600) / 60;
    if (hours > 0)
        snprintf(out, out_sz, "%d:%02d", hours, minutes);
    else
        snprintf(out, out_sz, "%d min", minutes > 0 ? minutes : 1);
}

static void update_print_runtime(void)
{
    const printer_state_t *s;
    char duration[16];
    char text[24];

    if (!time_left_label)
        return;

    s = backend_get_state();
    if (!s || (!backend_has_active_print_context() && !s->is_paused)) {
        set_label_if_changed(time_left_label, "Left --:--");
        return;
    }

    format_duration(s->time_left, duration, sizeof(duration));
    snprintf(text, sizeof(text), "Left %s", duration);
    set_label_if_changed(time_left_label, text);
}
#endif

enum scan_notice { SCAN_COMPLETE, SCAN_PARTIAL, SCAN_LIMIT };

static bool valid_filename_encoding(const char *name, size_t remaining)
{
    const unsigned char *p = (const unsigned char *)name;
    while (remaining) {
        if (!*p || (*p >= 0x80 && (size_t)utf8_trailing_bytes(*p) >= remaining))
            return false;
        size_t n = *p < 0x80 ? 1 : utf8_character_length(p);
        if (!n)
            return false;
        p += n;
        remaining -= n;
    }
    return true;
}

static int scan_print_files(const char *path, print_file_entry_t *entries,
                            unsigned long long expected_drive, enum scan_notice *notice)
{
    *notice = SCAN_COMPLETE;
    int count = 0;
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return !expected_drive && errno == ENOENT ? 0 : -1;
#ifdef DENEB_RAM_PREVIEW
    if (!expected_drive || usb_media_id(fd) != expected_drive) {
        close(fd);
        return -1;
    }
#endif
    DIR *dir = fdopendir(fd);
    if (!dir) {
        close(fd);
        return -1;
    }

    bool ok = true;
    for (;;) {
        errno = 0;
        struct dirent *ent = readdir(dir);
        if (!ent) {
            ok = !errno;
            break;
        }
        struct stat entry;
        if (deneb_print_file_is_candidate(ent->d_name) &&
            (deneb_print_job_file_has_extension(ent->d_name, ".gcode") ||
             deneb_print_job_file_has_extension(ent->d_name, ".ufp"))) {
            if (fstatat(dirfd(dir), ent->d_name, &entry, AT_SYMLINK_NOFOLLOW)) {
#ifdef DENEB_RAM_PREVIEW
                /* Never present an unreadable directory as a verified list. */
                ok = false;
                break;
#else
                /* Keep other jobs visible if one candidate disappears.
                 * Normal printing revalidates the selected file on review. */
                *notice = SCAN_PARTIAL;
                continue;
#endif
            }
            if (!S_ISREG(entry.st_mode))
                continue;
            size_t length = strlen(ent->d_name);
            size_t prefix = strlen(path);
            if (length >= MAX_FILENAME || prefix >= MAX_FILE_PATH - length - 1 ||
                !valid_filename_encoding(ent->d_name, length)) {
#ifdef DENEB_RAM_PREVIEW
                ok = false;
                break;
#else
                *notice = SCAN_PARTIAL;
                continue;
#endif
            }
            if (count == MAX_FILES) {
                if (*notice == SCAN_COMPLETE)
                    *notice = SCAN_LIMIT;
                break;
            }
            memcpy(entries[count].name, ent->d_name, length + 1);
            memcpy(entries[count].path, path, prefix);
            entries[count].path[prefix] = '/';
            memcpy(entries[count].path + prefix + 1, ent->d_name, length + 1);
            count++;
        }
    }
    return closedir(dir) || !ok ? -1 : count;
}

#ifndef DENEB_RAM_PREVIEW
static const char *scan_device_files(void)
{
    file_count = 0;
    if (!file_entries)
        file_entries = calloc(MAX_FILES, sizeof(*file_entries));
    if (!file_entries)
        return "update.incomplete";
    enum scan_notice notice;
    int count = scan_print_files(DENEB_PRINT_JOB_USB_SCAN_DIR, file_entries, 0, &notice);
    if (count < 0)
        return "update.incomplete";
    bool local = !count && notice == SCAN_COMPLETE;
    if (local)
        count = scan_print_files(DENEB_PRINT_JOB_LOCAL_SCAN_DIR, file_entries, 0, &notice);
    if (count < 0)
        return "print.local_incomplete";
    file_count = count;
    if (notice == SCAN_PARTIAL)
        return local ? "print.local_incomplete" : "update.incomplete";
    if (notice == SCAN_LIMIT)
        return "print.limit";
    return file_count ? NULL : "print.no_files";
}
#endif

static void update_file_selection_styles(void)
{
    for (int i = 0; i < file_count; i++) {
        if (!file_buttons[i])
            continue;
        ui_style_btn(file_buttons[i], i == selected_idx ? UI_BTN_SELECTED : UI_BTN_DEFAULT);
        if (i != selected_idx)
            lv_obj_set_style_bg_color(file_buttons[i], lv_color_hex(UI_COLOR_CARD_ALT), 0);
    }
}

static void file_click_cb(lv_event_t *e)
{
#ifdef DENEB_RAM_PREVIEW
    if (scanning)
        return;
#endif
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (!file_entries || idx < 0 || idx >= file_count)
        return;

#ifdef DENEB_RAM_PREVIEW
    retry_review = false;
#endif
    selected_idx = idx;
    const char *filepath = file_entries[idx].path;
    const char *filename = file_entries[idx].name;

    strncpy(selected_path, filepath, sizeof(selected_path) - 1);
    selected_path[sizeof(selected_path) - 1] = '\0';
    strncpy(selected_name, filename, sizeof(selected_name) - 1);
    selected_name[sizeof(selected_name) - 1] = '\0';

    update_file_selection_styles();
    lv_label_set_text(preview_label, selected_name);
    lv_obj_set_style_text_color(preview_label, lv_color_hex(UI_COLOR_CYAN), 0);
#ifdef DENEB_RAM_PREVIEW
    lv_label_set_text(status_msg, "");
#else
    const printer_state_t *s = backend_get_state();
    lv_label_set_text(status_msg,
                      s && s->connected ? locale_get("print.ready")
                                        : locale_get("material.busy"));
    fprintf(stderr, "touch-ui: file selected for print: %s (%s)\n", selected_name, selected_path);
#endif
}

#ifdef DENEB_IMAGE_STORAGE
static void populate_file_list(void);
#ifndef DENEB_STATUS_ONLY
static uint64_t card_offer;

static void use_card(lv_event_t *event)
{
    if (storage_use_offer(&card_offer)) {
        populate_file_list();
        return;
    }
    lv_obj_set_hidden(lv_event_get_current_target_obj(event), true);
    lv_label_set_text(lv_event_get_user_data(event), locale_get("storage.failed"));
}
#endif
#endif

#ifndef DENEB_RAM_PREVIEW
static int preview_fd = -1;
#else
static bool preview_ready;
#endif
static print_preview_t review;

#ifndef DENEB_RAM_PREVIEW
static void start_reviewed_job(void)
{
#ifdef DENEB_IMAGE_STORAGE
    if (deneb_sd_inspect(NULL, false) != DENEB_SD_READY) {
        populate_file_list();
        return;
    }
#endif
    if (!selected_path[0]) {
        lv_label_set_text(status_msg, locale_get("print.select_first"));
        return;
    }
    if (!backend_print_start_allowed()) {
        lv_label_set_text(status_msg, locale_get("material.busy"));
        return;
    }

    if (backend_send_reviewed_job(selected_path, review.token) == 0) {
        lv_label_set_text_fmt(status_msg, locale_get("print.starting_fmt"),
                              selected_name);
        fprintf(stderr, "touch-ui: sent REVIEWED_JOB command for %s\n", selected_path);
    } else {
        lv_label_set_text(status_msg, locale_get("print.send_failed"));
        fprintf(stderr, "touch-ui: failed to send REVIEWED_JOB command for %s\n", selected_path);
    }
}
#endif

static lv_image_dsc_t picture = {
    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                .w = 116, .h = 116, .stride = 232 },
    .data_size = 116 * 116 * 2
};

static void close_review(void)
{
#ifndef DENEB_RAM_PREVIEW
    if (preview_fd >= 0) close(preview_fd);
    preview_fd = -1;
#endif
    if (picture.data) {
        lv_image_cache_drop(&picture);
        free((void *)picture.data);
        picture.data = NULL;
    }
}

#ifndef DENEB_RAM_PREVIEW
static void confirm_job(lv_event_t *e)
{
    (void)e;
    bool current = preview_fd >= 0 && preview_current(selected_path, &review);
    if (current)
        start_reviewed_job();
    else
        lv_label_set_text(status_msg, locale_get("print.changed"));
    screen_mgr_pop();
}
#endif

static void review_line(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *line = lv_label_create(parent);
    lv_obj_set_width(line, 292);
    lv_label_set_long_mode(line, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(line, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(line, &deneb_font_12, 0);
    lv_obj_set_style_text_color(line, lv_color_hex(color), 0);
    lv_label_set_text(line, text);
}

static void review_profile(lv_obj_t *parent, const char *title, const char *guid,
                           const char *size, uint32_t color)
{
    char line[192];
    const char *label = deneb_print_profile_material_label_from_guid(guid);
    deneb_material_record_t record;
    if (!label && !deneb_material_catalog_lookup(guid, &record) && record.brand[0])
        snprintf(line, sizeof(line), "%s   %s %s %s   /   %s", title, record.brand,
                 record.type, record.color, *size ? size : "?");
    else
        snprintf(line, sizeof(line), "%s   %s   /   %s", title,
                 label ? label : locale_get("material.current_unknown"), *size ? size : "?");
    review_line(parent, line, color);
}

static lv_obj_t *open_review(void)
{
    lv_obj_t *page = ui_create_screen(6, 2, true);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    review_line(page, selected_name, UI_COLOR_CYAN);
#ifdef DENEB_RAM_PREVIEW
    bool ready = preview_ready;
#else
    char proc[48];
    preview_fd = preview_open(selected_path, &review, proc);
    bool ready = preview_fd >= 0;
#endif
    if (!ready) {
        review_line(page, locale_get("print.changed"), UI_COLOR_WARN);
    } else if (deneb_print_job_file_has_extension(selected_path, ".ufp")) {
#ifndef DENEB_RAM_PREVIEW
        picture.data = deneb_print_job_file_read_ufp_thumbnail(proc);
#endif
        if (picture.data)
            lv_image_set_src(lv_image_create(page), &picture);
        review_line(page, locale_get("print.archive"), UI_COLOR_WARN);
    } else {
        review_line(page, locale_get("print.requirements"), UI_COLOR_TEXT_DIM);
        review_profile(page, locale_get("print_conflict.loaded"), review.loaded, review.nozzle, UI_COLOR_TEXT);
        review_profile(page, locale_get("print_conflict.required"), review.required.material_guid,
                       review.required.nozzle_size, review.mismatch ? UI_COLOR_WARN : UI_COLOR_TEXT);
        if (review.mismatch)
            review_line(page, locale_get("print_conflict.title"), UI_COLOR_WARN);
#ifdef DENEB_RAM_PREVIEW
        preview_notice(page);
#else
        ui_create_btn(page, 252, 36, locale_get(review.mismatch ? "print_conflict.continue" : "print.start"),
                      &deneb_font_12, UI_BTN_PRIMARY, confirm_job, NULL, NULL);
#endif
    }
    return page;
}

#ifdef DENEB_RAM_PREVIEW
/* A single missed UI poll can be scheduling delay. Keep the current screen
 * for one tick without accepting a scan result. Two misses clear it. */
static bool missed_lookup;

static bool refresh_drive(unsigned long long *drive)
{
    if (usb_media_lookup(drive)) {
        missed_lookup = false;
        return true;
    }
    bool repeated = missed_lookup;
    missed_lookup = true;
    return repeated;
}

static void refresh_review(void)
{
    unsigned long long drive;
    if (refresh_drive(&drive) && drive != listed_drive)
        screen_mgr_pop();
}

static void request_review(void)
{
    retry_review = listing_blocked();
    lv_label_set_text(status_msg, locale_get(retry_review ? "usb.review_pending" :
                      start_scan(selected_name) ? "update.scanning" : "update.incomplete"));
}
#endif

static const screen_ops_t screen_review = {
#ifdef DENEB_RAM_PREVIEW
    .refresh = refresh_review, .refresh_period_ms = 500,
#endif
    .name = "print.review", .create = open_review, .destroy = close_review, .show_back = true
};

static void review_cb(lv_event_t *e)
{
    (void)e;
#ifdef DENEB_RAM_PREVIEW
    if (scanning)
        return;
    unsigned long long drive;
    if (!refresh_drive(&drive)) {
        lv_label_set_text(status_msg, locale_get("update.incomplete"));
        return;
    }
    if (!listed_drive || drive != listed_drive) {
        populate_usb_list(drive);
        return;
    }
#endif
    if (!selected_path[0])
        lv_label_set_text(status_msg, locale_get("print.select_first"));
#ifdef DENEB_RAM_PREVIEW
    else
        request_review();
#else
    else if (!backend_print_start_allowed())
        lv_label_set_text(status_msg, locale_get("material.busy"));
    else
        screen_mgr_push(&screen_review);
#endif
}

static void change_material_cb(lv_event_t *e)
{
    (void)e;
    screen_mgr_push(&screen_material);
}

#ifndef DENEB_RAM_PREVIEW
static void pause_btn_cb(lv_event_t *e)
{
    (void)e;
    if (backend_pause_print() == 0)
        lv_label_set_text(status_msg, locale_get("print.pausing"));
}

static void resume_btn_cb(lv_event_t *e)
{
    (void)e;
    if (backend_resume_print() == 0)
        lv_label_set_text(status_msg, locale_get("print.resuming"));
}

static void stop_btn_cb(lv_event_t *e)
{
    (void)e;
    if (backend_is_stop_print_inflight())
        return;

    fprintf(stderr, "touch-ui: stop requested\n");
    int result = backend_stop_print();
    if (result == BACKEND_STOP_QUEUE_UNCLEARED)
        lv_label_set_text(status_msg, locale_get("print.queue_uncleared"));
    else if (result == 0)
        lv_label_set_text(status_msg, locale_get("print.stopping"));
    else
        lv_label_set_text(status_msg, locale_get("print.cancelled"));
}
#endif

static void draw_file_list(const char *notice);

#ifdef DENEB_RAM_PREVIEW
struct listing {
    print_file_entry_t entries[MAX_FILES];
    int count;
    bool limited;
};

/* Only the child opens the USB directory. Its detached mount lives for
 * one scan or review and is never visible in the parent's mount table. */
static bool send_packet(const void *data, size_t size)
{
    return send(STDOUT_FILENO, data, size, MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)size;
}

int usb_scan_child(const char *drive, const char *name)
{
    char *end;
    errno = 0;
    unsigned long long expected = strtoull(drive, &end, 10);
    char root[MAX_FILE_PATH];
    if (!expected || *end || errno || !usb_media_root(expected, root, sizeof(root)))
        return 1;
    if (name) {
        char path[MAX_FILE_PATH], proc[48];
        size_t length = strlen(name);
        if (strchr(name, '/') || length >= MAX_FILENAME ||
            !valid_filename_encoding(name, length) || !deneb_print_file_is_candidate(name) ||
            snprintf(path, sizeof(path), "%s/%s", root, name) >= (int)sizeof(path))
            return 1;
        print_preview_t data;
        int fd = preview_open_on_drive(path, &data, proc, expected);
        if (fd < 0)
            return 1;
        unsigned char *pixels = deneb_print_job_file_has_extension(name, ".ufp") ?
            deneb_print_job_file_read_ufp_thumbnail(proc) : NULL;
        close(fd);
        bool ok = send_packet(&data, sizeof(data)) &&
                  (!pixels || send_packet(pixels, picture.data_size));
        free(pixels);
        return !ok;
    }
    struct listing result = {0};
    enum scan_notice notice;
    result.count = scan_print_files(root, result.entries, expected, &notice);
    result.limited = notice == SCAN_LIMIT;
    return result.count < 0 || !send_packet(&result, sizeof(result));
}

/* One worker supervises one scan. Closing the screen cancels it even if
 * readdir is still waiting. No worker ever holds an LVGL reference. */
static struct {
    struct listing result;
    char name[MAX_FILENAME];
    print_preview_t metadata;
    _Atomic(unsigned char *) pixels;
    bool ok;
    unsigned long long drive;
    pid_t pending;
    atomic_bool done, cancel;
} scan;

/* A killed reader can remain in kernel I/O after unplug. Keep one such
 * PID under UI supervision while a different disk sequence is scanned.
 * Its socket is already closed, so it cannot publish a late result. */
static pid_t retired_reader;

static bool listing_blocked(void)
{
    if (usb_child_finished(&scan.pending))
        return false;
    if (!listed_drive || listed_drive == scan.drive || !usb_child_finished(&retired_reader))
        return true;
    retired_reader = scan.pending;
    scan.pending = 0;
    return false;
}

/* Exit can race the worker's last receive. Either side may reclaim the
 * buffer, but only after the worker has finished filling it. */
static void cancel_scan(void)
{
    discard_scan = true;
    atomic_store(&scan.cancel, true);
    free(atomic_exchange(&scan.pixels, NULL));
}

static bool read_result(int fd)
{
    if (!scan.name[0])
        return recv(fd, &scan.result, sizeof(scan.result), MSG_DONTWAIT | MSG_TRUNC) ==
               sizeof(scan.result) && scan.result.count >= 0 && scan.result.count <= MAX_FILES;
    if (recv(fd, &scan.metadata, sizeof(scan.metadata), MSG_DONTWAIT | MSG_TRUNC) != sizeof(scan.metadata))
        return false;
    if (deneb_print_job_file_has_extension(scan.name, ".ufp")) {
        unsigned char *pixels = malloc(picture.data_size);
        if (pixels && recv(fd, pixels, picture.data_size, MSG_DONTWAIT | MSG_TRUNC) == (ssize_t)picture.data_size) {
            atomic_store(&scan.pixels, pixels);
#ifdef DENEB_TEST_THUMBNAIL_PUBLISHED
            DENEB_TEST_THUMBNAIL_PUBLISHED();
#endif
            if (atomic_load(&scan.cancel))
                free(atomic_exchange(&scan.pixels, NULL));
        } else {
            free(pixels);
        }
    }
    return true;
}

static bool run_scan(void)
{
    int pair[2];
    if (!usb_child_finished(&scan.pending) ||
        socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair))
        return false;
    char id[32];
    snprintf(id, sizeof(id), "%llu", scan.drive);
    char *const args[] = {"deneb-ui", "--scan-usb", id, scan.name[0] ? scan.name : NULL, NULL};
    /* Profile reads invoke /sbin/uci through the shell. Keep the child's
     * search path independent of the launcher and the mounted media. */
    char *const env[] = {"PATH=/sbin:/usr/sbin:/bin:/usr/bin", NULL};
    posix_spawn_file_actions_t actions;
    pid_t pid = -1;
    if (!posix_spawn_file_actions_init(&actions)) {
        if (!posix_spawn_file_actions_adddup2(&actions, pair[1], STDOUT_FILENO) &&
            posix_spawn(&pid, "/proc/self/exe", &actions, NULL, args, env))
            pid = -1;
        posix_spawn_file_actions_destroy(&actions);
    }
    close(pair[1]);
    bool ok = pid > 0 && usb_child_wait(pid, &scan.pending, &scan.cancel) &&
        read_result(pair[0]);
    close(pair[0]);
    return ok;
}

static void *scan_usb_worker(void *unused)
{
    (void)unused;
    scan.ok = run_scan();
    atomic_store(&scan.done, true);
    return NULL;
}

static bool start_scan(const char *name)
{
    pthread_t worker;
    scan.drive = listed_drive;
    snprintf(scan.name, sizeof(scan.name), "%s", name ? name : "");
    discard_scan = false;
    atomic_store(&scan.cancel, false);
    atomic_store(&scan.done, false);
    scanning = !pthread_create(&worker, NULL, scan_usb_worker, NULL);
    if (scanning)
        pthread_detach(worker);
    return scanning;
}

static void refresh_usb(void)
{
    if (!file_list)
        return;
    usb_child_finished(&retired_reader);
    unsigned long long drive;
    if (!refresh_drive(&drive))
        return;
    if (scanning) {
        if (!atomic_load(&scan.done)) {
            if (!discard_scan && drive != listed_drive)
                populate_usb_list(drive);
            return;
        }
        scanning = false;
        if (discard_scan || drive != scan.drive) {
            free(atomic_exchange(&scan.pixels, NULL));
            populate_usb_list(drive);
            return;
        }
        if (scan.name[0]) {
            lv_label_set_text(status_msg, scan.pending ? locale_get("usb.review_timeout") : "");
            if (scan.pending)
                return;
            preview_ready = scan.ok;
            review = scan.metadata;
            picture.data = atomic_exchange(&scan.pixels, NULL);
            screen_mgr_push(&screen_review);
            return;
        }
        lv_obj_clean(file_list);
        file_entries = scan.result.entries;
        file_count = scan.ok ? scan.result.count : 0;
        draw_file_list(scan.pending ? "usb.waiting" :
                       !scan.ok ? "update.incomplete" : scan.result.limited ? "print.limit" :
                       file_count ? NULL : "print.no_files");
    } else if (drive != listed_drive || (!listed_drive && retry_listing)) {
        populate_usb_list(drive);
    } else if (retry_review) {
        /* Only a tap requests this retry. The same drive and selection
         * must still be current when the old reader exits. */
        request_review();
    } else if (scan.pending && !listing_blocked()) {
        /* Coalesce refresh requests while the old read drains. Do not
         * retry a failed drive on a timer without an operator request. */
        if (retry_listing) {
            populate_usb_list(drive);
            return;
        }
        if (listed_drive != scan.drive)
            return;
        /* A timed-out review remains retryable after its reader exits. */
        if (!scan.name[0]) {
            lv_obj_clean(file_list);
            draw_file_list("update.incomplete");
        }
    }
}

static void populate_file_list(void)
{
    unsigned long long drive;
    if (!refresh_drive(&drive)) {
        if (!listed_drive && !scanning) {
            retry_listing = true;
            lv_obj_clean(file_list);
            draw_file_list("update.scanning");
            return;
        }
        lv_label_set_text(status_msg, locale_get("update.incomplete"));
        return;
    }
    populate_usb_list(drive);
}

static void populate_usb_list(unsigned long long drive)
#else
static void populate_file_list(void)
#endif
{
    lv_obj_clean(file_list);
    memset(file_buttons, 0, sizeof(file_buttons));
    selected_idx = -1;

    selected_path[0] = '\0';
    selected_name[0] = '\0';
    lv_label_set_text(preview_label, locale_get("print.select_usb_file"));
    lv_obj_set_style_text_color(preview_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);

#ifdef DENEB_RAM_PREVIEW
    /* Reviewing mounted USB files does not need a writable spool or card.
     * Never offer local prints or prepare storage in the RAM preview. */
    file_count = 0;
    file_entries = NULL;
    retry_review = false;
    lv_label_set_text(status_msg, "");
    if (scanning) {
        cancel_scan();
        draw_file_list("update.scanning");
        return;
    }
    listed_drive = drive;
    retry_listing = listed_drive && listing_blocked();
    if (retry_listing) {
        draw_file_list("usb.waiting");
        return;
    }
    const char *empty_key = "preview.no_usb";
    if (listed_drive)
        empty_key = start_scan(NULL) ? "update.scanning" : "update.incomplete";
#else
#ifdef DENEB_IMAGE_STORAGE
#ifdef DENEB_STATUS_ONLY
    const char *prompt = storage_prompt(deneb_sd_inspect(NULL, false));
#else
    const char *prompt = storage_offer_prompt(&card_offer);
#endif
    if (prompt) {
        file_count = 0;
        lv_obj_t *warning = lv_label_create(file_list);
        lv_obj_set_width(warning, 284);
        lv_label_set_long_mode(warning, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_font(warning, &deneb_font_12, 0);
        lv_obj_set_style_text_color(warning, lv_color_hex(UI_COLOR_WARN), 0);
        lv_label_set_text(warning, prompt);
#ifndef DENEB_STATUS_ONLY
        if (card_offer)
            ui_create_btn(file_list, 284, 30, locale_get("storage.use"), &deneb_font_12,
                          UI_BTN_DEFAULT, use_card, warning, NULL);
#endif
        return;
    }
#endif
    const char *empty_key = scan_device_files();
#endif
    draw_file_list(empty_key);
}

static void draw_file_list(const char *notice)
{
    if (notice) {
        lv_obj_t *empty = lv_label_create(file_list);
        lv_label_set_text(empty, locale_get(notice));
        lv_obj_set_style_text_color(empty, lv_color_hex(file_count ? UI_COLOR_WARN : UI_COLOR_TEXT_DIM), 0);
        lv_obj_set_style_text_font(empty, &deneb_font_12, 0);
        lv_obj_set_style_pad_top(empty, file_count ? 0 : 24, 0);
        lv_obj_set_width(empty, 294);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
    }

    for (int i = 0; i < file_count; i++) {
        lv_obj_t *btn = ui_create_list_row(file_list, 294, 28, LV_SYMBOL_FILE,
                                           UI_COLOR_CYAN, file_entries[i].name,
                                           &deneb_font_12, false, false,
                                           file_click_cb, (void *)(intptr_t)i);
        lv_obj_set_style_bg_color(btn, lv_color_hex(UI_COLOR_CARD_ALT), 0);
        file_buttons[i] = btn;
    }
}

static void refresh_btn_cb(lv_event_t *e)
{
    (void)e;
#ifdef DENEB_RAM_PREVIEW
    /* Honor the tap even if the drive lookup misses its deadline. */
    retry_review = false;
#endif
    if (file_list)
        populate_file_list();
}

static lv_obj_t *print_create(void)
{
    print_screen = ui_create_screen(6, 4, false);
    lv_obj_set_flex_flow(print_screen, LV_FLEX_FLOW_COLUMN);

    /* Top strip: selected file badge + time left + refresh */
    lv_obj_t *top_row = ui_create_transparent_box(print_screen, 308, 28);
    lv_obj_set_flex_flow(top_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top_row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *sel_card = ui_create_card(top_row, 192, 28, 4);
    lv_obj_set_style_pad_hor(sel_card, 8, 0);
    preview_label = lv_label_create(sel_card);
    lv_label_set_text(preview_label, locale_get("print.select_usb_file"));
    lv_obj_set_width(preview_label, 174);
    lv_label_set_long_mode(preview_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_color(preview_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(preview_label, &deneb_font_12, 0);
    lv_obj_align(preview_label, LV_ALIGN_LEFT_MID, 0, 0);

#ifdef DENEB_RAM_PREVIEW
    lv_obj_set_width(sel_card, 266);
    lv_obj_set_width(preview_label, 248);
#else
    time_left_label = lv_label_create(top_row);
    lv_label_set_text(time_left_label, "Left --:--");
    lv_obj_set_width(time_left_label, 74);
    lv_label_set_long_mode(time_left_label, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_color(time_left_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(time_left_label, &deneb_font_12, 0);
    lv_obj_set_style_text_align(time_left_label, LV_TEXT_ALIGN_RIGHT, 0);
#endif

    lv_obj_t *refresh_btn = ui_create_btn(top_row, 34, 28, LV_SYMBOL_REFRESH,
                                          &deneb_font_14, UI_BTN_DEFAULT,
                                          refresh_btn_cb, NULL, NULL);
    lv_obj_set_style_text_color(refresh_btn, lv_color_hex(UI_COLOR_CYAN), 0);

    /* Scrollable file list card */
    file_list = ui_create_card(print_screen, 308, 78, 4);
    lv_obj_set_flex_flow(file_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(file_list, 3, 0);
    lv_obj_add_flag(file_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(file_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(file_list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_remove_flag(file_list, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_remove_flag(file_list, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    ui_style_scrollbar(file_list);

    /* Primary action row: Review + Material */
    lv_obj_t *row1 = ui_create_transparent_box(print_screen, 308, 28);
    lv_obj_set_flex_flow(row1, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row1, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    ui_create_btn(row1, 151, 28, locale_get("print.review"), &deneb_font_12,
                  UI_BTN_PRIMARY, review_cb, NULL, NULL);
    ui_create_btn(row1, 151, 28, locale_get("menu.material"), &deneb_font_12,
                  UI_BTN_DEFAULT, change_material_cb, NULL, NULL);

#ifdef DENEB_RAM_PREVIEW
    preview_notice(print_screen);
#else
    /* Runtime control row: Pause + Resume + Stop */
    lv_obj_t *row2 = ui_create_transparent_box(print_screen, 308, 28);
    lv_obj_set_flex_flow(row2, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row2, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    ui_create_btn(row2, 99, 28, locale_get("print.pause"), &deneb_font_12,
                  UI_BTN_DEFAULT, pause_btn_cb, NULL, NULL);
    ui_create_btn(row2, 99, 28, locale_get("print.resume"), &deneb_font_12,
                  UI_BTN_DEFAULT, resume_btn_cb, NULL, NULL);
    ui_create_btn(row2, 100, 28, locale_get("print.stop"), &deneb_font_12,
                  UI_BTN_DANGER, stop_btn_cb, NULL, NULL);
#endif

    /* Status feedback strip */
    status_msg = lv_label_create(print_screen);
    lv_label_set_text(status_msg, "");
    lv_obj_set_width(status_msg, 308);
    lv_label_set_long_mode(status_msg, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_color(status_msg, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(status_msg, &deneb_font_12, 0);

#ifdef DENEB_RAM_PREVIEW
    /* The screen manager refreshes immediately after creation. Let that
     * refresh perform the first lookup instead of polling twice in a row. */
    retry_listing = true;
    draw_file_list("update.scanning");
#else
    populate_file_list();
#endif
    return print_screen;
}

static void print_destroy(void)
{
#ifdef DENEB_RAM_PREVIEW
    listed_drive = 0;
    missed_lookup = false;
    retry_listing = false;
    retry_review = false;
    if (scanning)
        cancel_scan();
#endif
    print_screen = NULL;
    file_list = NULL;
    status_msg = NULL;
    preview_label = NULL;
#ifndef DENEB_RAM_PREVIEW
    time_left_label = NULL;
#endif
    selected_path[0] = '\0';
    selected_name[0] = '\0';
    selected_idx = -1;
    file_count = 0;
#ifndef DENEB_RAM_PREVIEW
    free(file_entries);
#endif
    file_entries = NULL;
    memset(file_buttons, 0, sizeof(file_buttons));
}

const screen_ops_t screen_print = {
    .name = "menu.print",
    .create = print_create,
    .destroy = print_destroy,
    .show_back = true,
#ifdef DENEB_RAM_PREVIEW
    .refresh = refresh_usb,
    .refresh_period_ms = 1000,
#else
    .refresh = update_print_runtime,
    .refresh_period_ms = 500,
#endif
};
