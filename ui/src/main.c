/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Deneb Touchscreen UI - main entry point. LVGL v9.
 */

#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#if !defined(_WIN32)
#include <poll.h>
#include <syslog.h>
#include <sys/stat.h>
#endif

#include "lvgl.h"
#include "idle_display.h"
#include "drivers/fb_driver.h"
#include "drivers/touch_driver.h"
#ifdef DENEB_TOUCH_SOUND
#include "drivers/touch_sound.h"
#endif
#include "screen_mgr.h"
#include "ui_watch.h"
#include "locale.h"
#include "system_language.h"
#if defined(DENEB_IMAGE_STORAGE) && !defined(DENEB_STATUS_ONLY)
#include <pthread.h>
#include <stdatomic.h>
#include "sd_card.h"
#endif
#include "backend_comm.h"
#include "print_controls.h"
#include "screens/screen_notice.h"
#ifdef DENEB_USB_MEDIA
#include "usb_media.h"
#ifndef DENEB_RAM_PREVIEW
#include "usb_import.h"
#endif
#endif
#if defined(DENEB_IMAGE_BOOT) && (!defined(DENEB_STATUS_ONLY) || defined(DENEB_RAM_PREVIEW))
#include "screens/screen_setup.h"
#endif
#if defined(DENEB_USB_MEDIA) && !defined(DENEB_RAM_PREVIEW)
#include "screens/screen_image_install.h"
#endif

extern const screen_ops_t screen_home;
extern const screen_ops_t screen_status;
extern const screen_ops_t screen_print;
extern const screen_ops_t screen_material;
extern const screen_ops_t screen_maintenance;
extern const screen_ops_t screen_jog;
extern const screen_ops_t screen_temp;
extern const screen_ops_t screen_settings;
extern const screen_ops_t screen_update;
extern const screen_ops_t screen_level;
extern const screen_ops_t screen_diagnostics;
extern const screen_ops_t screen_language;
extern const screen_ops_t screen_nozzle_size;
extern const screen_ops_t screen_network;
extern const screen_ops_t screen_digital_factory;
extern const screen_ops_t screen_frame_lighting;
extern const screen_ops_t screen_factory_reset;
extern const screen_ops_t screen_about;
extern const screen_ops_t screen_error_example;
extern const screen_ops_t screen_print_conflict;
extern const screen_ops_t screen_notice;
void frame_lighting_schedule_saved_apply(void);
void error_screen_show(const char *er_code, const char *description,
                       const char *action);
int print_conflict_has_pending(void);
bool print_conflict_close_if_answered(void);
#ifdef BACKEND_COMM_STUB
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
#include "digital_factory_transfer.h"
void screen_mgr_transfer_example(deneb_df_transfer_t example);
void status_show_lan_badge_example(void);
void diagnostics_show_lan_button(void);
#endif
extern const screen_ops_t screen_stop;

/* Declare examples and capture pages in one order across build modes.
 * Multiple job and transfer states use the real status page. */
