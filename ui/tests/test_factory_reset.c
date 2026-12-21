/* SPDX-License-Identifier: MPL-2.0 */
/* The reset prompt and steps in a private temporary root. Fake init, UCI
 * and reboot programs, a fake card and a fake overlay; no device is touched.
 * Only the fixture build links the executor to the prompt. The other build
 * compiles the prompt as every image does, with no executor. */
#undef NDEBUG
#ifdef DENEB_RESET_CONTROLLER_FIXTURE
#define DENEB_FACTORY_RESET
#endif
#include "../src/screens/screen_image_reset.c"
#include "app_fonts.h"
#include "sd_card.h"
#include "print_usb_stage.h"

#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>

static bool printing, stopping, disconnected;
int backend_manual_action_allowed(void) { return !disconnected; }
int backend_has_active_print_context(void) { return printing; }
int backend_is_stop_print_inflight(void) { return stopping; }

static deneb_sd_state_t card_state = DENEB_SD_READY;
deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *out, bool check_empty)
{
    (void)check_empty;
    if (out)
        *out = (deneb_sd_info_t){0};
    return card_state;
}

/* One failed lookup of the USB staging file, as a card read error. */
static bool stage_lookup_fails;
int __real_fstatat(int fd, const char *name, struct stat *st, int flags);
int __wrap_fstatat(int fd, const char *name, struct stat *st, int flags)
{
    if (stage_lookup_fails && !strcmp(name, DENEB_PRINT_JOB_USB_STAGE_FILE)) {
        stage_lookup_fails = false;
        errno = EIO;
        return -1;
    }
    return __real_fstatat(fd, name, st, flags);
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}

static void script(const char *path, const char *body)
{
    char text[1024];
    snprintf(text, sizeof(text), "#!/bin/sh\n%s", body);
    put(path, text);
    assert(!chmod(path, 0700));
}

static bool same(const char *path, const char *text)
{
    char data[128] = "";
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    size_t n = fread(data, 1, sizeof(data) - 1, f);
    fclose(f);
    return n == strlen(text) && !memcmp(data, text, n);
}

static bool exists(const char *path)
{
    struct stat st;
    return !lstat(path, &st);
}

static void dirs(const char *const *paths)
{
    for (; *paths; ++paths)
        assert(!mkdir(*paths, 0700));
}

#define HOME "home/3D/"
#define ROM_SHADOW "root:$6$denebdefaultroot$hash::0:99999:7:::\n"
static const char *const deneb_files[] = {
    HOME "deneb-uploads/job.gcode", HOME "deneb-uploads/nested/old.gcode",
    HOME ".deneb-web-receipts", HOME ".deneb-usb-import/job", HOME "deneb-print-history.json",
    HOME ".deneb-print-history.json.0000000000000003.tmp",
    HOME "deneb-print-history.json.corrupt-0000000000000000",
    HOME "deneb-print-active", HOME ".deneb-print-active.tmp",
    HOME "deneb-print-interrupted", HOME ".deneb-print-interrupted.tmp",
    HOME "deneb-materials/pla.xml.fdm_material", HOME "deneb-logs/printsvc.log",
    HOME "deneb-logs/.printsvc.log.00.tmp", NULL
};
static const char *const owner_files[] = {
    HOME "owner.gcode", HOME "notes/readme.txt", HOME "deneb-print-history.json.bak",
    HOME "deneb-print-active.bak", HOME "notes/deneb-print-interrupted",
    HOME "deneb-uploads-old/keep.gcode", HOME ".deneb-usb-import/notes.txt",
    HOME ".deneb-usb-import/sub/keep.txt", NULL
};

static void card_fixture(void)
{
    static const char *const paths[] = {
        "sys", "sys/class", "sys/class/block", "sys/class/block/mmcblk0", "home", HOME,
        HOME "deneb-uploads", HOME "deneb-uploads/nested", HOME "deneb-materials",
        HOME "deneb-logs", HOME "notes", HOME "deneb-uploads-old", HOME ".deneb-usb-import",
        HOME ".deneb-usb-import/sub", NULL
    };
    dirs(paths);
    put("sys/class/block/mmcblk0/diskseq", "7\n");
    for (const char *const *f = deneb_files; *f; ++f)
        put(*f, "deneb");
    for (const char *const *f = owner_files; *f; ++f)
        put(*f, "owner");
    /* A link inside Deneb's folder is removed. Its target stays. */
    assert(!symlink("../owner.gcode", HOME "deneb-uploads/link.gcode"));
}

