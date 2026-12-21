/* SPDX-License-Identifier: MPL-2.0
 * Install a file found by the update scan. The chosen file is copied into
 * private RAM storage first, and every decision is made on that copy: the
 * signature, board and flash layout, then the version rule. The USB file is
 * never read again. UltiMaker firmware is named, warned about in red and
 * written only after the user confirms.
 *
 * No image build defines DENEB_IMAGE_INSTALL, so no image has an executor:
 * the screen checks the copy and shows that installation is disabled until
 * recovery is proven. The image policy check fails if a Deneb binary links
 * the executor.
 */
#include "screen_image_install.h"
#include "backend_comm.h"
#include "background_action.h"
#include "image_install.h"
#include "locale.h"
#include "screen_mgr.h"
#include "ui_theme.h"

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
#endif
#if defined(DENEB_IMAGE_INSTALL) && defined(DENEB_RAM_PREVIEW)
#error "a RAM preview never installs"
#endif
#ifndef DENEB_SETUP_LOCK
#define DENEB_SETUP_LOCK "/tmp/deneb-maintenance.lock"
#endif
/* Copying reads the whole file from USB. The printer time is not measured. */
#ifndef DENEB_INSTALL_COPY_TIMEOUT_MS
#define DENEB_INSTALL_COPY_TIMEOUT_MS 60000
#endif
/* Tests swap the USB file here, between the copy and the check. */
#ifndef INSTALL_AFTER_COPY
#define INSTALL_AFTER_COPY() ((void)0)
#endif

struct install_executor {
    enum image_install_write_result (*write)(int private_fd, const struct image_install_plan *plan);
};
#ifdef DENEB_IMAGE_INSTALL
static const struct install_executor image_executor = {image_install_write};
static const struct install_executor *executor = &image_executor;
#else
static const struct install_executor *executor;
#endif

/* The worker owns the copy while it runs. ABANDONED tells it to discard
 * the copy itself. DONE hands the copy and plan to the UI thread. */
enum { IDLE, RUNNING, ABANDONED, DONE };
static atomic_int worker_state;
static atomic_bool copy_cancel;
static struct install_choice chosen;
static int worker_fd = -1;
static struct image_install_plan worker_plan;
#ifdef DENEB_USB_MEDIA
static pid_t copy_pending;
#endif

static struct {
    struct install_choice choices[INSTALL_CHOICES];
    int count, fd, lock;
    struct image_install_plan plan;
    bool preparing;
    lv_obj_t *text, *notice, *cancel, *confirm, *confirm_label, *files[INSTALL_CHOICES];
} ui = {.fd = -1, .lock = -1};

static lv_obj_t *installing_status;

static bool install_allowed(void)
{
    return backend_manual_action_allowed() && !backend_has_active_print_context() &&
           !backend_is_stop_print_inflight();
}

/* Only copy results may pass through. Keep the returns separate because
 * GCC 14.2 on x86-64 at -O2 inverted the test when these cases shared a return. */
static enum image_install_verdict copy_reply(int verdict)
{
    switch (verdict) {
    case IMAGE_INSTALL_COPIED:
        return IMAGE_INSTALL_COPIED;
    case IMAGE_INSTALL_NO_SPACE:
        return IMAGE_INSTALL_NO_SPACE;
    case IMAGE_INSTALL_WRONG_BOARD:
        return IMAGE_INSTALL_WRONG_BOARD;
    default:
        return IMAGE_INSTALL_COPY_FAILED;
    }
}

#ifdef DENEB_USB_MEDIA
/* The copy runs in a short-lived child with its own detached read-only
 * mount, like the scan, so a stuck drive can be stopped. */
