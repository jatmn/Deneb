/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Print screen - file browser + print control. LVGL v9.
 * Wired to backend ZMQ IPC.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "backend_comm.h"
#include "print_controls.h"
#include "print_job_file.h"
#include "print_preview.h"
#include "preview_menu.h"
#include "print_conflict_card.h"
#ifdef DENEB_RAM_PREVIEW
#include "usb_media.h"
#include "usb_child.h"
#include <sys/socket.h>
static unsigned long long listed_drive;
/* The drive that lookups keep while it is there. Each answer sets it, and
 * Refresh and closing clear it. A late or failed lookup changes nothing. */
static unsigned long long chosen_drive;
static bool scanning, discard_scan, retry_listing, retry_review;
/* The last lookup failed. A list load that waits for the next one says so. */
static bool lookup_failed;
static bool start_scan(const char *name);
static bool listing_blocked(void);
static void load_usb_page(unsigned long long drive, unsigned offset, bool deferred);
#elif defined(DENEB_USB_MEDIA)
#include "usb_media.h"
#define PRINT_USB_MOUNT
#endif
#include "misc/cache/instance/lv_image_cache.h"
#include "print_state_rules.h"
#include "print_utf8.h"
#include "settings_store.h"
#ifdef DENEB_IMAGE_STORAGE
#include "storage_prompt.h"
#if !defined(DENEB_STATUS_ONLY) && !defined(DENEB_RAM_PREVIEW)
#define PRINT_SAVED_JOBS
#include "command_format.h"
#include "print_import.h"
#include "saved_job.h"
#include <sys/file.h>
#endif
#endif
#include "ui_theme.h"
#include "lvgl.h"
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_obj_t *print_screen = NULL;
static lv_obj_t *file_list = NULL;
static lv_obj_t *status_msg = NULL;
static lv_obj_t *preview_label = NULL;
#ifndef DENEB_RAM_PREVIEW
#define TIME_LEFT_WIDTH 94
static lv_obj_t *time_left_label = NULL;
#endif

#define MAX_FILES 32
#define MAX_FILENAME 64
#define MAX_FILE_PATH 128

#ifdef PRINT_SAVED_JOBS
static bool saved_jobs;
/* Published uploads can have longer names than USB entries. */
#define ENTRY_NAME sizeof(((deneb_print_job_upload_storage_plan_t *)0)->filename)
#define ENTRY_PATH (sizeof(DENEB_SAVED_JOB_PREFIX) - 1 + ENTRY_NAME)
#else
#define ENTRY_NAME MAX_FILENAME
#define ENTRY_PATH MAX_FILE_PATH
#endif
static char selected_path[ENTRY_PATH];
static char selected_name[ENTRY_NAME];
/* Relative to the USB root, with a trailing slash unless at the root. */
static char folder[MAX_FILE_PATH];
static lv_obj_t *file_buttons[MAX_FILES];
static int selected_idx = -1;

extern const screen_ops_t screen_material;

typedef struct {
    char name[ENTRY_NAME];
    char path[ENTRY_PATH];
#ifdef PRINT_SAVED_JOBS
    struct stat identity;
#endif
    bool directory;
} print_file_entry_t;

static print_file_entry_t *file_entries = NULL;
static int file_count = 0;
static unsigned file_offset;
static bool more_files;
static void draw_file_list(const char *notice);
static void load_file_page(unsigned offset, bool refresh);

#ifndef DENEB_RAM_PREVIEW
static atomic_bool cancel_device;
static bool poll_device_page(const char **notice);

static void set_label_if_changed(lv_obj_t *label, const char *text)
{
    const char *current = lv_label_get_text(label);
    if (!current || strcmp(current, text) != 0)
        lv_label_set_text(label, text);
}