#define CATALOG(PAGE, EXAMPLE, JOB, IMAGE, BASIC) \
    PAGE("status", status) \
    JOB(PAGE("printing", status)) \
    JOB(PAGE("paused", status)) \
    JOB(PAGE("stop-print", stop)) \
    JOB(EXAMPLE("job-warning", job_warning)) \
    JOB(EXAMPLE("file-refused", refusal)) \
    JOB(EXAMPLE("file-refused-waiting", refusal_waiting)) \
    JOB(EXAMPLE("file-refused-unconfirmed", refusal_unconfirmed)) \
    JOB(EXAMPLE("file-refused-failed", refusal_failed)) \
    IMAGE(EXAMPLE("print-from-usb", print_usb)) \
    IMAGE(PAGE("cloud-receiving-status", status)) \
    IMAGE(PAGE("cloud-transfer-failed", status)) \
    IMAGE(PAGE("cloud-transfer-unconfirmed", status)) \
    IMAGE(EXAMPLE("saved-jobs", saved_jobs)) \
    IMAGE(EXAMPLE("saved-job-review", saved_review)) \
    IMAGE(EXAMPLE("saved-job-delete", saved_delete)) \
    IMAGE(EXAMPLE("saved-job-unconfirmed", saved_delete_unknown)) \
    IMAGE(EXAMPLE("print-folder", print_folder)) \
    IMAGE(EXAMPLE("print-import", print_import)) \
    IMAGE(EXAMPLE("jog-plate", jog_blocked)) \
    IMAGE(EXAMPLE("temperature-pending", temp_pending)) \
    IMAGE(EXAMPLE("temperature-unconfirmed", temp_unconfirmed)) \
    IMAGE(PAGE("level-plate", level)) \
    IMAGE(EXAMPLE("level-wheel", level_wheel)) \
    IMAGE(EXAMPLE("plate-removal", plate)) \
    IMAGE(EXAMPLE("plate-cooling", plate_cooling)) \
    IMAGE(EXAMPLE("setup-welcome", setup_welcome)) \
    IMAGE(EXAMPLE("setup-ready", setup_ready)) \
    IMAGE(EXAMPLE("setup-card", setup_card)) \
    IMAGE(EXAMPLE("replace-card", replace_card)) \
    IMAGE(EXAMPLE("setup-network", setup_network)) \
    IMAGE(EXAMPLE("setup-unsaved", setup_unsaved)) \
    IMAGE(EXAMPLE("format-card", format_card)) \
    IMAGE(EXAMPLE("printer-id", printer_id)) \
    IMAGE(EXAMPLE("wifi-keyboard", wifi_keyboard)) \
    IMAGE(EXAMPLE("wifi-save", wifi_save)) \
    IMAGE(EXAMPLE("wifi-forget", wifi_forget)) \
    IMAGE(EXAMPLE("wifi-time-sync", wifi_time_sync)) \
    IMAGE(EXAMPLE("ethernet-time-sync", eth_time_sync)) \
    IMAGE(EXAMPLE("digital-factory-pin", df_pin)) \
    IMAGE(EXAMPLE("digital-factory-timeout", df_timeout)) \
    IMAGE(EXAMPLE("digital-factory-retry", df_retry)) \
    IMAGE(EXAMPLE("digital-factory-disconnect", df_disconnect)) \
    IMAGE(EXAMPLE("digital-factory-no-link", df_exited)) \
    IMAGE(EXAMPLE("material-confirm", material_confirm)) \
    IMAGE(EXAMPLE("nozzle-confirm", nozzle_confirm)) \
    IMAGE(EXAMPLE("move-material", material_move)) \
    IMAGE(EXAMPLE("change-material", material_change)) \
    IMAGE(EXAMPLE("load-steps", material_steps)) \
    IMAGE(EXAMPLE("touch-sounds", touch_sound)) \
    IMAGE(EXAMPLE("startup-melody-off", melody_off)) \
    IMAGE(EXAMPLE("startup-melody-on", melody_on)) \
    IMAGE(EXAMPLE("settings-sound", settings_sound)) \
    BASIC(PAGE("print-from-usb", print)) \
    EXAMPLE("print-review", print_review) \
    EXAMPLE("print-conflict", print_conflict) \
    EXAMPLE("print-interrupted", notice_interrupted) \
    EXAMPLE("heaters-off", notice_heat_off) \
    EXAMPLE("firmware-updated", notice_update) \
    PAGE("material", material) \
    EXAMPLE("set-material", material_brand) \
    EXAMPLE("set-material-color", material_color) \
    PAGE("maintenance", maintenance) \
    PAGE("temperature", temp) \
    PAGE("update-firmware", update) \
    PAGE("manual-control", jog) \
    PAGE("level-build-plate", level) \
    PAGE("diagnostics", diagnostics) \
    IMAGE(EXAMPLE("lan-history", lan)) \
    IMAGE(EXAMPLE("gcode-warnings-warn", warn)) \
    IMAGE(EXAMPLE("gcode-warnings-reject", reject)) \
    IMAGE(EXAMPLE("update-scan", scan)) \
    IMAGE(EXAMPLE("access-storage", admin)) \
    IMAGE(EXAMPLE("web-pairing-code", web_pair)) \
    PAGE("settings", settings) \
    PAGE("language", language) \
    IMAGE(EXAMPLE("nozzle-size", nozzle_size)) \
    BASIC(PAGE("nozzle-size", nozzle_size)) \
    PAGE("network", network) \
    EXAMPLE("digital-factory", digital_factory) \
    EXAMPLE("frame-lighting", frame) \
    PAGE("factory-reset", factory_reset) \
    EXAMPLE("about", about) \
    PAGE("error", error_example)