int usb_install_copy_child(const char *drive, const char *name, const char *identity)
{
    char root[64], expected_identity[48];
    unsigned long long expected = usb_media_root(drive, root, sizeof(root));
    if (!expected || !install_choice_name(name))
        return 1;
    int dir = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dir < 0 || usb_media_id(dir) != expected)
        return 1;
    int source = openat(dir, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    int target = open(DENEB_INSTALL_FILE, O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
    struct stat st, copy;
    if (source < 0 || target < 0 || fstat(source, &st) || !S_ISREG(st.st_mode) || !usb_media_on_mount(source) ||
        fstat(target, &copy))
        return 1;
    snprintf(expected_identity, sizeof(expected_identity), "%llu:%llu", (unsigned long long)copy.st_dev,
             (unsigned long long)copy.st_ino);
    if (strcmp(identity, expected_identity))
        return 1;
    int verdict = image_install_copy(source, target, NULL);
    return send(STDOUT_FILENO, &verdict, sizeof(verdict), MSG_NOSIGNAL | MSG_DONTWAIT) != sizeof(verdict);
}

static enum image_install_verdict copy_choice(const struct install_choice *choice, int fd)
{
    struct stat st;
    char drive[32], identity[48];
    if (fstat(fd, &st))
        return IMAGE_INSTALL_COPY_FAILED;
    snprintf(drive, sizeof(drive), "%llu", choice->drive);
    snprintf(identity, sizeof(identity), "%llu:%llu", (unsigned long long)st.st_dev,
             (unsigned long long)st.st_ino);
    char *const args[] = {"deneb-ui", "--copy-usb-install", drive, (char *)choice->name, identity, NULL};
    int reply = usb_child_scan_for(args, &copy_pending, &copy_cancel, DENEB_INSTALL_COPY_TIMEOUT_MS);
    if (reply < 0)
        return IMAGE_INSTALL_COPY_FAILED;
    int verdict;
    bool ok = recv(reply, &verdict, sizeof(verdict), MSG_DONTWAIT | MSG_TRUNC) == sizeof(verdict);
    close(reply);
    return ok ? copy_reply(verdict) : IMAGE_INSTALL_COPY_FAILED;
}
#else
static enum image_install_verdict copy_choice(const struct install_choice *choice, int fd)
{
    char path[256];
    if (!choice->root || snprintf(path, sizeof(path), "%s/%s", choice->root, choice->name) >= (int)sizeof(path))
        return IMAGE_INSTALL_COPY_FAILED;
    int source = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (source < 0)
        return IMAGE_INSTALL_COPY_FAILED;
    enum image_install_verdict verdict = copy_reply(image_install_copy(source, fd, &copy_cancel));
    close(source);
    return verdict;
}
#endif

static void *prepare(void *unused)
{
    (void)unused;
    struct image_install_plan plan = {.verdict = IMAGE_INSTALL_COPY_FAILED};
    int fd = image_install_private();
    if (fd >= 0)
        plan.verdict = copy_choice(&chosen, fd);
    INSTALL_AFTER_COPY();
    /* From here on only the private copy is read. */
    if (plan.verdict == IMAGE_INSTALL_COPIED) {
        struct install_file_usign usign = {DENEB_USIGN, DENEB_UPDATE_KEY, false};
        const struct install_file_verifier verifier = {install_file_usign_verify, &usign};
        /* The installed version is the one the image reports in
         * DENEB_VERSION_FILE. Only a release can be ordered: a test build,
         * or a missing or malformed file, offers no update. */
        char installed[INSTALL_FILE_VERSION_SIZE];
        install_file_read_version(DENEB_VERSION_FILE, installed);
        image_install_check(fd, &verifier, &usign.error, installed, install_file_controller_version, &plan);
    }
    if (!image_install_offered(plan.verdict)) {
        image_install_discard(fd);
        fd = -1;
    }
    worker_fd = fd;
    worker_plan = plan;
    int expected = RUNNING;
    if (!atomic_compare_exchange_strong(&worker_state, &expected, DONE)) {
        image_install_discard(fd);
        worker_fd = -1;
        atomic_store(&worker_state, IDLE);
    }
    return NULL;
}

static void set_text(const char *key, uint32_t color)
{
    lv_label_set_text(ui.text, locale_get(key));
    lv_obj_set_style_text_color(ui.text, lv_color_hex(color), 0);
}

/* Discard the copy. Nothing can be confirmed after a refusal. */
static void refuse(const char *key)
{
    image_install_discard(ui.fd);
    ui.fd = -1;
    lv_obj_add_state(ui.confirm, LV_STATE_DISABLED);
    set_text(key, UI_COLOR_WARN);
}

/* The kinds the scan already names keep the scan's words. */
static void refuse_verdict(enum image_install_verdict verdict)
{
    static const char *const keys[IMAGE_INSTALL_VERDICTS] = {
        [IMAGE_INSTALL_COPY_FAILED] = "install.copy_failed",
        [IMAGE_INSTALL_NO_SPACE] = "install.no_space",
        [IMAGE_INSTALL_BAD_SIGNATURE] = "update.bad_signature",
        [IMAGE_INSTALL_WRONG_BOARD] = "update.wrong_board",
        [IMAGE_INSTALL_NOT_NEWER] = "install.not_newer",
        [IMAGE_INSTALL_NO_VERSION] = "install.no_version",
        [IMAGE_INSTALL_CONTROLLER] = "install.controller",
        [IMAGE_INSTALL_STOCK_ARCHIVE] = "install.stock_archive",
        [IMAGE_INSTALL_RAW_OPENWRT] = "update.openwrt",
        [IMAGE_INSTALL_LEGACY] = "update.legacy",
        [IMAGE_INSTALL_UNKNOWN] = "install.unknown",
        [IMAGE_INSTALL_CHECK_ERROR] = "install.check_error",
    };
    const char *key = (unsigned)verdict < IMAGE_INSTALL_VERDICTS ? keys[verdict] : NULL;
    refuse(key ? key : "install.check_error");
    if (key && !strncmp(key, "update.", 7)) {
        char text[160];
        snprintf(text, sizeof(text), "%s%s", locale_get("update.refused"), locale_get(key));
        lv_label_set_text(ui.text, text);
    }
}

/* Show what the copy is and what installing it does. */
static void show_plan(void)
{
    if (ui.plan.verdict == IMAGE_INSTALL_UPDATE) {
        char text[256];
        locale_format_ss(text, sizeof(text), "install.update_fmt", ui.plan.os, ui.plan.controller);
        lv_label_set_text(ui.text, text);
        lv_obj_set_style_text_color(ui.text, lv_color_hex(UI_COLOR_TEXT), 0);
        lv_label_set_text(ui.confirm_label, locale_get("install.confirm"));
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
    } else if (ui.plan.verdict == IMAGE_INSTALL_REINSTALL || ui.plan.verdict == IMAGE_INSTALL_DOWNGRADE) {
        bool downgrade = ui.plan.verdict == IMAGE_INSTALL_DOWNGRADE;
        char text[256];
        int result = downgrade
            ? locale_format_ss(text, sizeof(text), "install.downgrade_fmt", ui.plan.installed_os, ui.plan.os)
            : locale_format_ss(text, sizeof(text), "install.reinstall_fmt", ui.plan.os, ui.plan.controller);
        if (result) {
            refuse("install.check_error");
            return;
        }
        lv_label_set_text(ui.text, text);
        lv_obj_set_style_text_color(ui.text, lv_color_hex(UI_COLOR_DANGER), 0);
        lv_label_set_text(ui.confirm_label, locale_get(downgrade ? "install.confirm_downgrade"
                                                                : "install.confirm_reinstall"));
#endif
    } else if (ui.plan.verdict == IMAGE_INSTALL_STOCK) {
        set_text("install.stock_warning", UI_COLOR_DANGER);
        lv_label_set_text(ui.confirm_label, locale_get("install.confirm_stock"));
    } else {
        refuse_verdict(ui.plan.verdict);
        return;
    }
    if (executor)
        lv_obj_remove_state(ui.confirm, LV_STATE_DISABLED);
}

static void choose(lv_event_t *event)
{
    int index = (int)(intptr_t)lv_event_get_user_data(event);
    if (ui.preparing || ui.fd >= 0 || index < 0 || index >= ui.count || atomic_load(&worker_state) != IDLE)
        return;
    for (int i = 0; i < ui.count; ++i)
        lv_obj_set_hidden(ui.files[i], true);
    if (!install_allowed() || deneb_background_action_running(DENEB_SETUP_LOCK)) {
        refuse("install.busy");
        return;
    }
    chosen = ui.choices[index];
    atomic_store(&copy_cancel, false);
    atomic_store(&worker_state, RUNNING);
    pthread_t worker;
    if (pthread_create(&worker, NULL, prepare, NULL)) {
        atomic_store(&worker_state, IDLE);
        refuse("install.copy_failed");
        return;
    }
    pthread_detach(worker);
    ui.preparing = true;
    set_text("install.preparing", UI_COLOR_TEXT);
}

static void refresh_install(void)
{
#ifdef DENEB_USB_MEDIA
    /* Only once the worker has let go of the child: an abandoned worker
     * still waits for it. */
    int state = atomic_load(&worker_state);
    if (state == IDLE || state == DONE)
        usb_child_finished(&copy_pending);
#endif
    if (!ui.preparing || atomic_load(&worker_state) != DONE)
        return;
    ui.fd = worker_fd;
    ui.plan = worker_plan;
    worker_fd = -1;
    atomic_store(&worker_state, IDLE);
    ui.preparing = false;
    show_plan();
}

/* The write waits for the updating state to be drawn. */
static bool write_pending;
static int write_ticks;

static void confirm_install(lv_event_t *event)
{
    (void)event;
    if (!executor || ui.fd < 0 || ui.lock >= 0)
        return;
    if (!install_allowed()) {
        refuse("install.busy");
        return;
    }
    /* Exclusive until the restart: no print, upload or card maintenance
     * can start once the write begins. */
    int lock = deneb_background_action_exclusive(DENEB_SETUP_LOCK);
    if (lock < 0 || !install_allowed()) {
        if (lock >= 0)
            close(lock);
        refuse("install.busy");
        return;
    }
    if (!image_install_unchanged(ui.fd, &ui.plan)) {
        close(lock);
        refuse("install.check_error");
        return;
    }
    ui.lock = lock;
    lv_obj_add_state(ui.confirm, LV_STATE_DISABLED);
    lv_obj_add_state(ui.cancel, LV_STATE_DISABLED);
    write_pending = true;
    write_ticks = 0;
    screen_mgr_push(&screen_image_installing);
}

static void cancel_install(lv_event_t *event)
{
    (void)event;
    if (ui.lock < 0)
        screen_mgr_pop();
}

static lv_obj_t *install_create(void)
{
    lv_obj_t *root = ui_create_screen(10, 0, false);
    ui.text = lv_label_create(root);
    lv_obj_set_width(ui.text, 292);
    lv_obj_set_style_text_font(ui.text, &deneb_font_12, 0);
    lv_obj_align(ui.text, LV_ALIGN_TOP_LEFT, 2, 4);
    set_text("install.choose", UI_COLOR_TEXT);
    for (int i = 0; i < ui.count; ++i) {
        ui.files[i] = ui_create_btn(root, 292, 30, ui.choices[i].name, &deneb_font_12, UI_BTN_DEFAULT, choose,
                                    (void *)(intptr_t)i, NULL);
        lv_obj_align(ui.files[i], LV_ALIGN_TOP_LEFT, 0, 26 + 34 * i);
    }
    ui.notice = lv_label_create(root);
    lv_obj_set_width(ui.notice, 292);
    lv_obj_set_style_text_font(ui.notice, &deneb_font_12, 0);
    lv_obj_set_style_text_color(ui.notice, lv_color_hex(UI_COLOR_WARN), 0);
    lv_label_set_text(ui.notice, executor ? "" : locale_get("install.disabled"));
    lv_obj_align(ui.notice, LV_ALIGN_BOTTOM_LEFT, 2, -46);
    ui.cancel = ui_create_btn(root, 142, 40, locale_get("print.cancel"), &deneb_font_14, UI_BTN_DEFAULT,
                              cancel_install, NULL, NULL);
    lv_obj_align(ui.cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    ui.confirm = ui_create_btn(root, 142, 40, locale_get("install.confirm"), &deneb_font_14, UI_BTN_DANGER,
                               confirm_install, NULL, &ui.confirm_label);
    lv_obj_align(ui.confirm, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_add_state(ui.confirm, LV_STATE_DISABLED);
    return root;
}

/* Leaving discards the copy, or tells a running worker to. */
static void install_destroy(void)
{
    if (ui.preparing) {
        atomic_store(&copy_cancel, true);
        int expected = RUNNING;
        if (!atomic_compare_exchange_strong(&worker_state, &expected, ABANDONED) && expected == DONE) {
            image_install_discard(worker_fd);
            worker_fd = -1;
            atomic_store(&worker_state, IDLE);
        }
        ui.preparing = false;
    }
    image_install_discard(ui.fd);
    ui.fd = -1;
    memset(&ui.plan, 0, sizeof(ui.plan));
}

const screen_ops_t screen_image_install = {
    .name = "install.title", .create = install_create, .destroy = install_destroy,
    .show_back = true, .refresh = refresh_install, .refresh_period_ms = 250,
};

void image_install_offer(const struct install_choice *choices, int count)
{
    if (count <= 0 || ui.lock >= 0)
        return;
    ui.count = count < INSTALL_CHOICES ? count : INSTALL_CHOICES;
    memcpy(ui.choices, choices, sizeof(*choices) * (size_t)ui.count);
    screen_mgr_push(&screen_image_install);
}

/* The dedicated updating state. It has no Back and no buttons, and
 * nothing in it returns to another screen. */
static lv_obj_t *installing_create(void)
{
    lv_obj_t *root = ui_create_screen(10, 0, false);
    installing_status = lv_label_create(root);
    lv_obj_set_width(installing_status, 292);
    lv_obj_set_style_text_font(installing_status, &deneb_font_14, 0);
    lv_obj_set_style_text_color(installing_status, lv_color_hex(UI_COLOR_WARN), 0);
    lv_label_set_text(installing_status, locale_get("install.installing"));
    lv_obj_align(installing_status, LV_ALIGN_CENTER, 0, 0);
    return root;
}

/* The push runs this at once, before anything is drawn. The write starts
 * on the next tick, once the updating text is on the panel: it blocks
 * until sysupgrade returns. */
static void installing_refresh(void)
{
    if (!write_pending || write_ticks++ == 0)
        return;
    write_pending = false;
    lv_refr_now(NULL);
    enum image_install_write_result result =
        executor ? executor->write(ui.fd, &ui.plan) : IMAGE_INSTALL_WRITE_NOT_STARTED;
    if (result == IMAGE_INSTALL_WRITE_NOT_STARTED) {
        /* sysupgrade never ran and nothing was stopped: leave this state. */
        close(ui.lock);
        ui.lock = -1;
        screen_mgr_pop();
        lv_obj_remove_state(ui.cancel, LV_STATE_DISABLED);
        refuse("install.not_started");
    } else if (result == IMAGE_INSTALL_WRITE_FAILED) {
        /* sysupgrade ran and may have stopped services. Keep the lock and
         * this state: only a restart leaves it. */
        lv_label_set_text(installing_status, locale_get("install.failed"));
    }
}

const screen_ops_t screen_image_installing = {
    .name = "install.updating", .create = installing_create, .show_back = false,
    .refresh = installing_refresh, .refresh_period_ms = 100,
};