static void linux_fixture(void)
{
    static const char *const paths[] = {
        "tmp", "etc", "etc/init.d", "sbin", "proc", "proc/self", "overlay", "overlay/upper",
        "overlay/upper/etc", "overlay/upper/etc/config", "overlay/upper/etc/deneb",
        "overlay/upper/www", "overlay/upper/root", "overlay/upper/root/.ssh",
        "rom", "rom/etc", "rom/etc/deneb", "rom/www", NULL
    };
    dirs(paths);
    script("etc/init.d/dropbear",
           "case $1 in\n"
           "stop) rm -f ssh-running ;;\n"
           "disable) rm -f ssh-enabled ;;\n"
           "running) test -f ssh-running && exit 0; exit 1 ;;\n"
           "enabled) test -f ssh-enabled && exit 0; exit 1 ;;\n"
           "*) exit 2 ;;\nesac\n");
    script("sbin/uci", "echo \"$*\" >> uci-calls\n");
    script("sbin/reboot", "test $# = 0 || exit 2\ntouch rebooted\n");
    put("ssh-running", "");
    put("ssh-enabled", "");
    put("overlay/upper/etc/shadow", "root:$6$owner$changed:0:0:99999:7:::\n");
    put("overlay/upper/etc/config/dropbear", "option enable '1'\n");
    put("overlay/upper/etc/deneb/setup-v1.complete", "");
    put("overlay/upper/etc/deneb/web-auth.conf", "secret");
    put("overlay/upper/root/.ssh/authorized_keys", "key");
    assert(!symlink("../usr/share/deneb/empty", "overlay/upper/www/deneb"));
    put("rom/etc/shadow", ROM_SHADOW);
    assert(!symlink("../usr/share/deneb/www", "rom/www/deneb"));
}

static void mounts(const char *root)
{
    char text[256];
    snprintf(text, sizeof(text),
             "/dev/root /rom squashfs ro 0 0\n"
             "%s / overlay rw,noatime,lowerdir=/,upperdir=/overlay/upper,workdir=/overlay/work 0 0\n",
             root);
    put("proc/self/mounts", text);
}

static void assert_overlay_intact(void)
{
    char target[64];
    ssize_t n = readlink("overlay/upper/www/deneb", target, sizeof(target));
    assert(n == (ssize_t)strlen("../usr/share/deneb/empty") &&
           !memcmp(target, "../usr/share/deneb/empty", (size_t)n));
    assert(same("overlay/upper/etc/shadow", "root:$6$owner$changed:0:0:99999:7:::\n"));
    assert(same("overlay/upper/etc/config/dropbear", "option enable '1'\n"));
    assert(same("overlay/upper/etc/deneb/setup-v1.complete", ""));
    assert(same("overlay/upper/etc/deneb/web-auth.conf", "secret"));
    assert(same("overlay/upper/root/.ssh/authorized_keys", "key"));
}

static void assert_card(bool deneb_present)
{
    for (const char *const *f = deneb_files; *f; ++f)
        assert(exists(*f) == deneb_present);
    for (const char *const *f = owner_files; *f; ++f)
        assert(same(*f, "owner"));
}

static void assert_untouched(void)
{
    assert_card(true);
    assert(exists("ssh-running") && exists("ssh-enabled") && !exists("uci-calls"));
    assert(exists("overlay/upper/etc/deneb/setup-v1.complete") && !exists("rebooted"));
}

static void tap(lv_obj_t *button)
{
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
}

static void button(int value, unsigned elapsed)
{
    put(DENEB_RESET_INPUT, value ? "1\n" : "0\n");
    for (unsigned i = 0; i < elapsed; i += 50) {
        lv_tick_inc(50);
        sample_reset(NULL);
    }
}

#ifndef DENEB_RESET_CONTROLLER_FIXTURE
/* Every image today: the prompt has no executor, a hold opens the same
 * disabled prompt, and the steps built without a controller command refuse. */