#define INCLUDE_PAGE(entry) entry
#define OMIT_PAGE(entry)
#define DECLARE_EXAMPLE(slug, id) extern const screen_ops_t screen_##id##_example;
#define EXISTING_PAGE(slug, id)
CATALOG(EXISTING_PAGE, DECLARE_EXAMPLE, INCLUDE_PAGE, INCLUDE_PAGE, INCLUDE_PAGE)
#undef EXISTING_PAGE
#undef DECLARE_EXAMPLE
void screen_network_set_catalog_placeholder_mode(int enabled);
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
extern const screen_ops_t screen_home_example;
#endif
#endif

static volatile sig_atomic_t running = 1;
#ifdef DENEB_TOUCH_SOUND
static bool startup_sound;
#endif

static const char *program_basename(const char *path)
{
    const char *base = strrchr(path, '/');
    return base ? base + 1 : path;
}

static void signal_handler(int sig)
{
    (void)sig;
    running = 0;
}

static uint32_t poll_status(void)
{
    static ui_watch_t warning;
    uint32_t start = monotonic_ms();
    backend_poll();
    uint32_t now = monotonic_ms();
    ui_watch_elapsed(&warning, "status", start, now);
    return now;
}

#ifndef _WIN32
static void watch_memory(uint32_t now)
{
    static ui_watch_t sample;
    static unsigned long reference;
    if (!ui_watch_due(&sample, now))
        return;

    FILE *file = fopen("/proc/self/statm", "re");
    if (!file)
        return;
    unsigned long total, resident;
    int fields = fscanf(file, "%lu %lu", &total, &resident);
    fclose(file);
    long page_kib = sysconf(_SC_PAGESIZE) / 1024;
    if (fields != 2 || !resident || resident > total || page_kib <= 0 ||
        resident > UINT32_MAX / page_kib)
        return;

    /* Accumulate small increases. Returning to a previously reported
     * working set after closing a page is not further growth. */
    unsigned long kib = resident * page_kib;
    if (!reference)
        reference = kib;
    if (kib > reference && kib - reference >= 1024) {
        ui_watch_warn("RSS grew %lu KiB to %lu KiB", kib - reference, kib);
        reference = kib;
    }
}
#endif

static uint32_t time_remaining_ms(uint32_t now, uint32_t start, uint32_t period)
{
    uint32_t elapsed = now - start;
    return elapsed < period ? period - elapsed : 0;
}

#if !defined(BACKEND_COMM_STUB) && !defined(DENEB_STATUS_ONLY)
/* Setup, factory reset and the updating state of screen_image_install.c
 * keep the screen. A fault, a print conflict or a notice waits until
 * they end. */
static bool prompt_allowed(const char *current)
{
#ifdef DENEB_IMAGE_BOOT
    return !deneb_setup_active() &&
           strcmp(current, screen_factory_reset.name) != 0 &&
           strcmp(current, "install.updating") != 0;
#else
    (void)current;
    return true;
#endif
}
#endif

#if defined(DENEB_IMAGE_STORAGE) && !defined(DENEB_STATUS_ONLY)
/* Without the card no job from Cura or the Web UI is accepted. Startup is
 * the printer's busiest time, so the first attempt can find the card in use
 * or too slow to answer. Repeat it once a second until there is an answer.
 * A worker that is still busy owns the remaining attempts. */
static unsigned card_retries;
static atomic_bool card_busy;

static bool mount_card(void)
{
    deneb_sd_state_t state = deneb_sd_prepare();
    if (state != DENEB_SD_UNKNOWN)
        card_retries = 0;
    return state == DENEB_SD_READY;
}

static void *retry_card(void *unused)
{
    (void)unused;
    (void)mount_card();
    atomic_store(&card_busy, false);
    return NULL;
}