static void set_time_left(int seconds)
{
    char duration[16], text[32];
    locale_format_duration(duration, sizeof(duration), seconds);
    int n = snprintf(text, sizeof(text), "%s %s", locale_get("status.left"), duration);
    /* The full estimate takes priority over its caption on long jobs. */
    if (n > 0 && (size_t)n < sizeof(text)) {
        lv_point_t size;
        lv_text_get_size(&size, text, &deneb_font_12, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (size.x <= TIME_LEFT_WIDTH) {
            set_label_if_changed(time_left_label, text);
            return;
        }
    }
    set_label_if_changed(time_left_label, duration);
}

static lv_obj_t *control_buttons[PRINT_BUTTONS];
static char control_message[128];

/* Whether a print can start, as last written on the status line. */
static const char *start_hint;

static void show_start_hint(void)
{
    const printer_state_t *s = backend_get_state();
    start_hint = backend_print_start_allowed() ? "print.ready" :
                 s && s->connected && !s->has_error && s->plate_id ? "plate.title" : "material.busy";
    set_label_if_changed(status_msg, locale_get(start_hint));
}

static void update_controls(const printer_state_t *s, bool tapped)
{
    print_controls_t controls = print_controls_read(s);
    for (int i = 0; i < PRINT_BUTTONS; ++i)
        lv_obj_set_state(control_buttons[i], LV_STATE_DISABLED, !controls.enabled[i]);

    /* The hint follows the printer until another message replaces it. */
    if (start_hint && !strcmp(lv_label_get_text(status_msg), locale_get(start_hint)))
        show_start_hint();
    else
        start_hint = NULL;

    /* Do not overwrite a later file selection or review warning. */
    const char *text = lv_label_get_text(status_msg);
    if (!tapped && *text && strcmp(text, control_message)) {
        lv_obj_set_state(status_msg, LV_STATE_USER_1, false);
        return;
    }
    const char *message = controls.queue_uncleared ? locale_get("print.queue_uncleared") :
                          controls.pending ? locale_get(controls.pending) : controls.failure;
    lv_obj_set_state(status_msg, LV_STATE_USER_1, controls.failure[0] || controls.queue_uncleared);
    set_label_if_changed(status_msg, message);
    snprintf(control_message, sizeof(control_message), "%s", message);
}

static void update_print_runtime(void)
{
    const printer_state_t *s;

    if (!time_left_label)
        return;

    const char *notice;
    if (file_list && poll_device_page(&notice)) {
        lv_obj_clean(file_list);
        draw_file_list(notice);
    }
    s = backend_get_state();
    update_controls(s, false);
    bool active = s && s->connected && !s->has_error && !backend_has_abort_print_context() &&
                  (backend_has_active_print_context() || s->is_paused);
    set_time_left(active ? s->time_left : 0);
}
#endif

struct scan_info {
    bool partial, more;
};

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

#ifdef DENEB_USB_MEDIA
/* The touchscreen mounts a USB drive as FAT. Its Web list reads the same
 * attribute and skips the same entries. */
static int usb_entry_hidden(int dir, const char *name, bool directory)
{
    int fd = deneb_print_job_open_at(dir, name, directory ? O_DIRECTORY : O_NONBLOCK);
    if (fd < 0)
        return -1;
    int hidden = usb_media_hidden(fd);
    close(fd);
    return hidden;
}
#endif

/* Only the USB list has folders. */
static int scan_entries(int fd, const char *path, bool folders, bool saved,
                        print_file_entry_t *entries, unsigned skip, struct scan_info *info)
{
    int count = 0;
    size_t prefix = strlen(path);
    DIR *dir = fdopendir(fd);
    if (!dir) {
        close(fd);
        return -1;
    }

    bool ok = true;
    for (;;) {
#ifndef DENEB_RAM_PREVIEW
        if (atomic_load(&cancel_device)) {
            ok = false;
            break;
        }
#endif
        errno = 0;
        struct dirent *ent = readdir(dir);
        if (!ent) {
            ok = !errno;
            break;
        }
        struct stat entry;
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
            continue;
        if (saved && *ent->d_name == '.')
            continue;
        /* A real USB or published file may have "macro" in its name. USB
         * skips a .ufp the importer would save under a motion macro's name. */
        char model[sizeof(ent->d_name) + sizeof(".gcode")];
        bool eligible = saved || (folders ? print_usb_job_name(ent->d_name, model, sizeof(model)) :
                                             deneb_print_file_is_candidate(ent->d_name));
        bool job = eligible &&
                   (deneb_print_job_file_has_extension(ent->d_name, ".gcode") ||
                    (!saved && deneb_print_job_file_has_extension(ent->d_name, ".ufp")));
        if (job || (folders && (ent->d_type == DT_DIR || ent->d_type == DT_UNKNOWN))) {
            /* Recheck skipped jobs too. A directory entry can be stale
             * by the time we count it toward the page offset. */
            if (fstatat(dirfd(dir), ent->d_name, &entry, AT_SYMLINK_NOFOLLOW)) {
#ifdef DENEB_RAM_PREVIEW
                /* Never present an unreadable directory as a verified list. */
                ok = false;
                break;
#else
                /* Keep other jobs visible if one candidate disappears.
                 * Normal printing revalidates the selected file on review. */
                info->partial = true;
                continue;
#endif
            }
            bool directory = folders && S_ISDIR(entry.st_mode);
            if (!directory && !(job && S_ISREG(entry.st_mode)))
                continue;
            if (saved && (entry.st_nlink != 1 || entry.st_size <= 0))
                continue;
            /* A hidden entry, such as System Volume Information, fills no
             * page slot. One that cannot be checked is never listed. */
            int hidden = 0;
#ifdef DENEB_USB_MEDIA
            if (folders)
                hidden = usb_entry_hidden(dirfd(dir), ent->d_name, directory);
            if (hidden > 0)
                continue;
#endif
            size_t length = strlen(ent->d_name);
            if (hidden < 0 || prefix + length >= (saved ? ENTRY_PATH : MAX_FILE_PATH) ||
                (saved ? !deneb_print_job_file_listed(ent->d_name) :
                         length >= MAX_FILENAME || !valid_filename_encoding(ent->d_name, length))) {
#ifdef DENEB_RAM_PREVIEW
                ok = false;
                break;
#else
                info->partial = true;
                continue;
#endif
            }
            /* Count only eligible entries, in directory order. Each scan
             * keeps one page and checks one candidate beyond it. */
            if (skip) {
                --skip;
                continue;
            }
            if (count == MAX_FILES) {
                info->more = true;
                break;
            }
            memcpy(entries[count].name, ent->d_name, length + 1);
            memcpy(entries[count].path, path, prefix);
            memcpy(entries[count].path + prefix, ent->d_name, length + 1);
            entries[count].directory = directory;
#ifdef PRINT_SAVED_JOBS
            entries[count].identity = entry;
#endif
            count++;
        }
    }
    return closedir(dir) || !ok ? -1 : count;
}

/* A NULL folder denotes the flat local job list. The preview child's
 * private /proc path never leaves that process. */
static int scan_print_files(const char *root, const char *subdir, print_file_entry_t *entries,
                            unsigned long long expected_drive, unsigned skip, struct scan_info *info)
{
    *info = (struct scan_info){0};
    char path[MAX_FILE_PATH];
    int prefix = snprintf(path, sizeof(path), "%s/%s",
                          expected_drive ? DENEB_PRINT_JOB_USB_SCAN_DIR : root, subdir ? subdir : "");
    if (prefix < 0 || prefix >= (int)sizeof(path))
        return -1;
    int fd = print_open_beneath(root, subdir ? subdir : "", O_DIRECTORY);
    if (fd < 0)
        return !expected_drive && !skip && (!subdir || !*subdir) && errno == ENOENT ? 0 : -1;
#ifdef DENEB_RAM_PREVIEW
    if (!expected_drive || usb_media_id(fd) != expected_drive) {
        close(fd);
        return -1;
    }
#endif
    return scan_entries(fd, path, subdir != NULL, false, entries, skip, info);
}

#ifndef DENEB_RAM_PREVIEW
/* One page buffer, handed back to LVGL only after the worker publishes
 * completion. A refresh during slow I/O replaces the queued request. */
static struct {
    print_file_entry_t entries[MAX_FILES];
    char folder[MAX_FILE_PATH];
    unsigned offset;
    bool refresh, local;
#ifdef PRINT_USB_MOUNT
    usb_print_mount_t mount;
#endif
#ifdef PRINT_SAVED_JOBS
    bool saved;
    struct stat approval;
#endif
    struct scan_info info;
    int count;
    atomic_bool done;
} device_page;

static bool local_files, device_running, device_queued, queued_refresh;
#ifdef PRINT_USB_MOUNT
/* Only this screen names the drive, while it is open. */
static atomic_bool print_closed;
#endif

#ifdef PRINT_SAVED_JOBS
static int scan_saved_jobs(void)
{
    device_page.info = (struct scan_info){0};
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    if (deneb_sd_acquire_action(&lease, false))
        return -1;
    int count = -1, pin = deneb_sd_pin_approval();
    if (pin >= 0 && !fstat(pin, &device_page.approval)) {
        int fd = deneb_print_job_open_at(lease.volume, DENEB_PRINT_JOB_SPOOL_NAME, O_DIRECTORY);
        if (fd < 0)
            count = errno == ENOENT && !device_page.offset ? 0 : -1;
        else if (flock(fd, LOCK_SH | LOCK_NB))
            close(fd);
        else
            count = scan_entries(fd, DENEB_SAVED_JOB_PREFIX, false, true, device_page.entries,
                                 device_page.offset, &device_page.info);
        if (!print_card_current(&lease, &device_page.approval))
            count = -1;
    }
    if (pin >= 0)
        close(pin);
    deneb_sd_release(&lease);
    return count;
}
#endif

static void *scan_device_page(void *unused)
{
    (void)unused;
    bool ready = true;
#ifdef PRINT_USB_MOUNT
    if (device_page.refresh) {
        ready = usb_media_publish(&print_closed, &device_page.mount);
#ifdef PRINT_SAVED_JOBS
        /* Bind a USB copy to the card accepted at listing. */
        int pin = deneb_sd_pin_approval();
        if (pin < 0 || fstat(pin, &device_page.approval))
            device_page.approval = (struct stat){0};
        if (pin >= 0)
            close(pin);
#endif
    }
#endif
    /* Only a fresh listing chooses the source. Reaching the end of a
     * USB page must never switch the operator to the local spool. */
    int count = -1;
#ifdef PRINT_SAVED_JOBS
    if (device_page.saved)
        count = scan_saved_jobs();
    else
#endif
    if (ready)
        count = scan_print_files(device_page.local ? DENEB_PRINT_JOB_LOCAL_SCAN_DIR :
                                 DENEB_PRINT_JOB_USB_SCAN_DIR, device_page.local ? NULL : device_page.folder,
                                 device_page.entries, 0,
                                 device_page.offset, &device_page.info);
    if (!atomic_load(&cancel_device) && device_page.refresh && !count && !device_page.info.partial) {
        device_page.local = true;
        count = scan_print_files(DENEB_PRINT_JOB_LOCAL_SCAN_DIR, NULL, device_page.entries,
                                 0, 0, &device_page.info);
    }
#ifdef PRINT_USB_MOUNT
    /* A closed screen keeps no name for the drive. */
    if (atomic_load(&print_closed))
        usb_media_unpublish();
#endif
    device_page.count = count;
    atomic_store(&device_page.done, true);
    return NULL;
}

static void discard_device_page(void)
{
    device_queued = false;
    if (device_running)
        atomic_store(&cancel_device, true);
    file_entries = NULL;
    file_count = 0;
    more_files = false;
}

/* All request handling runs on the UI thread. Never wait for media I/O
 * here, including when the screen is destroyed and immediately reopened. */
static bool poll_device_page(const char **notice)
{
    if (device_running) {
        if (!atomic_load(&device_page.done))
            return false;
        device_running = false;
        if (!atomic_load(&cancel_device)) {
#ifdef PRINT_SAVED_JOBS
            /* The last job of a later page is gone. Read the page before it. */
            if (saved_jobs && file_offset && !device_page.count && !device_page.info.partial) {
                file_offset -= MAX_FILES;
                queued_refresh = false;
                device_queued = true;
                return poll_device_page(notice);
            }
#endif
            local_files = device_page.local;
            file_entries = device_page.entries;
            file_count = device_page.count < 0 ? 0 : device_page.count;
            more_files = device_page.count >= 0 && device_page.info.more;
            if (device_page.count < 0 || device_page.info.partial)
                *notice = local_files ? "print.local_incomplete" : "update.incomplete";
            else
                *notice = file_count ? NULL : "print.no_files";
            return true;
        }
    }
    if (!device_queued)
        return false;
    device_queued = false;
    device_page.offset = file_offset;
    strcpy(device_page.folder, folder);
    device_page.refresh = queued_refresh;
    device_page.local = !queued_refresh && local_files;
#ifdef PRINT_SAVED_JOBS
    device_page.saved = saved_jobs;
    if (saved_jobs) {
        device_page.refresh = false;
        device_page.local = true;
    }
#endif
    atomic_store(&device_page.done, false);
    atomic_store(&cancel_device, false);
    pthread_t worker;
    if (pthread_create(&worker, NULL, scan_device_page, NULL)) {
        *notice = device_page.local ? "print.local_incomplete" : "update.incomplete";
        return true;
    }
    pthread_detach(worker);
    device_running = true;
    return false;
}

static void queue_device_page(bool refresh)
{
    queued_refresh = refresh;
    device_queued = true;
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

#ifndef DENEB_RAM_PREVIEW
static bool ready_to_start(void)
{
    if (backend_print_start_allowed())
        return true;
    show_start_hint();
    return false;
}
#endif

static void file_click_cb(lv_event_t *e)
{
#ifdef DENEB_RAM_PREVIEW
    if (scanning)
        return;
#endif
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (!file_entries || idx < 0 || idx >= file_count)
        return;

    if (file_entries[idx].directory) {
        const char *relative = file_entries[idx].path + strlen(USB_PRINT_PREFIX);
        snprintf(folder, sizeof(folder), "%s/", relative);
        load_file_page(0, false);
        return;
    }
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
    show_start_hint();
    fprintf(stderr, "touch-ui: file selected for print: %s (%s)\n", selected_name, selected_path);
#endif
}

#ifdef DENEB_IMAGE_STORAGE
static void populate_file_list(void);
#ifndef DENEB_STATUS_ONLY
extern const screen_ops_t screen_print;
static storage_offer_t card_offer;

static void use_card(lv_event_t *event)
{
    if (storage_use_offer(&card_offer)) {
        populate_file_list();
        return;
    }
    lv_label_set_text(lv_event_get_user_data(event), locale_get("storage.failed"));
}
#endif
#endif

#ifndef DENEB_RAM_PREVIEW
static int preview_fd = -1;
#ifdef PRINT_SAVED_JOBS
static deneb_sd_lease_t review_card = DENEB_SD_LEASE_INIT;
static print_import_t copy;
static bool copying, imported;
/* The review shows a job on the accepted card that may be deleted, even if
 * its preview cannot be read. */
static bool deletable;
static lv_obj_t *copy_notice, *usb_start;

static const struct stat *saved_identity(void)
{
    return imported ? &copy.published : &file_entries[selected_idx].identity;
}

static bool saved_selection_current(void)
{
    return selected_idx >= 0 && selected_idx < file_count &&
           deneb_print_job_identity_current(preview_fd, saved_identity()) &&
           print_card_current(&review_card, &device_page.approval);
}
#endif
#else
static bool preview_ready;
#endif
static print_preview_t review;

/* The USB selection stays intact behind the saved copy's separate review. */
static const char *review_path(void)
{
#ifdef PRINT_SAVED_JOBS
    if (imported)
        return copy.saved.dest_path;
#endif
    return selected_path;
}

static const char *review_name(void)
{
#ifdef PRINT_SAVED_JOBS
    if ((saved_jobs || imported) && *review_path())
        return review_path() + strlen(DENEB_PRINT_JOB_LOCAL_SCAN_DIR "/");
#endif
    return *folder && *review_path() ? review_path() + strlen(USB_PRINT_PREFIX) : selected_name;
}

#ifndef DENEB_RAM_PREVIEW
/* "Starting" says only that a job was sent. A timer ends it, because the
 * page's own refresh pauses while another page covers it. */
static struct {
    lv_timer_t *timer;
    uint32_t sent;
    uint64_t refusal;
    bool failed;
} started;

static void stop_following(void)
{
    if (started.timer)
        lv_timer_delete(started.timer);
    started.timer = NULL;
}

static void follow_start(lv_timer_t *timer)
{
    (void)timer;
    const printer_state_t *s = backend_get_state();
    /* Any active job ends it, also one that replaced the job sent here. An
     * older refusal stays on record until the service takes the job. */
    bool error = s && s->connected && s->has_error;
    bool refused = error && s->file_refusal_id && s->file_refusal_id != started.refusal;
    /* After a failed send, an error without a refusal is an older one. */
    bool reported = refused || (error && !s->file_refusal_id && !started.failed) ||
        (s && s->connected && (s->is_printing || s->is_paused));
    /* An idle report can predate the job, and a lost link brings none. */
    if (!reported && lv_tick_elaps(started.sent) < DENEB_STATUS_STALE_MS)
        return;
    stop_following();
    /* Leave a later message alone. A refused file has its own page, which
     * says why. */
    const char *text = lv_label_get_text(status_msg);
    const char *starting = locale_get("print.starting_fmt");
    size_t prefix = strcspn(starting, "%");
    if ((prefix && !strncmp(text, starting, prefix)) ||
        (refused && !strcmp(text, locale_get("print.send_failed"))))
        lv_label_set_text(status_msg, "");
}

static void start_reviewed_job(void)
{
#ifdef DENEB_IMAGE_STORAGE
    if (deneb_sd_inspect(NULL, false) != DENEB_SD_READY) {
        populate_file_list();
        return;
    }
#endif
    const char *path = review_path();
    if (!*path) {
        lv_label_set_text(status_msg, locale_get("print.select_first"));
        return;
    }
    if (!ready_to_start())
        return;

#ifdef PRINT_SAVED_JOBS
    /* An upload may still be awaiting its own conflict decision, or a Web
     * USB copy may hold the queue. Say so without sending. The print
     * service takes this lock itself when it admits the saved start, so
     * release it first: a reply this panel gives up on can still arrive. */
    if (saved_jobs || imported) {
        int lock = deneb_pending_job_file_lock_empty_default();
        if (lock < 0) {
            /* The hint can use the same words. This is not about the printer. */
            start_hint = NULL;
            lv_label_set_text(status_msg, locale_get("material.busy"));
            return;
        }
        close(lock);
    }
#endif
    const printer_state_t *s = backend_get_state();
    uint64_t refusal = s && s->has_error ? s->file_refusal_id : 0;
    int sent = backend_send_reviewed_job(path, review.token);
    if (sent == 0) {
        /* Continue Anyway answered that the required material is loaded. */
        if (review.material_mismatch)
            deneb_settings_confirm_material(review.required.material_guid);
        const char *slash = strrchr(path, '/');
        lv_label_set_text_fmt(status_msg, locale_get("print.starting_fmt"), slash ? slash + 1 : path);
        fprintf(stderr, "touch-ui: sent REVIEWED_JOB command for %s\n", path);
    } else {
        lv_label_set_text(status_msg, locale_get("print.send_failed"));
        fprintf(stderr, "touch-ui: failed to send REVIEWED_JOB command for %s\n", path);
    }
    stop_following();
    started.sent = lv_tick_get();
    started.refusal = refusal;
    started.failed = sent != 0;
    started.timer = lv_timer_create(follow_start, 250, NULL);
}
#endif

static lv_image_dsc_t picture = {
    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                .w = 116, .h = 116, .stride = 232 },
    .data_size = 116 * 116 * 2
};

#ifndef DENEB_RAM_PREVIEW
static lv_timer_t *estimate_timer;
static bool estimate_requested;

static void stop_estimate(void)
{
    if (estimate_timer)
        lv_timer_delete(estimate_timer);
    estimate_timer = NULL;
    estimate_requested = false;
}
#endif

static void close_review(void)
{
#ifndef DENEB_RAM_PREVIEW
    stop_estimate();
    if (preview_fd >= 0) close(preview_fd);
    preview_fd = -1;
#ifdef PRINT_SAVED_JOBS
    if (copying)
        print_import_cancel(&copy);
    copy_notice = usb_start = NULL;
    deletable = false;
    deneb_sd_release(&review_card);
#endif
#endif
    if (picture.data) {
        lv_image_cache_drop(&picture);
        free((void *)picture.data);
        picture.data = NULL;
    }
}

static void material_text(const char *guid, char *out, size_t size)
{
    if (deneb_print_profile_material_full_name(guid, out, size))
        snprintf(out, size, "%s", locale_get("material.current_unknown"));
}

#ifndef DENEB_RAM_PREVIEW
/* Recheck the file and settings that the user reviewed, then send it.
 * Nothing on these pages heats or moves the printer. */
static void send_if_current(void)
{
    bool current = preview_fd >= 0 && preview_current(review_path(), &review);
#ifdef PRINT_SAVED_JOBS
    if (current && (saved_jobs || imported))
        current = saved_selection_current();
#endif
    if (current)
        start_reviewed_job();
    else
        lv_label_set_text(status_msg, locale_get("print.changed"));
}

/* Warn and confirm: a mismatch never blocks the job by itself. */
static void mismatch_cancel(lv_event_t *e)
{
    (void)e;
    screen_mgr_pop();
}

static void mismatch_continue(lv_event_t *e)
{
    (void)e;
    send_if_current();
    screen_mgr_pop();
    screen_mgr_pop();
}

static lv_obj_t *open_mismatch(void)
{
    deneb_pending_change_t material = { .required = review.material_mismatch };
    deneb_pending_change_t nozzle = { .required = review.nozzle_mismatch };
    if (*review.loaded)
        material_text(review.loaded, material.loaded, sizeof(material.loaded));
    material_text(review.required.material_guid, material.target, sizeof(material.target));
    if (*review.nozzle)
        snprintf(nozzle.loaded, sizeof(nozzle.loaded), "%s mm", review.nozzle);
    snprintf(nozzle.target, sizeof(nozzle.target), "%s mm", review.required.nozzle_size);
    lv_obj_t *page = ui_create_screen(8, 0, false), *status;
    lv_obj_t *actions = print_conflict_card(page, review_name(), &material, &nozzle, &status, NULL);
    ui_create_btn(actions, 132, 38, locale_get("print_conflict.cancel"), &deneb_font_12,
                  UI_BTN_DEFAULT, mismatch_cancel, NULL, NULL);
    lv_obj_t *proceed = ui_create_btn(actions, 140, 38, locale_get("print_conflict.continue"),
                                      &deneb_font_12, UI_BTN_PRIMARY, mismatch_continue, NULL, NULL);
    /* A rebuilt stack reopens the review first. If that lost the file,
     * offer Cancel only. */
    if (preview_fd < 0) {
        lv_obj_add_state(proceed, LV_STATE_DISABLED);
        lv_label_set_text(status, locale_get("print.changed"));
    }
    return page;
}

static const screen_ops_t screen_print_mismatch = {
    .name = "print_conflict.title", .create = open_mismatch,
    .show_back = false
};

static void confirm_job(lv_event_t *e)
{
    if (lv_obj_has_state(lv_event_get_target(e), LV_STATE_DISABLED))
        return;
    if (review.mismatch && preview_fd >= 0) {
        if (ready_to_start())
            screen_mgr_push(&screen_print_mismatch);
        else
            screen_mgr_pop();
        return;
    }
    send_if_current();
    screen_mgr_pop();
}
#endif

static lv_obj_t *review_label(lv_obj_t *parent, int width, const char *text, uint32_t color)
{
    lv_obj_t *line = lv_label_create(parent);
    lv_obj_set_width(line, width);
    lv_label_set_long_mode(line, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(line, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(line, &deneb_font_12, 0);
    lv_obj_set_style_text_color(line, lv_color_hex(color), 0);
    lv_label_set_text(line, text);
    return line;
}

static void review_line(lv_obj_t *parent, const char *text, uint32_t color)
{
    review_label(parent, 292, text, color);
}

static void show_estimate(lv_obj_t *name, int seconds)
{
    char duration[20];
    snprintf(duration, sizeof(duration), "~%d:%02d:%02d",
             seconds / 3600, seconds / 60 % 60, seconds % 60);
    lv_obj_set_width(name, 192);
    lv_obj_t *label = review_label(lv_obj_get_parent(name), 96, duration, UI_COLOR_TEXT);
    lv_obj_align(label, LV_ALIGN_RIGHT_MID, 0, 0);
}

#ifndef DENEB_RAM_PREVIEW
/* One reader even across Back and a second review. A slow device can
 * delay a time hint, never navigation. No worker holds an LVGL object. */
static struct {
    atomic_bool running;
    int fd, lock, seconds;
    char token[65];
} estimate;

static void *read_estimate(void *unused)
{
    (void)unused;
    deneb_print_job_file_metadata_t meta;
    int rc = deneb_print_job_review_worker(estimate.fd, &meta, estimate.token);
    estimate.seconds = rc == 0 ? meta.print_time_seconds : 0;
    close(estimate.fd);
    if (estimate.lock >= 0)
        close(estimate.lock);
    atomic_store(&estimate.running, false);
    return NULL;
}

static void poll_estimate(lv_timer_t *timer)
{
    if (atomic_load(&estimate.running))
        return;
    if (estimate_requested) {
        if (estimate.seconds > 0 && !strcmp(review.token, estimate.token))
            show_estimate(lv_timer_get_user_data(timer), estimate.seconds);
        stop_estimate();
        return;
    }
    int lock = -1;
#ifdef PRINT_SAVED_JOBS
    /* Keep maintenance excluded if Back releases the saved review. */
    lock = review_card.lock;
#endif
    estimate.fd = fcntl(preview_fd, F_DUPFD_CLOEXEC, 0);
    estimate.lock = lock < 0 ? -1 : fcntl(lock, F_DUPFD_CLOEXEC, 0);
    pthread_t thread;
    atomic_store(&estimate.running, true);
    if (estimate.fd >= 0 && (lock < 0 || estimate.lock >= 0) &&
        !pthread_create(&thread, NULL, read_estimate, NULL)) {
        pthread_detach(thread);
        estimate_requested = true;
        return;
    }
    atomic_store(&estimate.running, false);
    if (estimate.fd >= 0) close(estimate.fd);
    if (estimate.lock >= 0) close(estimate.lock);
    stop_estimate();
}
#endif

static void review_profile(lv_obj_t *parent, const char *title, const char *guid,
                           const char *size, uint32_t color)
{
    char material[160], line[192];
    material_text(guid, material, sizeof(material));
    snprintf(line, sizeof(line), "%s   /   %s", material, *size ? size : "?");
    review_label(parent, 168, title, UI_COLOR_TEXT_DIM);
    review_label(parent, 168, line, color);
}

/* The decoded preview, or a plain frame when the file has none or it is
 * malformed. Both take the same 116 x 116 space. */
static void review_picture(lv_obj_t *row)
{
    if (picture.data) {
        lv_image_set_src(lv_image_create(row), &picture);
        return;
    }
    lv_obj_t *frame = ui_create_card(row, 116, 116, 4);
    lv_obj_t *label = lv_label_create(frame);
    lv_obj_set_width(label, 100);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(label, &deneb_font_12, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_label_set_text(label, locale_get("print.no_preview"));
    lv_obj_center(label);
}

#if defined(PRINT_SAVED_JOBS) && defined(PRINT_USB_MOUNT)
static const screen_ops_t screen_review;

static void save_gcode(lv_event_t *event)
{
    lv_obj_set_hidden(copy_notice, false);
    if (copying || !backend_print_start_allowed()) {
        lv_label_set_text(copy_notice, locale_get("material.busy"));
        return;
    }
    if (selected_idx < 0 || selected_idx >= file_count ||
        strncmp(selected_path, USB_PRINT_PREFIX, strlen(USB_PRINT_PREFIX)) ||
        strlen(selected_path + strlen(USB_PRINT_PREFIX)) >= sizeof(copy.relative)) {
        lv_label_set_text(copy_notice, locale_get("print.changed"));
        return;
    }
    copy.source = fcntl(preview_fd, F_DUPFD_CLOEXEC, 0);
    strcpy(copy.relative, selected_path + strlen(USB_PRINT_PREFIX));
    copy.listed = file_entries[selected_idx].identity;
    copy.approval = device_page.approval;
    copy.mount = device_page.mount;
    memcpy(copy.review.token, review.token, sizeof(copy.review.token));
    atomic_store(&copy.cancel, false);
    atomic_store(&copy.handoff, false);
    atomic_store(&copy.done, false);
    pthread_t worker;
    if (copy.source < 0 || pthread_create(&worker, NULL, print_import_worker, &copy)) {
        if (copy.source >= 0)
            close(copy.source);
        lv_label_set_text(copy_notice, locale_get("print.import_failed"));
        return;
    }
    pthread_detach(worker);
    copying = true;
    if (usb_start)
        lv_obj_add_state(usb_start, LV_STATE_DISABLED);
    lv_obj_add_state(lv_event_get_target(event), LV_STATE_DISABLED);
    lv_label_set_text(copy_notice, locale_get("print.importing"));
}

static void refresh_copy(void)
{
    if (!copying || !atomic_load(&copy.done))
        return;
    copying = false;
    if (atomic_load(&copy.cancel) || !copy_notice)
        return;
    if (copy.error) {
        if (usb_start)
            lv_obj_remove_state(usb_start, LV_STATE_DISABLED);
        lv_label_set_text(copy_notice, locale_get(copy.error));
        return;
    }
    imported = true;
    screen_mgr_replace(&screen_review);
}
#endif

#ifdef PRINT_SAVED_JOBS
/* One deletion at a time. The worker owns the queue reservation and no
 * screen object. The page stays until the result is known. */
static struct {
    char name[ENTRY_NAME], id[65];
    int queue;
    deneb_saved_delete_t result;
    bool other_card;
    atomic_bool done;
} deletion;
static bool deleting, delete_ended;
static lv_obj_t *delete_status, *delete_button, *delete_cancel, *delete_cancel_label;

static void *delete_worker(void *unused)
{
    (void)unused;
    deletion.result = deneb_saved_job_delete(deletion.name, deletion.id);
    /* A card that was not accepted fails like any other card problem. */
    deletion.other_card = deletion.result == DENEB_SAVED_DELETE_FAILED &&
                          deneb_sd_inspect(NULL, false) == DENEB_SD_CHANGED;
    close(deletion.queue);
    atomic_store(&deletion.done, true);
    return NULL;
}

/* An attempt gives up the review's file and card, so both pages close and
 * the list is read again. */
static void leave_delete(void)
{
    screen_mgr_pop();
    screen_mgr_pop();
    if (saved_jobs)
        load_file_page(file_offset, false);
}

/* The attempt is over. Say why, and leave only the way back. */
static void show_delete_reason(deneb_saved_delete_t result, bool other_card)
{
    static const char *const reasons[] = {
        [DENEB_SAVED_DELETE_UNKNOWN] = "print.delete_unknown",
        [DENEB_SAVED_DELETE_BUSY] = "print.delete_busy",
        [DENEB_SAVED_DELETE_CHANGED] = "print.changed",
        [DENEB_SAVED_DELETE_FAILED] = "print.delete_failed"
    };
    delete_ended = true;
    lv_label_set_text(delete_status, locale_get(other_card ? "storage.changed" : reasons[result]));
    lv_obj_set_hidden(delete_button, true);
    lv_label_set_text(delete_cancel_label, locale_get("print_conflict.close"));
    lv_obj_remove_state(delete_cancel, LV_STATE_DISABLED);
}

static void refresh_delete(void)
{
    if (!deleting || !atomic_load(&deletion.done))
        return;
    deleting = false;
    if (deletion.result == DENEB_SAVED_DELETE_DONE) {
        leave_delete();
        lv_label_set_text_fmt(status_msg, locale_get("print.deleted_fmt"), deletion.name);
        return;
    }
    show_delete_reason(deletion.result, deletion.other_card);
}

static void cancel_delete(lv_event_t *event)
{
    (void)event;
    if (delete_ended)
        leave_delete();
    else
        screen_mgr_pop();
}

static void confirm_delete(lv_event_t *event)
{
    (void)event;
    /* The status feed may lag. As the Web API does, reserve the empty
     * queue, then ask the print service. Keep the queue until the worker
     * ends, so nothing can wait for or start this file meanwhile. */
    int queue = deneb_pending_job_file_lock_empty_default();
    if (queue < 0 || atomic_load(&estimate.running) || !backend_print_start_allowed() ||
        backend_send_command(DENEB_COMMAND_VERB_CHECK_IDLE, "{}")) {
        if (queue >= 0)
            close(queue);
        lv_label_set_text(delete_status, locale_get("print.delete_busy"));
        return;
    }
    strcpy(deletion.name, strrchr(review_path(), '/') + 1);
    if (!deneb_saved_job_id(&device_page.approval, deletion.name, saved_identity(), deletion.id))
        deletion.id[0] = '\0';
    deletion.queue = queue;
    deletion.result = DENEB_SAVED_DELETE_FAILED;
    deletion.other_card = false;
    atomic_store(&deletion.done, false);

    /* The review holds a shared card lease, which would refuse our own
     * deletion. Its open file would also move the freeing to this thread. */
    stop_estimate();
    if (preview_fd >= 0)
        close(preview_fd);
    preview_fd = -1;
    deneb_sd_release(&review_card);
    deleting = true;
    lv_obj_add_state(delete_button, LV_STATE_DISABLED);
    lv_obj_add_state(delete_cancel, LV_STATE_DISABLED);
    lv_label_set_text(delete_status, locale_get("print.deleting"));
    pthread_t worker;
    if (pthread_create(&worker, NULL, delete_worker, NULL)) {
        close(queue);
        atomic_store(&deletion.done, true);
    } else {
        pthread_detach(worker);
    }
}

/* Both buttons stay above the review's own row, so that a second tap on
 * its Delete button cannot confirm. */
static lv_obj_t *delete_layout(void)
{
    lv_obj_t *page = ui_create_screen(10, 0, false);
    const char *slash = strrchr(review_name(), '/');
    lv_obj_t *name = review_label(page, 300, slash ? slash + 1 : review_name(), UI_COLOR_CYAN);
    lv_obj_set_style_text_font(name, &deneb_font_14, 0);
    lv_obj_align(name, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_t *question = review_label(page, 300, locale_get("print.delete_confirm"), UI_COLOR_TEXT);
    lv_label_set_long_mode(question, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_align(question, LV_ALIGN_TOP_MID, 0, 28);
    delete_cancel = ui_create_btn(page, 142, 40, locale_get("print.cancel"), &deneb_font_14,
                                  UI_BTN_DEFAULT, cancel_delete, NULL, &delete_cancel_label);
    lv_obj_align(delete_cancel, LV_ALIGN_TOP_LEFT, 0, 80);
    delete_button = ui_create_btn(page, 142, 40, locale_get("print.delete"), &deneb_font_14,
                                  UI_BTN_DANGER, confirm_delete, NULL, NULL);
    lv_obj_align(delete_button, LV_ALIGN_TOP_RIGHT, 0, 80);
    delete_status = review_label(page, 300, "", UI_COLOR_WARN);
    lv_label_set_long_mode(delete_status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_align(delete_status, LV_ALIGN_TOP_MID, 0, 130);
    delete_ended = false;
    return page;
}

static lv_obj_t *open_delete(void)
{
    lv_obj_t *page = delete_layout();
    /* A rebuilt stack reopens the review first. If that lost the file,
     * offer Cancel only. */
    if (!deletable) {
        lv_obj_add_state(delete_button, LV_STATE_DISABLED);
        lv_label_set_text(delete_status, locale_get("print.changed"));
    }
    return page;
}

static void ask_delete(lv_event_t *event)
{
    (void)event;
    static const screen_ops_t confirm = {
        .name = "print.delete", .create = open_delete, .show_back = false,
        .refresh = refresh_delete, .refresh_period_ms = 100
    };
    screen_mgr_push(&confirm);
}

/* Start only for a job whose preview was read. Delete keeps its place. */
static void saved_actions(lv_obj_t *page, bool ready)
{
    lv_obj_t *actions = ui_create_transparent_box(page, 304, 36);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(actions, ready ? LV_FLEX_ALIGN_SPACE_BETWEEN : LV_FLEX_ALIGN_END,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (ready)
        ui_create_btn(actions, 172, 36, locale_get("print.start"),
                      &deneb_font_12, UI_BTN_PRIMARY, confirm_job, NULL, NULL);
    ui_create_btn(actions, 100, 36, locale_get("print.delete"),
                  &deneb_font_12, UI_BTN_DEFAULT, ask_delete, NULL, NULL);
}
#endif

/* Lay out the review from the loaded state: the name, the preview or its
 * frame beside the requirements, then Start or the preview notice. */
static lv_obj_t *render_review(bool ready, bool ufp)
{
    lv_obj_t *page = ui_create_screen(6, 2, true);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *title = ui_create_transparent_box(page, 292, lv_font_get_line_height(&deneb_font_12));
    lv_obj_t *name = review_label(title, 292, review_name(), UI_COLOR_CYAN);
    lv_obj_align(name, LV_ALIGN_LEFT_MID, 0, 0);
    if (!ready) {
#ifdef PRINT_SAVED_JOBS
        if (deletable) {
            lv_obj_t *box = ui_create_transparent_box(page, 292, 116);
            lv_obj_center(review_label(box, 292, locale_get("print.unreadable"), UI_COLOR_WARN));
            saved_actions(page, false);
            return page;
        }
#endif
        review_line(page, locale_get("print.changed"), UI_COLOR_WARN);
        return page;
    }
    lv_obj_t *row = ui_create_transparent_box(page, 292, 116);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    review_picture(row);
    lv_obj_t *info = ui_create_transparent_box(row, 168, 116);
    lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(info, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (ufp) {
#if defined(PRINT_SAVED_JOBS) && defined(PRINT_USB_MOUNT)
        if (!local_files) {
            copy_notice = review_label(info, 168, locale_get("print.import_hint"), UI_COLOR_TEXT);
            lv_label_set_long_mode(copy_notice, LV_LABEL_LONG_MODE_WRAP);
            ui_create_btn(page, 252, 36, locale_get("print.import"), &deneb_font_12,
                          UI_BTN_PRIMARY, save_gcode, NULL, NULL);
            return page;
        }
#endif
        lv_obj_t *notice = review_label(info, 168, locale_get("print.archive"), UI_COLOR_WARN);
        lv_label_set_long_mode(notice, LV_LABEL_LONG_MODE_WRAP);
        return page;
    }
    if (review.required.print_time_seconds > 0)
        show_estimate(name, review.required.print_time_seconds);
#ifndef DENEB_RAM_PREVIEW
    else if (preview_fd >= 0)
        estimate_timer = lv_timer_create(poll_estimate, 100, name);
#endif
    review_label(info, 168, locale_get("print.requirements"), UI_COLOR_TEXT_DIM);
    review_profile(info, locale_get("print_conflict.loaded"), review.loaded, review.nozzle, UI_COLOR_TEXT);
    review_profile(info, locale_get("print_conflict.required"), review.required.material_guid,
                   review.required.nozzle_size, review.mismatch ? UI_COLOR_WARN : UI_COLOR_TEXT);
    if (review.mismatch)
        review_label(info, 168, locale_get("print_conflict.title"), UI_COLOR_WARN);
#ifdef DENEB_RAM_PREVIEW
    preview_notice(page);
#else
#if defined(PRINT_SAVED_JOBS) && defined(PRINT_USB_MOUNT)
    if (!local_files && !imported) {
        /* The print reads the file from the drive until it ends. A failed
         * save still leaves that choice, so its message gets its own line. */
        lv_obj_set_style_pad_ver(page, 4, 0);
        lv_obj_set_style_pad_gap(page, 0, 0);
        review_label(page, 292, locale_get("print.keep_usb"), UI_COLOR_TEXT);
        copy_notice = review_label(page, 292, "", UI_COLOR_WARN);
        lv_obj_set_hidden(copy_notice, true);
        lv_obj_t *actions = ui_create_transparent_box(page, 304, 36);
        lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        usb_start = ui_create_btn(actions, 148, 36, locale_get("print.start"),
                                  &deneb_font_12, UI_BTN_PRIMARY, confirm_job, NULL, NULL);
        ui_create_btn(actions, 148, 36, locale_get("print.import"),
                      &deneb_font_12, UI_BTN_DEFAULT, save_gcode, NULL, NULL);
        return page;
    }
#endif
#ifdef PRINT_SAVED_JOBS
    if (saved_jobs || imported) {
        saved_actions(page, true);
        return page;
    }
#endif
    ui_create_btn(page, 252, 36, locale_get("print.start"),
                  &deneb_font_12, UI_BTN_PRIMARY, confirm_job, NULL, NULL);
#endif
    return page;
}

static lv_obj_t *open_review(void)
{
    bool ufp = deneb_print_job_file_has_extension(review_path(), ".ufp");
#ifdef DENEB_RAM_PREVIEW
    return render_review(preview_ready, ufp);
#else
    char proc[48];
#ifdef PRINT_SAVED_JOBS
    if (imported) {
        preview_fd = copy.reader;
        review_card = copy.card;
        review = copy.review;
        picture.data = copy.pixels;
        deletable = true;
        return render_review(true, false);
    }
    if (saved_jobs && (deneb_sd_acquire_ready(&review_card) ||
        !print_card_current(&review_card, &device_page.approval))) {
        deneb_sd_release(&review_card);
        return render_review(false, false);
    }
#endif
    preview_fd = preview_open(review_path(), &review, proc);
#ifdef PRINT_SAVED_JOBS
    if (saved_jobs) {
        bool unreadable = preview_fd < 0 && selected_idx >= 0 && selected_idx < file_count;
        bool current = preview_fd >= 0 && saved_selection_current();
        if (!current)
            close_review();
        /* The delete steps check again that this is the listed file. */
        deletable = current || unreadable;
    }
#endif
    if (preview_fd >= 0)
        picture.data = ufp ? deneb_print_job_file_read_ufp_thumbnail(proc) :
                             deneb_print_job_file_read_gcode_thumbnail_fd(preview_fd);
    return render_review(preview_fd >= 0, ufp);
#endif
}

#ifdef DENEB_RAM_PREVIEW
/* A late lookup keeps what is shown. A failed one clears stale rows or an
 * open review, and the list says that the scan is incomplete until a
 * lookup answers. A queued page has no rows to expose and stays queued, so
 * it loads without another tap once the identity is confirmed. */
static void refresh_review(void)
{
    unsigned long long drive = chosen_drive;
    usb_lookup_t check = usb_media_lookup(&drive);
    if (check != USB_LOOKUP_FAILED && (check != USB_LOOKUP_READY || drive == listed_drive))
        return;
    screen_mgr_pop();
    /* The list has just looked again and may have kept its rows. */
    if (check == USB_LOOKUP_FAILED && file_list) {
        lookup_failed = true;
        load_usb_page(0, 0, true);
    }
}

static usb_lookup_t listing_identity(unsigned long long *drive, bool page_change)
{
    usb_lookup_t check = usb_media_lookup(drive);
    bool repeated = lookup_failed;
    lookup_failed = check == USB_LOOKUP_FAILED;
    if (check == USB_LOOKUP_READY)
        chosen_drive = *drive;
    if (!lookup_failed || page_change)
        return check;
    if (!retry_listing)
        load_usb_page(0, 0, true);
    else if (!repeated)
        load_usb_page(listed_drive, file_offset, true);
    return check;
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
#elif defined(PRINT_SAVED_JOBS) && defined(PRINT_USB_MOUNT)
    .refresh = refresh_copy, .refresh_period_ms = 100,
#endif
    .name = "print.review", .create = open_review, .destroy = close_review, .show_back = true
};

#ifdef BACKEND_COMM_STUB
/* Catalog capture: a placeholder name, a nozzle and material mismatch
 * and a preview drawn here as a plain block. Nothing is read from USB. */
#define EXAMPLE_RGB565(r, g, b) \
    (uint16_t)(((r) & 0xf8) << 8 | ((g) & 0xfc) << 3 | (b) >> 3)

static lv_obj_t *review_example(bool archive)
{
    snprintf(selected_name, sizeof(selected_name), "%s",
             archive ? "Lenses/Macro Lens Cap.ufp" : "Bracket.gcode");
    review = (print_preview_t){ .nozzle = "0.4", .mismatch = true,
                                .material_mismatch = true, .nozzle_mismatch = true };
    if (!archive)
        review.required.print_time_seconds = 6322;
    snprintf(review.loaded, sizeof(review.loaded), "%s", deneb_print_profile_material_choice(0)->guid);
    snprintf(review.required.material_guid, sizeof(review.required.material_guid), "%s",
             deneb_print_profile_material_choice(2)->guid);
    snprintf(review.required.nozzle_size, sizeof(review.required.nozzle_size), "0.6");
    unsigned char *pixels = malloc(picture.data_size);
    for (unsigned y = 0; pixels && y < 116; y++) {
        for (unsigned x = 0; x < 116; x++) {
            /* Front, top and side faces of a block on the decoder backdrop. */
            uint16_t color = EXAMPLE_RGB565(10, 10, 26);
            if (x >= 24 && x < 84 && y >= 44 && y < 96)
                color = EXAMPLE_RGB565(229, 169, 59);
            else if (y >= 28 && y < 44 && x >= 24 + (44 - y) && x < 84 + (44 - y))
                color = EXAMPLE_RGB565(245, 208, 130);
            else if (x >= 84 && x < 100 && y + (x - 84) >= 44 && y + (x - 84) < 96)
                color = EXAMPLE_RGB565(150, 105, 30);
            pixels[(y * 116 + x) * 2] = color & 0xff;
            pixels[(y * 116 + x) * 2 + 1] = color >> 8;
        }
    }
    picture.data = pixels;
    return render_review(true, archive);
}

static lv_obj_t *review_example_create(void) { return review_example(false); }

const screen_ops_t screen_print_review_example = {
    .name = "print.review", .create = review_example_create, .destroy = close_review,
    .show_back = true
};
#ifdef PRINT_SAVED_JOBS
static lv_obj_t *saved_review_example(void)
{
    saved_jobs = true;
    strcpy(selected_path, DENEB_SAVED_JOB_PREFIX "Bracket.gcode");
    local_files = true;
    return review_example(false);
}

static lv_obj_t *delete_example(void)
{
    saved_jobs = true;
    strcpy(selected_path, DENEB_SAVED_JOB_PREFIX "Bracket.gcode");
    return delete_layout();
}

static lv_obj_t *delete_unknown_example(void)
{
    lv_obj_t *page = delete_example();
    show_delete_reason(DENEB_SAVED_DELETE_UNKNOWN, false);
    return page;
}

static void close_saved_example(void)
{
    close_review();
    saved_jobs = local_files = false;
    selected_path[0] = '\0';
}

const screen_ops_t screen_saved_review_example = {
    .name = "print.review", .create = saved_review_example, .destroy = close_saved_example,
    .show_back = true
};
const screen_ops_t screen_saved_delete_example = {
    .name = "print.delete", .create = delete_example, .destroy = close_saved_example
};
const screen_ops_t screen_saved_delete_unknown_example = {
    .name = "print.delete", .create = delete_unknown_example, .destroy = close_saved_example
};
#endif
#if defined(PRINT_SAVED_JOBS) && defined(PRINT_USB_MOUNT)
static lv_obj_t *import_example_create(void) { return review_example(true); }

const screen_ops_t screen_print_import_example = {
    .name = "print.review", .create = import_example_create, .destroy = close_review,
    .show_back = true
};
#endif
#endif

static void review_cb(lv_event_t *e)
{
    (void)e;
#ifdef PRINT_SAVED_JOBS
    imported = false;
#endif
#ifdef DENEB_RAM_PREVIEW
    if (scanning)
        return;
    unsigned long long drive = chosen_drive;
    /* As for a list tap, never review on a reading from before this tap. */
    usb_media_lookup_fresh();
    usb_lookup_t check = listing_identity(&drive, false);
    if (check == USB_LOOKUP_FAILED) {
        lv_label_set_text(status_msg, locale_get("update.incomplete"));
        return;
    }
    if (check == USB_LOOKUP_READY && (!listed_drive || drive != listed_drive)) {
        load_usb_page(drive, 0, false);
        return;
    }
#endif
    if (!selected_path[0])
        lv_label_set_text(status_msg, locale_get("print.select_first"));
#ifdef DENEB_RAM_PREVIEW
    else if (check == USB_LOOKUP_PENDING) {
        /* Keep the tap while the lookup is late. The refresh carries it
         * out once it has confirmed the same drive. */
        retry_review = true;
        lv_label_set_text(status_msg, locale_get("update.scanning"));
    } else
        request_review();
#else
    else if (ready_to_start())
        screen_mgr_push(&screen_review);
#endif
}

static void change_material_cb(lv_event_t *e)
{
    (void)e;
    screen_mgr_push(&screen_material);
}

#ifndef DENEB_RAM_PREVIEW
static void control_cb(lv_event_t *e)
{
    print_controls_request((print_button_t)(uintptr_t)lv_event_get_user_data(e));
    update_controls(backend_get_state(), true);
}
#endif

#ifdef DENEB_RAM_PREVIEW
struct listing {
    print_file_entry_t entries[MAX_FILES];
    int count;
    bool more;
};

/* Only the child opens the USB directory. Its detached mount lives for
 * one scan or review and is never visible in the parent's mount table. */
static bool send_packet(const void *data, size_t size)
{
    return send(STDOUT_FILENO, data, size, MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)size;
}

int usb_scan_child(const char *drive, const char *offset, const char *subdir, const char *name)
{
    char *end;
    char root[MAX_FILE_PATH];
    unsigned long long expected = usb_media_root(drive, root, sizeof(root));
    if (!expected)
        return 1;
    errno = 0;
    unsigned long skip = strtoul(offset, &end, 10);
    if (*offset < '0' || *offset > '9' || *end || errno || skip > UINT_MAX || skip % MAX_FILES)
        return 1;
    if (name) {
        char path[MAX_FILE_PATH], proc[48], model[MAX_FILENAME + sizeof(".gcode")];
        size_t length = strlen(name);
        if (strchr(name, '/') || length >= MAX_FILENAME || !valid_filename_encoding(name, length) ||
            !print_usb_job_name(name, model, sizeof(model)) ||
            snprintf(path, sizeof(path), "%s%s", subdir, name) >= (int)sizeof(path))
            return 1;
        print_preview_t data;
        int fd = preview_open_on_drive(root, path, &data, proc, expected);
        if (fd < 0)
            return 1;
        unsigned char *pixels = deneb_print_job_file_has_extension(name, ".ufp") ?
            deneb_print_job_file_read_ufp_thumbnail(proc) :
            deneb_print_job_file_read_gcode_thumbnail_fd(fd);
        close(fd);
        bool ok = send_packet(&data, sizeof(data)) &&
                  (!pixels || send_packet(pixels, picture.data_size));
        free(pixels);
        return !ok;
    }
    struct listing result = {0};
    struct scan_info info;
    result.count = scan_print_files(root, subdir, result.entries, expected, (unsigned)skip, &info);
    result.more = info.more;
    return result.count < 0 || !send_packet(&result, sizeof(result));
}

/* One worker supervises one scan. Closing the screen cancels it even if
 * readdir is still waiting. No worker ever holds an LVGL reference. */
static struct {
    struct listing result;
    char folder[MAX_FILE_PATH];
    char name[MAX_FILENAME];
    print_preview_t metadata;
    _Atomic(unsigned char *) pixels;
    bool ok;
    unsigned long long drive;
    unsigned offset;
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
    /* Either format may follow its metadata with one decoded preview. */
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
    return true;
}

static bool run_scan(void)
{
    char id[32], offset[16];
    snprintf(id, sizeof(id), "%llu", scan.drive);
    snprintf(offset, sizeof(offset), "%u", scan.offset);
    char *const args[] = {"deneb-ui", "--scan-usb", id, offset, scan.folder,
                          scan.name[0] ? scan.name : NULL, NULL};
    int fd = usb_child_scan(args, &scan.pending, &scan.cancel);
    if (fd < 0)
        return false;
    bool ok = read_result(fd);
    close(fd);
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
    strcpy(scan.folder, folder);
    scan.offset = file_offset;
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
    unsigned long long drive = chosen_drive;
    bool queued = retry_review, failed = lookup_failed;
    usb_lookup_t check = listing_identity(&drive, false);
    if (check != USB_LOOKUP_READY) {
        /* A failed lookup drops a queued review with its rows. Say so. */
        if (check == USB_LOOKUP_FAILED && queued) {
            retry_review = false;
            lv_label_set_text(status_msg, locale_get("update.incomplete"));
        }
        return;
    }
    if (scanning) {
        if (!atomic_load(&scan.done)) {
            /* A scan that a failed lookup stopped is still ending. Say
             * that the page is scanning again now that a lookup answered. */
            if ((!discard_scan && drive != listed_drive) || failed)
                load_usb_page(drive, 0, false);
            return;
        }
        scanning = false;
        if (discard_scan || drive != scan.drive) {
            free(atomic_exchange(&scan.pixels, NULL));
            load_usb_page(drive, 0, false);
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
        more_files = scan.ok && scan.result.more;
        draw_file_list(scan.pending ? "usb.waiting" :
                       !scan.ok ? "update.incomplete" :
                       file_count ? NULL : "print.no_files");
    } else if (drive != listed_drive || (!listed_drive && retry_listing)) {
        load_usb_page(drive, 0, false);
    } else if (retry_review) {
        request_review();
    } else if (retry_listing) {
        /* This refresh already verified the disk. A second lookup here
         * could time out again and lose the requested page. */
        if (!listing_blocked()) {
            retry_listing = false;
            lv_obj_clean(file_list);
            /* A tap may have reported a failed lookup since. */
            lv_label_set_text(status_msg, "");
            draw_file_list(start_scan(NULL) ? "update.scanning" : "update.incomplete");
        }
    } else if (scan.pending && usb_child_finished(&scan.pending)) {
        if (listed_drive != scan.drive)
            return;
        /* A timed-out review remains retryable after its reader exits. */
        if (!scan.name[0]) {
            lv_obj_clean(file_list);
            draw_file_list("update.incomplete");
        }
    }
}

static void load_file_page(unsigned offset, bool refresh)
{
    /* Refresh looks for any drive. Another page belongs to this one. */
    if (refresh)
        chosen_drive = 0;
    unsigned long long drive = chosen_drive;
    /* A refresh may have left a request open from before this tap. The
     * stick may have changed since, so never load a page on its answer. */
    usb_media_lookup_fresh();
    usb_lookup_t check = listing_identity(&drive, !refresh);
    if (refresh)
        folder[0] = '\0';
    /* Keep the tap while the lookup is late or has to start again. The
     * refresh loads the page once it has confirmed the drive. */
    if (check != USB_LOOKUP_READY)
        load_usb_page(listed_drive, offset, true);
    else
        load_usb_page(drive, drive == listed_drive ? offset : 0, false);
}

static void load_usb_page(unsigned long long drive, unsigned offset, bool deferred)
#else
static void load_file_page(unsigned offset, bool refresh)
#endif
{
#ifdef DENEB_RAM_PREVIEW
    if (drive != listed_drive)
#else
    if (refresh)
#endif
        folder[0] = '\0';
    lv_obj_clean(file_list);
    lv_obj_scroll_to_y(file_list, 0, LV_ANIM_OFF);
    file_offset = offset;
    more_files = false;
    lv_label_set_text(status_msg, "");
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
    /* A load that waits for a lookup must not say that it is scanning
     * after that lookup has failed. It stays queued either way. */
    const char *waiting = deferred && lookup_failed ? "update.incomplete" : "update.scanning";
    if (scanning) {
        cancel_scan();
        draw_file_list(waiting);
        return;
    }
    listed_drive = drive;
    bool blocked = listed_drive && listing_blocked();
    retry_listing = deferred || blocked;
    if (retry_listing) {
        draw_file_list(blocked ? "usb.waiting" : waiting);
        return;
    }
    const char *empty_key = "preview.no_usb";
    if (listed_drive)
        empty_key = start_scan(NULL) ? "update.scanning" : "update.incomplete";
#else
    discard_device_page();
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
        storage_choices(&card_offer, &screen_print, file_list, warning,
                        284, 30, &deneb_font_12, use_card);
#endif
        return;
    }
#endif
    queue_device_page(refresh);
    const char *empty_key;
    if (!poll_device_page(&empty_key)) {
        lv_obj_t *progress = lv_label_create(file_list);
        lv_obj_set_style_text_font(progress, &deneb_font_12, 0);
        lv_obj_set_style_text_color(progress, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
        lv_label_set_text_fmt(progress, "%s %u ...", locale_get("print.page"), 1 + offset / MAX_FILES);
        return;
    }
#endif
    draw_file_list(empty_key);
}

static void populate_file_list(void)
{
    load_file_page(0, true);
}

static void change_file_page(lv_event_t *event)
{
#ifdef DENEB_RAM_PREVIEW
    if (scanning)
        return;
#endif
    if ((intptr_t)lv_event_get_user_data(event) > 0) {
        if (more_files && file_offset <= UINT_MAX - MAX_FILES)
            load_file_page(file_offset + MAX_FILES, false);
    } else if (file_offset >= MAX_FILES) {
        load_file_page(file_offset - MAX_FILES, false);
    }
}

static void draw_file_pages(void)
{
    lv_obj_t *row = ui_create_transparent_box(file_list, 294, 30);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *prev = ui_create_btn(row, 76, 30, LV_SYMBOL_LEFT, &deneb_font_14,
                                   UI_BTN_DEFAULT, change_file_page, NULL, NULL);
    lv_obj_t *number = lv_label_create(row);
    lv_obj_set_style_text_font(number, &deneb_font_12, 0);
    lv_obj_set_style_text_color(number, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_label_set_text_fmt(number, "%s %u", locale_get("print.page"), 1 + file_offset / MAX_FILES);
    lv_obj_t *next = ui_create_btn(row, 76, 30, LV_SYMBOL_RIGHT, &deneb_font_14,
                                   UI_BTN_DEFAULT, change_file_page, (void *)(intptr_t)1, NULL);
    if (!file_offset)
        lv_obj_add_state(prev, LV_STATE_DISABLED);
    if (!more_files)
        lv_obj_add_state(next, LV_STATE_DISABLED);
}

static void parent_folder(lv_event_t *event)
{
    (void)event;
#ifdef DENEB_RAM_PREVIEW
    if (scanning)
        return;
#endif
    if (!*folder)
        return;
    folder[strlen(folder) - 1] = '\0';
    char *slash = strrchr(folder, '/');
    *(slash ? slash + 1 : folder) = '\0';
    load_file_page(0, false);
}

#ifdef PRINT_SAVED_JOBS
static void switch_source(lv_event_t *event)
{
    (void)event;
    saved_jobs = !saved_jobs;
    populate_file_list();
}
#endif

static void draw_file_list(const char *notice)
{
#ifdef PRINT_SAVED_JOBS
    if (!*folder) {
        ui_create_list_row(file_list, 294, 28, saved_jobs ? LV_SYMBOL_USB : LV_SYMBOL_SD_CARD,
                           UI_COLOR_CYAN, locale_get(saved_jobs ? "menu.print" : "print.saved"),
                           &deneb_font_12, true, false, switch_source, NULL);
        if (saved_jobs)
            lv_label_set_text(preview_label, locale_get("print.saved"));
    }
#endif
    if (*folder)
        ui_create_list_row(file_list, 294, 28, LV_SYMBOL_UP, UI_COLOR_CYAN,
                           folder, &deneb_font_12, false, false, parent_folder, NULL);
    bool pages = file_offset || more_files;
    if (pages)
        draw_file_pages();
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
        bool directory = file_entries[i].directory;
        lv_obj_t *btn = ui_create_list_row(file_list, 294, 28,
                                           directory ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE,
                                           UI_COLOR_CYAN, file_entries[i].name,
                                           &deneb_font_12, directory, false,
                                           file_click_cb, (void *)(intptr_t)i);
        lv_obj_set_style_bg_color(btn, lv_color_hex(UI_COLOR_CARD_ALT), 0);
        file_buttons[i] = btn;
    }
    /* With at most two file rows the top pager stays in view. */
    if (pages && file_count > 2)
        draw_file_pages();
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

static void print_layout(void)
{
    print_screen = ui_create_screen(6, 4, false);
    lv_obj_set_flex_flow(print_screen, LV_FLEX_FLOW_COLUMN);

    /* Top strip: selected file badge + time left + refresh */
    lv_obj_t *top_row = ui_create_transparent_box(print_screen, 308, 28);
    lv_obj_set_flex_flow(top_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top_row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *sel_card = ui_create_card(top_row, 176, 28, 4);
    lv_obj_set_style_pad_hor(sel_card, 3, 0);
    preview_label = lv_label_create(sel_card);
    lv_label_set_text(preview_label, locale_get("print.select_usb_file"));
    lv_obj_set_width(preview_label, lv_pct(100));
    lv_label_set_long_mode(preview_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_color(preview_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(preview_label, &deneb_font_12, 0);
    lv_obj_align(preview_label, LV_ALIGN_LEFT_MID, 0, 0);

#ifdef DENEB_RAM_PREVIEW
    lv_obj_set_width(sel_card, 266);
    lv_obj_set_style_pad_hor(sel_card, 8, 0);
#else
    time_left_label = lv_label_create(top_row);
    lv_obj_set_width(time_left_label, TIME_LEFT_WIDTH);
    lv_label_set_long_mode(time_left_label, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_color(time_left_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(time_left_label, &deneb_font_12, 0);
    lv_obj_set_style_text_align(time_left_label, LV_TEXT_ALIGN_RIGHT, 0);
    set_time_left(0);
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

    control_buttons[PRINT_PAUSE] = ui_create_btn(row2, 99, 28, locale_get("print.pause"),
        &deneb_font_12, UI_BTN_DEFAULT, control_cb, (void *)PRINT_PAUSE, NULL);
    control_buttons[PRINT_RESUME] = ui_create_btn(row2, 99, 28, locale_get("print.resume"),
        &deneb_font_12, UI_BTN_DEFAULT, control_cb, (void *)PRINT_RESUME, NULL);
    control_buttons[PRINT_STOP] = ui_create_btn(row2, 100, 28, locale_get("print.stop"),
        &deneb_font_12, UI_BTN_DANGER, control_cb, (void *)PRINT_STOP, NULL);
#endif

    /* Status feedback strip */
    status_msg = lv_label_create(print_screen);
    lv_label_set_text(status_msg, "");
    lv_obj_set_width(status_msg, 308);
    lv_label_set_long_mode(status_msg, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_color(status_msg, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_color(status_msg, lv_color_hex(UI_COLOR_WARN), LV_STATE_USER_1);
    lv_obj_set_style_text_font(status_msg, &deneb_font_12, 0);
}

static lv_obj_t *print_create(void)
{
#ifdef PRINT_USB_MOUNT
    atomic_store(&print_closed, false);
#endif
    print_layout();
#ifdef DENEB_RAM_PREVIEW
    /* The screen manager refreshes immediately after creation. Let that
     * refresh perform the first lookup instead of polling twice in a row. */
    file_offset = 0;
    more_files = false;
    retry_listing = true;
    draw_file_list("update.scanning");
#else
    populate_file_list();
#endif
    return print_screen;
}

static void print_destroy(void)
{
#ifdef PRINT_USB_MOUNT
    /* A started print already holds its file. Detaching never stops it. */
    atomic_store(&print_closed, true);
    usb_media_unpublish();
#endif
#ifdef DENEB_RAM_PREVIEW
    listed_drive = chosen_drive = 0;
    retry_listing = false;
    retry_review = false;
    lookup_failed = false;
    if (scanning)
        cancel_scan();
    usb_media_lookup_end();
#endif
    print_screen = NULL;
#ifdef PRINT_SAVED_JOBS
    saved_jobs = false;
    imported = false;
#endif
    folder[0] = '\0';
    file_list = NULL;
    status_msg = NULL;
#ifndef DENEB_RAM_PREVIEW
    start_hint = NULL;
#endif
    preview_label = NULL;
#ifndef DENEB_RAM_PREVIEW
    stop_following();
    time_left_label = NULL;
    control_message[0] = '\0';
#endif
    selected_path[0] = '\0';
    selected_name[0] = '\0';
    selected_idx = -1;
    file_count = 0;
#ifndef DENEB_RAM_PREVIEW
    discard_device_page();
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

#if defined(BACKEND_COMM_STUB) && defined(PRINT_SAVED_JOBS)
/* Draw the installed browser without starting a card or USB scan. */
static lv_obj_t *browser_example(print_file_entry_t *entry)
{
    print_layout();
    file_entries = entry;
    file_count = 1;
    draw_file_list(NULL);
    update_print_runtime();
    return print_screen;
}

static lv_obj_t *usb_example(void)
{
    static print_file_entry_t directory = {
        .name = "Lenses", .path = USB_PRINT_PREFIX "Lenses", .directory = true
    };
    return browser_example(&directory);
}

static lv_obj_t *folder_example(void)
{
    static print_file_entry_t file = {
        .name = "Macro Lens Cap.ufp", .path = USB_PRINT_PREFIX "Lenses/Macro Lens Cap.ufp"
    };
    strcpy(folder, "Lenses/");
    browser_example(&file);
    lv_obj_send_event(file_buttons[0], LV_EVENT_CLICKED, NULL);
    return print_screen;
}

static lv_obj_t *saved_example(void)
{
    static print_file_entry_t file = {
        .name = "Macro Lens Cap.gcode", .path = DENEB_SAVED_JOB_PREFIX "Macro Lens Cap.gcode"
    };
    saved_jobs = true;
    return browser_example(&file);
}

const screen_ops_t screen_print_usb_example = {
    .name = "menu.print", .create = usb_example, .destroy = print_destroy, .show_back = true
};
const screen_ops_t screen_print_folder_example = {
    .name = "menu.print", .create = folder_example, .destroy = print_destroy, .show_back = true
};
const screen_ops_t screen_saved_jobs_example = {
    .name = "menu.print", .create = saved_example, .destroy = print_destroy, .show_back = true
};
#endif