static void check_disabled(void)
{
    /* The image prompt: no executor, so no card token and no Confirm. */
    assert(!executor);
    screen_mgr_push(&screen_factory_reset);
    assert(!dialog.card && lv_obj_has_state(dialog.confirm, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(dialog.status), locale_get("reset.disabled")));
    tap(dialog.confirm);
    assert(dialog.lock < 0);
    tap(dialog.cancel);
    int depth = screen_mgr_depth();
    button(0, 100);
    button(1, 6100);
    button(0, 50);
    assert(screen_mgr_depth() == depth + 1 && !dialog.card);
    assert(!strcmp(lv_label_get_text(dialog.status), locale_get("reset.disabled")));
    tap(dialog.confirm);
    assert(dialog.lock < 0);
    tap(dialog.cancel);
    /* The steps themselves, built without a controller command, offer no
     * token and refuse the controller step even under the lock. */
    assert(!deneb_factory_reset_card());
    int lock = deneb_background_action_exclusive(DENEB_SETUP_LOCK);
    assert(lock >= 0 && !deneb_factory_reset_step(DENEB_RESET_PRINTER_DEFAULTS, 7));
    assert(!close(lock));
    assert_untouched();
    assert_overlay_intact();
}
#else
static bool controller_available = true, controller_works = true;
static bool crash_in_controller;
static unsigned controller_applied;

/* Stands in for a controller-defaults command that does not exist yet. */
bool deneb_reset_controller_fixture(bool apply)
{
    if (!apply)
        return controller_available;
    /* Runs after SSH is off and before anything is erased. */
    assert(!exists("ssh-running") && exists(HOME "deneb-print-history.json") &&
           exists("overlay/upper/etc/shadow"));
    if (crash_in_controller)
        raise(SIGKILL);
    ++controller_applied;
    return controller_works;
}

/* Every refusal path leaves the card, SSH, overlay and setup untouched. */
static void check_no_erase_before_confirmation(void)
{
    int depth = screen_mgr_depth();
    screen_mgr_push(&screen_factory_reset);
    assert(dialog.card == 7 && dialog.lock < 0);
    tap(dialog.cancel);
    assert(screen_mgr_depth() == depth);
    assert_untouched();

    screen_mgr_push(&screen_factory_reset);
    lv_tick_inc(30000);
    tap(dialog.confirm);
    assert(!dialog.card && dialog.lock < 0);
    tap(dialog.cancel);
    assert_untouched();

    /* The button hold opens the same prompt and confirms nothing. */
    button(0, 100);
    button(1, 6100);
    button(0, 50);
    assert(screen_mgr_depth() == depth + 1 && dialog.card == 7 && dialog.lock < 0);
    assert_untouched();
    tap(dialog.cancel);
    assert(screen_mgr_depth() == depth);
}


static void check_exclusions(void)
{
    /* A print or a pending Stop refuses the prompt and any hold. */
    printing = true;
    screen_mgr_push(&screen_factory_reset);
    assert(!dialog.card);
    tap(dialog.confirm);
    tap(dialog.cancel);
    int depth = screen_mgr_depth();
    button(1, 6100);
    button(0, 50);
    assert(screen_mgr_depth() == depth);
    printing = false;
    stopping = true;
    screen_mgr_push(&screen_factory_reset);
    assert(!dialog.card);
    tap(dialog.cancel);
    stopping = false;

    /* An upload or job holds a shared card lease, before or after the
     * prompt opens. Neither lets the reset start. */
    int upload = deneb_background_action_share(DENEB_SETUP_LOCK);
    assert(upload >= 0);
    screen_mgr_push(&screen_factory_reset);
    assert(!dialog.card);
    tap(dialog.cancel);
    assert(!close(upload));
    screen_mgr_push(&screen_factory_reset);
    assert(dialog.card == 7);
    upload = deneb_background_action_share(DENEB_SETUP_LOCK);
    assert(upload >= 0);
    tap(dialog.confirm);
    assert(!dialog.card && dialog.lock < 0);
    assert(!close(upload));
    tap(dialog.cancel);

    /* A changed or unaccepted card has no token. */
    card_state = DENEB_SD_CHANGED;
    screen_mgr_push(&screen_factory_reset);
    assert(!dialog.card);
    tap(dialog.cancel);
    card_state = DENEB_SD_READY;
    assert_untouched();
}

/* Each read-only precondition: refused at the prompt, and refused at
 * Confirm when it fails after the prompt opened. Nothing changes. */