/* Mounting can wait for a slow card or replay its journal. By now the
 * panel is in use, so keep that off its thread. */
static void start_card_retry(void)
{
    pthread_t worker;
    card_retries--;
    atomic_store(&card_busy, true);
    if (pthread_create(&worker, NULL, retry_card, NULL))
        atomic_store(&card_busy, false);
    else
        pthread_detach(worker);
}
#endif

static void run_main_loop(void)
{
    enum { STATUS_POLL_MS = 50, CONFLICT_POLL_MS = 1000 };
    uint32_t now = monotonic_ms();
#ifdef DENEB_TOUCH_SOUND
    uint32_t started = now;
#endif
    uint32_t last_status_poll = now - STATUS_POLL_MS;
#if !defined(BACKEND_COMM_STUB) && !defined(DENEB_STATUS_ONLY)
    uint32_t last_conflict_poll = now - CONFLICT_POLL_MS;
#endif
#if !defined(_WIN32)
    int touch_fd = touch_driver_get_fd();
    int zmq_fd = backend_get_status_fd();
    bool initial_zmq_poll = zmq_fd >= 0;
#endif

    ui_watchdog_start();
    while (running) {
        uint32_t lvgl_wait = lv_timer_handler();
        now = monotonic_ms();
        ui_watchdog_expect(now);
        uint32_t lvgl_checked_at = now;

#if !defined(_WIN32)
        watch_memory(now);
        if (zmq_fd >= 0) {
            if (initial_zmq_poll || backend_status_readable() ||
                backend_status_expiry_wait_ms(now) == 0) {
                initial_zmq_poll = false;
                now = poll_status();
            }
        } else
#endif
        if (now - last_status_poll >= STATUS_POLL_MS) {
            last_status_poll = now;
            now = poll_status();
        }

#if !defined(BACKEND_COMM_STUB) && !defined(DENEB_STATUS_ONLY)
        bool check_prompts = now - last_conflict_poll >= CONFLICT_POLL_MS;
#ifdef DENEB_TOUCH_SOUND
        /* The first report can arrive between prompt checks. Consume the
         * startup sound now so opening a prompt skips it permanently. A print
         * service that has just started is not ready yet, so wait for it. */
        bool first_report = startup_sound && backend_get_state()->connected &&
                            strcmp(backend_get_state()->current_req, DENEB_PRINT_REQ_STARTING);
        if (first_report) {
            startup_sound = false;
            check_prompts = true;
        }
#endif
        if (check_prompts) {
            last_conflict_poll = now;
#ifdef DENEB_IMAGE_STORAGE
            if (!atomic_load(&card_busy) && card_retries)
                start_card_retry();
#endif
            const char *current = screen_mgr_current_name();
            /* Close a question that is over before a fault page can cover it,
             * then look again. */
            if ((!strcmp(current, "stop.title") && stop_screen_close_if_over()) ||
                (!strcmp(current, "print_conflict.title") && print_conflict_close_if_answered())) {
                last_conflict_poll = now - CONFLICT_POLL_MS;
                continue;
            }
            if (prompt_allowed(current) && fault_screen_poll(current))
                continue;
            if (prompt_allowed(current) && plate_screen_poll(current))
                continue;
            if (strcmp(current, "plate.title") && strcmp(current, "print_conflict.title") != 0 &&
                prompt_allowed(current) &&
                print_conflict_has_pending()) {
                screen_mgr_push(&screen_print_conflict);
                /* The new screen can schedule timers earlier than lvgl_wait. */
                continue;
            }
            if (!strcmp(current, "notice.title") && notice_screen_close_if_cleared())
                continue;
            /* Inform only. A notice never resumes, moves or heats. */
            if (strcmp(current, "plate.title") && strcmp(current, "notice.title") != 0 &&
                strcmp(current, "print_conflict.title") != 0 && prompt_allowed(current) &&
                notice_screen_pending()) {
                screen_mgr_push(&screen_notice);
                continue;
            }
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
            screen_mgr_update_transfer(prompt_allowed(current) && backend_print_start_allowed() &&
                !backend_get_state()->plate_id && !backend_has_active_print_context() &&
                !backend_has_stoppable_print_context() && !backend_has_abort_print_context());
#endif
            now = monotonic_ms();
        }
#ifdef DENEB_TOUCH_SOUND
        if (startup_sound || first_report) {
            if (!running || touch_fd < 0 || now - started >= 5000 ||
                strcmp(screen_mgr_current_name(), screen_status.name))
                startup_sound = false;
            else if (first_report && backend_print_start_allowed())
                touch_sound_submit(SOUND_STARTUP);
        }
#endif
#endif
        uint32_t wait_ms;
#if !defined(_WIN32)
        if (zmq_fd >= 0) {
            if (backend_status_readable())
                continue;
            wait_ms = backend_status_expiry_wait_ms(now);
        } else
#endif
        wait_ms = time_remaining_ms(now, last_status_poll, STATUS_POLL_MS);
#if !defined(BACKEND_COMM_STUB) && !defined(DENEB_STATUS_ONLY)
        wait_ms = LV_MIN(wait_ms, time_remaining_ms(now, last_conflict_poll, CONFLICT_POLL_MS));
#endif
        if (lvgl_wait != LV_NO_TIMER_READY)
            wait_ms = LV_MIN(wait_ms, time_remaining_ms(now, lvgl_checked_at, lvgl_wait));
        if (running && wait_ms > 0) {
#if !defined(_WIN32)
            struct pollfd fds[2];
            nfds_t nfds = 0;
            int touch_idx = -1;
            int zmq_idx = -1;
            if (touch_fd >= 0) {
                touch_idx = (int)nfds;
                fds[nfds++] = (struct pollfd){ .fd = touch_fd, .events = POLLIN };
            }
            if (zmq_fd >= 0) {
                zmq_idx = (int)nfds;
                fds[nfds++] = (struct pollfd){ .fd = zmq_fd, .events = POLLIN };
            }
            if (nfds > 0) {
                int timeout_ms = wait_ms > (uint32_t)INT32_MAX ? INT32_MAX : (int)wait_ms;
                ui_watchdog_expect(monotonic_ms() + (uint32_t)timeout_ms);
                int ready = poll(fds, nfds, timeout_ms);
                if (ready != 0)
                    ui_watchdog_expect(monotonic_ms());
                if (ready > 0) {
                    if (touch_idx >= 0) {
                        if (fds[touch_idx].revents & (POLLERR | POLLHUP | POLLNVAL))
                            touch_fd = -1;
                        else if (fds[touch_idx].revents & POLLIN)
                            touch_driver_service_events();
                    }
                    if (zmq_idx >= 0) {
                        if (fds[zmq_idx].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                            zmq_fd = -1;
                            last_status_poll = monotonic_ms();
                        } else if (fds[zmq_idx].revents & POLLIN) {
                            poll_status();
                        }
                    }
                }
                continue;
            }
#endif
            usleep(wait_ms * 1000u);
        }
    }
    ui_watchdog_stop();
#if defined(DENEB_IMAGE_STORAGE) && !defined(BACKEND_COMM_STUB) && !defined(DENEB_STATUS_ONLY)
    /* A card needs two mounts, and what is attached outlives this process.
     * Exit after the worker has attached both or undone the first. */
    while (atomic_load(&card_busy))
        usleep(10000);
#endif
}