static void refused(void (*fail)(void), void (*restore)(void))
{
    fail();
    screen_mgr_push(&screen_factory_reset);
    assert(!dialog.card);
    assert(!strcmp(lv_label_get_text(dialog.status), locale_get("reset.unavailable")));
    tap(dialog.confirm);
    tap(dialog.cancel);
    restore();
    screen_mgr_push(&screen_factory_reset);
    assert(dialog.card == 7);
    fail();
    tap(dialog.confirm);
    assert(!dialog.card && dialog.lock < 0);
    tap(dialog.cancel);
    restore();
    assert_untouched();
    assert_overlay_intact();
}

static void no_controller(void) { controller_available = false; }
static void controller(void) { controller_available = true; }
static void ram_root(void) { put("proc/self/mounts", "rootfs / rootfs rw 0 0\n"); }
static void overlay_root(void) { mounts("overlayfs:/overlay"); }
static void no_password(void) { put("rom/etc/shadow", "root::0:0:99999:7:::\n"); }
static void password(void) { put("rom/etc/shadow", ROM_SHADOW); }
static void hidden_web(void)
{
    assert(!unlink("rom/www/deneb") && !symlink("../usr/share/deneb/empty", "rom/www/deneb"));
}
static void visible_web(void)
{
    assert(!unlink("rom/www/deneb") && !symlink("../usr/share/deneb/www", "rom/www/deneb"));
}
static void image_marker(void) { put("rom/etc/deneb/setup-v1.complete", ""); }
static void no_image_marker(void) { assert(!unlink("rom/etc/deneb/setup-v1.complete")); }

static void check_preflight(void)
{
    refused(no_controller, controller);
    refused(ram_root, overlay_root);
    refused(no_password, password);
    refused(hidden_web, visible_web);
    refused(image_marker, no_image_marker);
}

/* If the boot guard cannot be written, no reset step may start. */
static void check_guard_failure(void)
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        screen_mgr_push(&screen_factory_reset);
        assert(dialog.card == 7);
        struct rlimit limit = {0, 0};
        assert(signal(SIGXFSZ, SIG_IGN) != SIG_ERR && !setrlimit(RLIMIT_FSIZE, &limit));
        tap(dialog.confirm);
        assert(!dialog.card && dialog.lock < 0);
        _exit(0);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    assert_untouched();
    assert(!deneb_background_action_running(DENEB_SETUP_LOCK));
}

/* Kill the UI inside a step, after SSH is off but before any failure
 * handler. The parent has no inherited lock or in-memory reset state. */
static void check_ui_crash(void)
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        crash_in_controller = true;
        screen_mgr_push(&screen_factory_reset);
        tap(dialog.confirm);
        _exit(1);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    assert(!exists("ssh-running") && !exists("ssh-enabled") && !exists("rebooted"));
    assert(deneb_background_action_share(DENEB_SETUP_LOCK) < 0 && errno == EBUSY);
    assert(deneb_background_action_exclusive(DENEB_SETUP_LOCK) < 0 && errno == EBUSY);
    /* A surviving guard is not proof of a live exclusive owner. */
    assert(!deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7));
    screen_mgr_push(&screen_factory_reset);
    assert(!dialog.card && dialog.lock < 0 && lv_obj_has_state(dialog.confirm, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(dialog.status), locale_get("reset.blocked")));
    tap(dialog.confirm);
    tap(dialog.cancel);
    assert_card(true);
    assert_overlay_intact();
}

/* A step that fails after Confirm: SSH is already off, nothing else has
 * changed, and the lock stays held until the restart. */
static void check_failed_controller_step(void)
{
    controller_works = false;
    screen_mgr_push(&screen_factory_reset);
    tap(dialog.confirm);
    assert(dialog.lock >= 0 && controller_applied == 1);
    assert(!strcmp(lv_label_get_text(dialog.status), locale_get("reset.incomplete")));
    assert(!exists("ssh-running") && !exists("ssh-enabled"));
    assert(same("uci-calls", "set dropbear.main.enable=0\ncommit dropbear\n"));
    assert_card(true);
    assert_overlay_intact();
    assert(!exists("rebooted"));
    /* Nothing new can take a card lease until the restart. */
    assert(deneb_background_action_share(DENEB_SETUP_LOCK) < 0 && errno == EWOULDBLOCK);
    screen_mgr_pop();
    assert(!close(dialog.lock));
    dialog.lock = -1;
    assert(deneb_background_action_share(DENEB_SETUP_LOCK) < 0 && errno == EBUSY);
    assert(!unlink(DENEB_SETUP_LOCK)); /* Fresh /tmp for the next trial. */
    controller_works = true;
    controller_applied = 0;
}