#ifdef BACKEND_COMM_STUB
typedef struct screenshot_screen {
    const char *slug;
    const screen_ops_t *ops;
} screenshot_screen_t;

/* The panel is small, so each page uses its full height: at most the 8 px
 * margin stays empty at the bottom, and the 2 px below round corners or text. */
#define CATALOG_EMPTY_ROWS 10

static int save_current_screenshot(const char *dir, const char *slug)
{
    char path[512];
    int length = snprintf(path, sizeof(path), "%s/%s.ppm", dir, slug);
    if (length < 0 || (size_t)length >= sizeof(path))
        return -1;
    lv_obj_invalidate(lv_screen_active());
    for (int i = 0; i < 8; i++) {
        lv_tick_inc(5);
        lv_timer_handler();
    }
    lv_refr_now(NULL);
    if (fb_driver_save_ppm(path) < 0)
        return -1;
    int empty = fb_driver_empty_rows();
    if (empty <= CATALOG_EMPTY_ROWS)
        return 0;
    fprintf(stderr, "deneb-ui: %s leaves %d rows empty at the bottom\n", slug, empty);
    return -1;
}

static void open_catalog_page(const screenshot_screen_t *screen)
{
    bool printing = !strcmp(screen->slug, "printing") || !strcmp(screen->slug, "stop-print");
    bool paused = !strcmp(screen->slug, "paused");
    if (printing || paused) {
        printer_state_t job = {
            .connected = true, .filename = "Bracket.gcode", .source = "USB", .job_material = "PLA",
            .is_printing = printing, .is_paused = paused,
            .has_native_active = true, .native_active = true,
            .has_native_stop_allowed = true, .native_stop_allowed = true,
            .nozzle_temp_cur = paused ? 74 : 210, .nozzle_temp_set = paused ? 0 : 210,
            .bed_temp_cur = 60, .bed_temp_set = 60,
            .time_total = 6000, .time_left = 3420, .progress = 43,
        };
        strcpy(job.current_req, paused ? DENEB_PRINT_REQ_PAUSED : DENEB_PRINT_REQ_PRINTING);
        backend_example_state(&job);
#ifndef DENEB_STATUS_ONLY
        /* Status shows the job before its Stop can be tapped. */
        (void)print_controls_read(backend_get_state());
#endif
    }
    if (!strcmp(screen->slug, "jog-plate") || !strcmp(screen->slug, "level-plate"))
        backend_example_state(&(printer_state_t){.connected = true, .plate_id = 1});
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
    deneb_df_transfer_t transfer = DENEB_DF_TRANSFER_NONE;
    if (!strcmp(screen->slug, "cloud-receiving-status")) transfer = DENEB_DF_TRANSFER_RECEIVING;
    if (!strcmp(screen->slug, "cloud-transfer-failed")) transfer = DENEB_DF_TRANSFER_FAILED;
    if (!strcmp(screen->slug, "cloud-transfer-unconfirmed")) transfer = DENEB_DF_TRANSFER_UNCONFIRMED;
    if (transfer != DENEB_DF_TRANSFER_NONE)
        backend_example_state(&(printer_state_t){.connected = true, .nozzle_temp_cur = 21, .bed_temp_cur = 20});
    bool pending = screen->ops == &screen_temp_pending_example;
    if (pending || screen->ops == &screen_temp_unconfirmed_example)
        backend_example_state(&(printer_state_t){.connected = true,
            .nozzle_temp_cur = 175, .nozzle_temp_set = 180, .bed_temp_cur = 42, .bed_temp_set = 45,
            .manual_id = pending ? 1 : 0, .manual_state = pending ? DENEB_MANUAL_RUNNING : DENEB_MANUAL_NONE});
#endif
    screen_mgr_push(screen->ops);
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
    if (transfer != DENEB_DF_TRANSFER_NONE)
        screen_mgr_transfer_example(transfer);
    if (!strcmp(screen->slug, "status"))
        status_show_lan_badge_example();
    if (screen->ops == &screen_diagnostics)
        diagnostics_show_lan_button();
#endif
    if (screen->ops == &screen_error_example)
        error_screen_show("ER203  thermal_fault", "Error:BED_MAXTEMP_ERROR", "error.bed");
}

static int run_screenshot_catalog(const char *dir, const char *only_slug)
{
#if !defined(_WIN32)
    if (mkdir(dir, 0755) < 0 && errno != EEXIST) {
        perror("deneb-ui: mkdir screenshot dir");
        return 1;
    }
#endif

    screen_network_set_catalog_placeholder_mode(1);

    const screenshot_screen_t screens[] = {
        {"home", NULL}, /* Capture the current root without navigating. */
#define PAGE(slug, id) {slug, &screen_##id},
#define EXAMPLE(slug, id) PAGE(slug, id##_example)
#ifdef DENEB_STATUS_ONLY
        CATALOG(PAGE, EXAMPLE, OMIT_PAGE, OMIT_PAGE, INCLUDE_PAGE)
#elif defined(DENEB_IMAGE_ADMIN)
        CATALOG(PAGE, EXAMPLE, INCLUDE_PAGE, INCLUDE_PAGE, OMIT_PAGE)
#else
        CATALOG(PAGE, EXAMPLE, INCLUDE_PAGE, OMIT_PAGE, INCLUDE_PAGE)
#endif
#undef EXAMPLE
#undef PAGE
#undef INCLUDE_PAGE
#undef OMIT_PAGE
#undef CATALOG
    };

    if (only_slug && strcmp(only_slug, "all") == 0)
        only_slug = NULL;

    int rc = -1; /* No matching page yet. */
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        const screenshot_screen_t *screen = &screens[i];
        if (only_slug && strcmp(only_slug, screen->slug))
            continue;
        if (screen->ops)
            open_catalog_page(screen);
        rc = save_current_screenshot(dir, screen->slug) < 0;
        if (rc)
            fprintf(stderr, "deneb-ui: failed to save %s screenshot\n", screen->slug);
        if (screen->ops) {
            screen_mgr_pop();
            backend_example_state(NULL);
        }
        if (rc || only_slug)
            break;
    }
    screen_network_set_catalog_placeholder_mode(0);
    if (rc < 0) {
        fprintf(stderr, "deneb-ui: unknown screenshot screen: %s\n",
                only_slug);
        return 1;
    }
    return rc;
}
#endif