static void check_steps(void)
{
    /* Without the exclusive lock, with another card or with no card. */
    assert(!deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7));
    int lock = deneb_background_action_exclusive(DENEB_SETUP_LOCK);
    assert(lock >= 0);
    assert(!deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 8));
    assert(!deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 0));
    card_state = DENEB_SD_UNKNOWN;
    assert(!deneb_factory_reset_step(DENEB_RESET_LOGS, 7));
    card_state = DENEB_SD_READY;
    controller_works = false;
    assert(!deneb_factory_reset_step(DENEB_RESET_PRINTER_DEFAULTS, 7));
    controller_works = true;
    assert(deneb_factory_reset_step(DENEB_RESET_PRINTER_DEFAULTS, 7));
    controller_applied = 0;
    assert_card(true);

    for (int step = DENEB_RESET_PRINT_FILES; step <= DENEB_RESET_LOGS; ++step)
        assert(deneb_factory_reset_step(step, 7));
    assert_card(false);
    assert(!exists(HOME "deneb-uploads/link.gcode") && !exists(HOME "deneb-uploads/nested"));
    struct stat st;
    assert(!stat(HOME "deneb-uploads", &st) && S_ISDIR(st.st_mode));
    assert(!stat(HOME "deneb-logs", &st) && S_ISDIR(st.st_mode));
    assert(!stat(HOME "deneb-materials", &st) && S_ISDIR(st.st_mode));
    /* Only the USB staging file goes. Its folder stays while it holds
     * anything else, and goes once it would be empty. */
    assert(!stat(HOME ".deneb-usb-import/sub", &st) && S_ISDIR(st.st_mode));
    assert(!unlink(HOME ".deneb-usb-import/sub/keep.txt") && !rmdir(HOME ".deneb-usb-import/sub"));
    assert(!unlink(HOME ".deneb-usb-import/notes.txt"));
    put(HOME ".deneb-usb-import/job", "deneb");
    /* A failed lookup is never taken for a missing file: the step fails
     * and the staging file stays for the next attempt. */
    stage_lookup_fails = true;
    assert(!deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7));
    assert(!stage_lookup_fails && same(HOME ".deneb-usb-import/job", "deneb"));
    assert(deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7));
    assert(!exists(HOME ".deneb-usb-import"));
    assert(deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7));
    put(HOME ".deneb-usb-import", "owner");
    assert(deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7));
    assert(same(HOME ".deneb-usb-import", "owner") && !unlink(HOME ".deneb-usb-import"));
    assert(!mkdir(HOME ".deneb-usb-import", 0700) && !mkdir(HOME ".deneb-usb-import/sub", 0700));
    put(HOME ".deneb-usb-import/notes.txt", "owner");
    put(HOME ".deneb-usb-import/sub/keep.txt", "owner");

    /* No overlay on / means a RAM system: refuse and keep everything. */
    put("proc/self/mounts", "rootfs / rootfs rw 0 0\n");
    assert(!deneb_factory_reset_step(DENEB_RESET_LINUX_DEFAULTS, 7));
    assert(!deneb_factory_reset_step(DENEB_RESET_REQUIRE_SETUP, 7));
    /* The last mount on / is the visible root. */
    put("proc/self/mounts",
        "overlayfs:/overlay / overlay rw,upperdir=/overlay/upper,workdir=/overlay/work 0 0\n"
        "/dev/ram0 / ext4 rw 0 0\n");
    assert(!deneb_factory_reset_step(DENEB_RESET_LINUX_DEFAULTS, 7));
    assert(exists("overlay/upper/etc/shadow"));
    /* A root of another type with a look-alike upper option and directory
     * is not the overlay. Nothing below it may be erased. */
    static const char *const not_overlay[] = {
        "/dev/mtdblock6 / jffs2 rw,upperdir=/overlay/upper,workdir=/overlay/work 0 0\n",
        "ubi0:rootfs_data / ubifs rw,upperdir=/overlay/upper 0 0\n",
        "tmpfs / tmpfs rw,upperdir=/overlay/upper,workdir=/overlay/work 0 0\n",
    };
    for (size_t i = 0; i < sizeof(not_overlay) / sizeof(*not_overlay); ++i) {
        put("proc/self/mounts", not_overlay[i]);
        assert(!deneb_factory_reset_step(DENEB_RESET_LINUX_DEFAULTS, 7));
        assert_overlay_intact();
    }
    mounts("overlayfs:/overlay");
    assert(!deneb_factory_reset_step(DENEB_RESET_SSH_PASSWORD, 7));
    assert(!deneb_factory_reset_step(DENEB_RESET_WEB_DEFAULTS, 7));
    assert(!deneb_factory_reset_step(DENEB_RESET_REQUIRE_SETUP, 7));
    assert(deneb_factory_reset_step(DENEB_RESET_LINUX_DEFAULTS, 7));
    assert(!stat("overlay/upper", &st) && S_ISDIR(st.st_mode) && !rmdir("overlay/upper") &&
           !mkdir("overlay/upper", 0700));
    assert(same("rom/etc/shadow", ROM_SHADOW));

    /* The image's root entry must be set; the Web root must be visible. */
    put("rom/etc/shadow", "root::0:0:99999:7:::\n");
    assert(!deneb_factory_reset_step(DENEB_RESET_SSH_PASSWORD, 7));
    put("rom/etc/shadow", ROM_SHADOW);
    assert(deneb_factory_reset_step(DENEB_RESET_SSH_PASSWORD, 7));
    assert(!unlink("rom/www/deneb") && !symlink("../usr/share/deneb/empty", "rom/www/deneb"));
    assert(!deneb_factory_reset_step(DENEB_RESET_WEB_DEFAULTS, 7));
    assert(!unlink("rom/www/deneb") && !symlink("../usr/share/deneb/www", "rom/www/deneb"));
    assert(deneb_factory_reset_step(DENEB_RESET_WEB_DEFAULTS, 7));
    assert(deneb_factory_reset_step(DENEB_RESET_REQUIRE_SETUP, 7));
    assert(!exists("rebooted") && deneb_factory_reset_step(DENEB_RESET_RESTART, 7));
    assert(exists("rebooted"));
    assert_card(false);
    for (const char *const *f = owner_files; *f; ++f)
        assert(same(*f, "owner"));
    assert(!close(lock));
}