int main(int argc, char *argv[])
{
    /* A malformed child request must never reach UI startup and detach
     * a print mount held by another instance. */
    if (argc > 1 && !strncmp(argv[1], "--web-usb-", 10)) {
#if defined(DENEB_USB_MEDIA) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
        if (argc == 3 && !strcmp(argv[1], "--web-usb-updates") && !strcmp(argv[2], "updates"))
            return usb_web_updates_child(false);
        if (argc == 3 && !strcmp(argv[1], "--web-usb-versions") && !strcmp(argv[2], "versions"))
            return usb_web_updates_child(true);
        return usb_jobs_child(argc, argv);
#else
        return 4;
#endif
    }
#ifdef DENEB_USB_MEDIA
    if (argc == 2 && !strcmp(argv[1], "--usb-identity"))
        return usb_identity_child();
    if (argc == 3 && !strcmp(argv[1], "--scan-usb-updates"))
        return usb_update_child(argv[2]);
#ifdef DENEB_RAM_PREVIEW
    if ((argc == 5 || argc == 6) && !strcmp(argv[1], "--scan-usb"))
        return usb_scan_child(argv[2], argv[3], argv[4], argv[5]);
#else
    if (argc == 3 && !strcmp(argv[1], "--usb-export"))
        return usb_export_child(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "--usb-publish"))
        return usb_publish_child();
    if (argc == 3 && !strcmp(argv[1], "--usb-read"))
        return usb_text_child(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "--usb-materials"))
        return usb_materials_child();
    if (argc == 5 && !strcmp(argv[1], "--copy-usb-install"))
        return usb_install_copy_child(argv[2], argv[3], argv[4]);
    /* Clear a print mount left by an earlier instance. */
    usb_media_unpublish();
#endif
#endif
    const char *lang = NULL;
    const char *screenshot_dir = NULL;
#ifdef BACKEND_COMM_STUB
    const char *screenshot_screen = NULL;
#endif

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            lang = argv[++i];
#ifdef BACKEND_COMM_STUB
        } else if (strcmp(argv[i], "--screenshot-dir") == 0 && i + 1 < argc) {
            screenshot_dir = argv[++i];
        } else if (strcmp(argv[i], "--screenshot-screen") == 0 && i + 1 < argc) {
            screenshot_screen = argv[++i];
#endif
        } else if (strcmp(argv[i], "--smoke-test") == 0) {
            fprintf(stderr, "deneb-ui: smoke test ok\n");
            return 0;
        }
    }

#ifdef DENEB_IMAGE_BOOT
    char saved_language[16];
    if (!lang && !screenshot_dir) {
        deneb_system_language_read(saved_language, sizeof(saved_language));
        lang = saved_language;
    }
#endif
    if (!lang)
        lang = DENEB_SYSTEM_LANGUAGE_DEFAULT;

#if !defined(_WIN32)
    openlog("deneb-ui", LOG_PID, LOG_DAEMON);
#endif

    fprintf(stderr, "deneb-ui: starting (lang=%s)\n", lang);
#if !defined(_WIN32)
    syslog(LOG_INFO, "starting lang=%s version=%s", lang, DENEB_VERSION);
#endif

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

#ifdef DENEB_TOUCH_SOUND
    startup_sound = touch_sound_claim_startup();
#endif
    lv_init();
    if (!screenshot_dir)
        lv_tick_set_cb(monotonic_ms);
    deneb_fonts_init();
    locale_init(lang);

    if (fb_driver_init() < 0) {
        fprintf(stderr, "deneb-ui: framebuffer init failed\n");
#if !defined(_WIN32)
        syslog(LOG_ERR, "framebuffer init failed");
        closelog();
#endif
        return 1;
    }

    if (touch_driver_init() < 0) {
        fprintf(stderr, "deneb-ui: touchscreen init failed (continuing)\n");
#if !defined(_WIN32)
        syslog(LOG_WARNING, "touchscreen init failed; continuing");
#endif
    }

    if (backend_init() < 0) {
#ifdef DENEB_TOUCH_SOUND
        startup_sound = false;
#endif
        fprintf(stderr, "deneb-ui: backend init failed (continuing without IPC)\n");
#if !defined(_WIN32)
        syslog(LOG_WARNING, "backend init failed; continuing without IPC");
#endif
    }

#if defined(DENEB_IMAGE_STORAGE) && !defined(DENEB_STATUS_ONLY)
    card_retries = screenshot_dir ? 0 : 30;
#endif
#if defined(DENEB_TOUCH_SOUND) && defined(DENEB_IMAGE_STORAGE)
    if (!mount_card())
        startup_sound = false;
#elif defined(DENEB_IMAGE_STORAGE) && !defined(DENEB_STATUS_ONLY)
    if (!screenshot_dir)
        (void)mount_card();
#endif
#if defined(DENEB_IMAGE_BOOT) && !defined(DENEB_STATUS_ONLY)
    /* Before setup decides: a first start records its version silently. */
    if (!screenshot_dir)
        notice_screen_check_update();
#endif
    screen_mgr_init();
#if defined(DENEB_IMAGE_BOOT) && (!defined(DENEB_STATUS_ONLY) || defined(DENEB_RAM_PREVIEW))
    if (screenshot_dir || !deneb_setup_begin())
#endif
    {
#if !defined(DENEB_STATUS_ONLY) || defined(DENEB_RAM_PREVIEW)
        const screen_ops_t *home = &screen_home;
#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
        if (screenshot_dir)
            home = &screen_home_example;
#endif
        screen_mgr_push(home);
#endif
        if (!screenshot_dir)
            screen_mgr_push(&screen_status);
    }
#ifdef DENEB_IMAGE_BOOT
    fb_driver_present();
#endif

#if !defined(BACKEND_COMM_STUB) && !defined(DENEB_STATUS_ONLY)
    frame_lighting_schedule_saved_apply();
#endif

#ifdef BACKEND_COMM_STUB
    if (screenshot_dir) {
        int rc = run_screenshot_catalog(screenshot_dir, screenshot_screen);
        backend_deinit();
        locale_deinit();
        touch_driver_deinit();
        fb_driver_deinit();
        lv_deinit();
#if !defined(_WIN32)
        closelog();
#endif
        return rc;
    }
#endif

    fprintf(stderr, "deneb-ui: entering main loop\n");
#if !defined(_WIN32)
    syslog(LOG_INFO, "entered main loop");
#endif

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
    if (touch_driver_get_fd() >= 0)
        idle_display_start();
#endif
    run_main_loop();

    fprintf(stderr, "deneb-ui: shutting down\n");
#if !defined(_WIN32)
    syslog(LOG_INFO, "shutting down");
#endif
    backend_deinit();
    locale_deinit();
    touch_driver_deinit();
    fb_driver_deinit();
    lv_deinit();

#if !defined(_WIN32)
    closelog();
#endif
    return 0;
}