/* Confirm in a fresh root runs every step and requests the restart. */
static void check_full_reset(void)
{
    screen_mgr_push(&screen_factory_reset);
    assert(dialog.card == 7);
    tap(dialog.confirm);
    assert(!strcmp(lv_label_get_text(dialog.status), locale_get("reset.restarting")));
    assert(controller_applied == 1 && exists("rebooted"));
    assert(!exists("ssh-running") && !exists("ssh-enabled"));
    assert_card(false);
    assert(!rmdir("overlay/upper") && !mkdir("overlay/upper", 0700));
    screen_mgr_pop();
    assert(!close(dialog.lock));
    dialog.lock = -1;
}
#endif

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}

static lv_obj_t *home_create(void)
{
    return ui_create_screen(10, 0, false);
}

static char root[] = "./factory-reset-XXXXXX";

static void enter_root(void)
{
    strcpy(root, "./factory-reset-XXXXXX");
    assert(mkdtemp(root) && !chdir(root));
    card_fixture();
    linux_fixture();
    mounts("overlayfs:/overlay");
    put(DENEB_RESET_INPUT, "0\n");
}

static void leave_root(void)
{
    char command[64];
    snprintf(command, sizeof(command), "rm -rf -- '%s'", root);
    assert(!chdir("..") && !system(command));
}

int main(void)
{
    static uint16_t draw_buffer[320 * 40];
    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    lv_display_t *display = lv_display_create(320, 240);
    assert(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    screen_mgr_init();
    static const screen_ops_t home = {.name = "home", .create = home_create};
    screen_mgr_push(&home);

    enter_root();
#ifdef DENEB_RESET_CONTROLLER_FIXTURE
    check_no_erase_before_confirmation();
    check_exclusions();
    check_preflight();
    check_ui_crash();
    leave_root();
    enter_root();
    check_guard_failure();
    check_failed_controller_step();
    check_steps();
    leave_root();
    enter_root();
    check_full_reset();
#else
    check_disabled();
#endif
    leave_root();

    locale_deinit();
    lv_deinit();
    return 0;
}
