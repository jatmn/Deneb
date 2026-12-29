/* SPDX-License-Identifier: MPL-2.0 */
/* The reset prompt and steps in a private temporary root. Fake init, UCI
 * and reboot programs, a fake card and a fake overlay; no device is touched.
 * Only the fixture build links the executor to the prompt. The other build
 * compiles the prompt as every image does, with no executor. */
#ifdef DENEB_RESET_CONTROLLER_FIXTURE
#define DENEB_FACTORY_RESET
#endif
#include "../../common/tests/fixture_file.h"
#include "../src/screens/screen_image_reset.c"
#include "maintenance_fixture.h"
#include "sd_card.h"
#include "usb_stage_fixture.h"

#include <sys/resource.h>

static deneb_sd_state_t card_state = DENEB_SD_READY;
STUB_RESPONSE(deneb_sd_state_t, deneb_sd_inspect, (deneb_sd_info_t *out, bool check_empty),
              FIXTURE_REPLY(!out && !check_empty, card_state))

FIXTURE_READING(bool same(const char *path, const char *text),
    char data[128], !strcmp(read_fixture_text(path, data, sizeof(data) - 1), text))

FIXTURE_PROBE(bool exists(const char *path), fixture_entry(AT_FDCWD, path))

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
    HOME "deneb-logs/.printsvc.log.00.tmp"
};
static const char *const owner_files[] = {
    HOME "owner.gcode", HOME "notes/readme.txt", HOME "deneb-print-history.json.bak",
    HOME "deneb-print-active.bak", HOME "notes/deneb-print-interrupted",
    HOME "deneb-uploads-old/keep.gcode", HOME ".deneb-usb-import/notes.txt",
    HOME ".deneb-usb-import/sub/keep.txt"
};

static const struct { const char *file, *text; } overlay[] = {
    {"overlay/upper/etc/shadow", "root:$6$owner$changed:0:0:99999:7:::\n"},
    {"overlay/upper/etc/config/dropbear", "option enable '1'\n"},
    {"overlay/upper/etc/deneb/setup-v1.complete", ""},
    {"overlay/upper/etc/deneb/web-auth.conf", "secret"},
    {"overlay/upper/root/.ssh/authorized_keys", "key"},
};

static void linux_fixture(void)
{
    EXPECT_EACH_TEXT(path, !mkdir(path, 0700),
        "tmp", "etc", "etc/init.d", "sbin", "proc", "proc/self", "overlay", "overlay/upper",
        "overlay/upper/etc", "overlay/upper/etc/config", "overlay/upper/etc/deneb",
        "overlay/upper/www", "overlay/upper/root", "overlay/upper/root/.ssh",
        "rom", "rom/etc", "rom/etc/deneb", "rom/www");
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
    RUN_TABLE(i, overlay, put(overlay[i].file, overlay[i].text));
    AFTER_OK(symlink("../usr/share/deneb/empty", "overlay/upper/www/deneb"), put("rom/etc/shadow", ROM_SHADOW));
    assert(!symlink("../usr/share/deneb/www", "rom/www/deneb"));
}

FIXTURE_ACTION(void mounts(const char *root), root,
    put("proc/self/mounts", fixture_text(256,
        "/dev/root /rom squashfs ro 0 0\n"
        "%s / overlay rw,noatime,lowerdir=/,upperdir=/overlay/upper,workdir=/overlay/work 0 0\n",
        root)))

static void assert_overlay_intact(void)
{
    char target[64];
    ssize_t n = readlink("overlay/upper/www/deneb", target, sizeof(target));
    assert(n == (ssize_t)strlen("../usr/share/deneb/empty") &&
           !memcmp(target, "../usr/share/deneb/empty", (size_t)n));
    EXPECT_TABLE(i, overlay, same(overlay[i].file, overlay[i].text));
}

static void assert_card(bool deneb_present)
{
    EXPECT_TABLE(i, deneb_files, exists(deneb_files[i]) == deneb_present);
    EXPECT_TABLE(i, owner_files, same(owner_files[i], "owner"));
}

static void assert_untouched(void)
{
    EXPECT_AFTER(assert_card(true), exists("ssh-running") && exists("ssh-enabled") && !exists("uci-calls"));
    assert(exists("overlay/upper/etc/deneb/setup-v1.complete") && !exists("rebooted"));
}

#ifndef DENEB_RESET_CONTROLLER_FIXTURE
FIXTURE_SEQUENCE(void cancel_disabled_reset(void), dialog.confirm && dialog.cancel,
    CHECK_THEN(label_reads(dialog.status, locale_get("reset.disabled")), EXPECT_CLICK(dialog.confirm, dialog.lock < 0)),
    send_click(dialog.cancel))

/* Every image today: the prompt has no executor, a hold opens the same
 * disabled prompt, and the steps built without a controller command refuse. */
static void check_disabled(void)
{
    EXPECT_OPEN(screen_factory_reset, !dialog.card && lv_obj_is_disabled(dialog.confirm));
    cancel_disabled_reset();
    SNAPSHOT_BEFORE(depth, screen_mgr_depth(), button(0, 100));
    EXPECT_SCREEN(hold_and_release(6100), screen_mgr_depth() == depth + 1 && !dialog.card);
    cancel_disabled_reset();
    /* The steps themselves, built without a controller command, offer no
     * token and refuse the controller step even under the lock. */
    assert(!deneb_factory_reset_card());
    int lock = deneb_background_action_exclusive(DENEB_SETUP_LOCK);
    FINISH_HANDLE(lock, lock >= 0 && !deneb_factory_reset_step(DENEB_RESET_PRINTER_DEFAULTS, 7));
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
    COUNT_EVENT(controller_applied, return controller_works);
}

FIXTURE_ACTION(void open_reset(uint64_t token), screen_factory_reset.create,
    EXPECT_OPEN(screen_factory_reset, dialog.card == token && dialog.lock < 0))

/* Every refusal path leaves the card, SSH, overlay and setup untouched. */
static void check_no_erase_before_confirmation(void)
{
    SNAPSHOT_BEFORE(depth, screen_mgr_depth(), open_reset(7));
    EXPECT_CLICK(dialog.cancel, screen_mgr_depth() == depth);
    assert_untouched();

    screen_mgr_push(&screen_factory_reset);
    lv_tick_inc(30000);
    EXPECT_CLICK(dialog.confirm, !dialog.card && dialog.lock < 0);
    send_click(dialog.cancel);
    assert_untouched();

    /* The button hold opens the same prompt and confirms nothing. */
    button(0, 100);
    EXPECT_SCREEN(hold_and_release(6100), screen_mgr_depth() == depth + 1 && dialog.card == 7 && dialog.lock < 0);
    assert_untouched();
    EXPECT_CLICK(dialog.cancel, screen_mgr_depth() == depth);
}

static void check_exclusions(void)
{
    /* A print or a pending Stop refuses the prompt and any hold. */
    DRIVE_VALUE(printing, true, open_reset(0));
    send_click(dialog.confirm);
    send_click(dialog.cancel);
    SNAPSHOT_BEFORE(depth, screen_mgr_depth(), EXPECT_SCREEN(hold_and_release(6100), screen_mgr_depth() == depth));
    DRIVE_PAIR(printing, false, stopping, true, open_reset(0));
    send_click(dialog.cancel);
    stopping = false;

    /* An upload or job holds a shared card lease, before or after the
     * prompt opens. Neither lets the reset start. */
    int upload = checked_fd(deneb_background_action_share(DENEB_SETUP_LOCK));
    open_reset(0);
    send_click(dialog.cancel);
    AFTER_OK(close(upload), open_reset(7));
    upload = checked_fd(deneb_background_action_share(DENEB_SETUP_LOCK));
    EXPECT_CLICK(dialog.confirm, !dialog.card && dialog.lock < 0);
    AFTER_OK(close(upload), send_click(dialog.cancel));

    /* A changed or unaccepted card has no token. */
    DRIVE_VALUE(card_state, DENEB_SD_CHANGED, open_reset(0));
    send_click(dialog.cancel);
    DRIVE_VALUE(card_state, DENEB_SD_READY, assert_untouched());
}

/* Each read-only precondition: refused at the prompt, and refused at
 * Confirm when it fails after the prompt opened. Nothing changes. */
static void refused(void (*fail)(void), void (*restore)(void))
{
    fail();
    EXPECT_AFTER(open_reset(0), label_reads(dialog.status, locale_get("reset.unavailable")));
    send_click(dialog.confirm);
    send_click(dialog.cancel);
    restore();
    open_reset(7);
    fail();
    EXPECT_CLICK(dialog.confirm, !dialog.card && dialog.lock < 0);
    send_click(dialog.cancel);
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

FIXTURE_SEQUENCE(void check_preflight(void), controller_available,
    refused(no_controller, controller),
    refused(ram_root, overlay_root);
    refused(no_password, password);
    refused(hidden_web, visible_web);
    refused(image_marker, no_image_marker))

/* If the boot guard cannot be written, no reset step may start. */
static void check_guard_failure(void)
{
    FIXTURE_CHILD(child) {
        open_reset(7);
        struct rlimit limit = {0, 0};
        assert(signal(SIGXFSZ, SIG_IGN) != SIG_ERR && !setrlimit(RLIMIT_FSIZE, &limit));
        EXPECT_CLICK(dialog.confirm, !dialog.card && dialog.lock < 0);
        _exit(0);
    }
    expect_child_exit(child, 0);
    EXPECT_AFTER(assert_untouched(), !deneb_background_action_running(DENEB_SETUP_LOCK));
}

/* Kill the UI inside a step, after SSH is off but before any failure
 * handler. The parent has no inherited lock or in-memory reset state. */
static void check_ui_crash(void)
{
    FIXTURE_CHILD(child) {
        DRIVE_VALUE(crash_in_controller, true, screen_mgr_push(&screen_factory_reset));
        send_click(dialog.confirm);
        _exit(1);
    }
    FIXTURE_OUTPUT(int status, waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    assert(!exists("ssh-running") && !exists("ssh-enabled") && !exists("rebooted"));
    assert(deneb_background_action_share(DENEB_SETUP_LOCK) < 0 && errno == EBUSY);
    assert(deneb_background_action_exclusive(DENEB_SETUP_LOCK) < 0 && errno == EBUSY);
    /* A surviving guard is not proof of a live exclusive owner. */
    assert(!deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7));
    EXPECT_OPEN(screen_factory_reset, !dialog.card && dialog.lock < 0 && lv_obj_is_disabled(dialog.confirm));
    CHECK_THEN(label_reads(dialog.status, locale_get("reset.blocked")), send_click(dialog.confirm));
    send_click(dialog.cancel);
    assert_card(true);
    assert_overlay_intact();
}

/* A step that fails after Confirm: SSH is already off, nothing else has
 * changed, and the lock stays held until the restart. */
static void check_failed_controller_step(void)
{
    DRIVE_VALUE(controller_works, false, screen_mgr_push(&screen_factory_reset));
    EXPECT_CLICK(dialog.confirm, dialog.lock >= 0 && controller_applied == 1);
    assert(label_reads(dialog.status, locale_get("reset.incomplete")));
    assert(!exists("ssh-running") && !exists("ssh-enabled"));
    CHECK_THEN(same("uci-calls", "set dropbear.main.enable=0\ncommit dropbear\n"), assert_card(true));
    EXPECT_AFTER(assert_overlay_intact(), !exists("rebooted"));
    /* Nothing new can take a card lease until the restart. */
    CHECK_AND_POP(deneb_background_action_share(DENEB_SETUP_LOCK) < 0 && errno == EWOULDBLOCK);
    assert(!close(dialog.lock));
    EXPECT_AFTER(dialog.lock = -1, deneb_background_action_share(DENEB_SETUP_LOCK) < 0 && errno == EBUSY);
    assert(!unlink(DENEB_SETUP_LOCK)); /* Fresh /tmp for the next trial. */
    SAMPLE_PAIR(controller_works, true, controller_applied, 0);
}

static void check_steps(void)
{
    /* Without the exclusive lock, with another card or with no card. */
    assert(!deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7));
    int lock = checked_fd(deneb_background_action_exclusive(DENEB_SETUP_LOCK));
    assert(!deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 8));
    assert(!deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 0));
    EXPECT_AFTER(card_state = DENEB_SD_UNKNOWN, !deneb_factory_reset_step(DENEB_RESET_LOGS, 7));
    card_state = DENEB_SD_READY;
    EXPECT_AFTER(controller_works = false, !deneb_factory_reset_step(DENEB_RESET_PRINTER_DEFAULTS, 7));
    EXPECT_AFTER(controller_works = true, deneb_factory_reset_step(DENEB_RESET_PRINTER_DEFAULTS, 7));
    DRIVE_VALUE(controller_applied, 0, assert_card(true));

    EXPECT_RANGE(int, step, DENEB_RESET_PRINT_FILES, DENEB_RESET_LOGS + 1, deneb_factory_reset_step(step, 7));
    EXPECT_AFTER(assert_card(false), !exists(HOME "deneb-uploads/link.gcode") && !exists(HOME "deneb-uploads/nested"));
    FIXTURE_OUTPUT(struct stat st, !stat(HOME "deneb-uploads", &st) && S_ISDIR(st.st_mode));
    assert(!stat(HOME "deneb-logs", &st) && S_ISDIR(st.st_mode));
    assert(!stat(HOME "deneb-materials", &st) && S_ISDIR(st.st_mode));
    /* Only the USB staging file goes. Its folder stays while it holds
     * anything else, and goes once it would be empty. */
    assert(!stat(HOME ".deneb-usb-import/sub", &st) && S_ISDIR(st.st_mode));
    assert(!unlink(HOME ".deneb-usb-import/sub/keep.txt") && !rmdir(HOME ".deneb-usb-import/sub"));
    AFTER_OK(unlink(HOME ".deneb-usb-import/notes.txt"), put(HOME ".deneb-usb-import/job", "deneb"));
    /* A failed lookup is never taken for a missing file: the step fails
     * and the staging file stays for the next attempt. */
    EXPECT_AFTER(stage_lookup_fails = true, !deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7));
    assert(!stage_lookup_fails && same(HOME ".deneb-usb-import/job", "deneb"));
    EXPECT_FLAG(deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7), true, !exists(HOME ".deneb-usb-import"));
    assert(deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7));
    EXPECT_AFTER(put(HOME ".deneb-usb-import", "owner"), deneb_factory_reset_step(DENEB_RESET_PRINT_FILES, 7));
    assert(same(HOME ".deneb-usb-import", "owner") && !unlink(HOME ".deneb-usb-import"));
    assert(!mkdir(HOME ".deneb-usb-import", 0700) && !mkdir(HOME ".deneb-usb-import/sub", 0700));
    put(HOME ".deneb-usb-import/notes.txt", "owner");
    put(HOME ".deneb-usb-import/sub/keep.txt", "owner");

    /* No overlay on / means a RAM system: refuse and keep everything. */
    EXPECT_AFTER(ram_root(), !deneb_factory_reset_step(DENEB_RESET_LINUX_DEFAULTS, 7));
    assert(!deneb_factory_reset_step(DENEB_RESET_REQUIRE_SETUP, 7));
    /* The last mount on / is the visible root. */
    EXPECT_AFTER(put("proc/self/mounts",
                     "overlayfs:/overlay / overlay rw,upperdir=/overlay/upper,workdir=/overlay/work 0 0\n"
                     "/dev/ram0 / ext4 rw 0 0\n"), !deneb_factory_reset_step(DENEB_RESET_LINUX_DEFAULTS, 7));
    assert(exists("overlay/upper/etc/shadow"));
    /* A root of another type with a look-alike upper option and directory
     * is not the overlay. Nothing below it may be erased. */
    FOR_EACH_TEXT(other_mount,
        "/dev/mtdblock6 / jffs2 rw,upperdir=/overlay/upper,workdir=/overlay/work 0 0\n",
        "ubi0:rootfs_data / ubifs rw,upperdir=/overlay/upper 0 0\n",
        "tmpfs / tmpfs rw,upperdir=/overlay/upper,workdir=/overlay/work 0 0\n"
    ) {
        EXPECT_AFTER(put("proc/self/mounts", other_mount), !deneb_factory_reset_step(DENEB_RESET_LINUX_DEFAULTS, 7));
        assert_overlay_intact();
    }
    EXPECT_AFTER(mounts("overlayfs:/overlay"), !deneb_factory_reset_step(DENEB_RESET_SSH_PASSWORD, 7));
    assert(!deneb_factory_reset_step(DENEB_RESET_WEB_DEFAULTS, 7));
    assert(!deneb_factory_reset_step(DENEB_RESET_REQUIRE_SETUP, 7));
    EXPECT_FLAG(deneb_factory_reset_step(DENEB_RESET_LINUX_DEFAULTS, 7), true,
        !stat("overlay/upper", &st) && S_ISDIR(st.st_mode) && !rmdir("overlay/upper") && !mkdir("overlay/upper", 0700));
    assert(same("rom/etc/shadow", ROM_SHADOW));

    /* The image's root entry must be set; the Web root must be visible. */
    EXPECT_AFTER(no_password(), !deneb_factory_reset_step(DENEB_RESET_SSH_PASSWORD, 7));
    EXPECT_AFTER(password(), deneb_factory_reset_step(DENEB_RESET_SSH_PASSWORD, 7));
    EXPECT_AFTER(hidden_web(), !deneb_factory_reset_step(DENEB_RESET_WEB_DEFAULTS, 7));
    EXPECT_AFTER(visible_web(), deneb_factory_reset_step(DENEB_RESET_WEB_DEFAULTS, 7));
    assert(deneb_factory_reset_step(DENEB_RESET_REQUIRE_SETUP, 7));
    EXPECT_FLAG(!exists("rebooted") && deneb_factory_reset_step(DENEB_RESET_RESTART, 7), true, exists("rebooted"));
    EXPECT_AFTER(assert_card(false), !close(lock));
}

/* Confirm in a fresh root runs every step and requests the restart. */
FIXTURE_SEQUENCE(void check_full_reset(void), !controller_applied,
    open_reset(7),
    EXPECT_CLICK(dialog.confirm, label_reads(dialog.status, locale_get("reset.restarting")));
    EXPECT_FLAG(controller_applied == 1 && exists("rebooted"), true, !exists("ssh-running") && !exists("ssh-enabled"));
    assert_card(false);
    CHECK_THEN(!rmdir("overlay/upper") && !mkdir("overlay/upper", 0700), screen_mgr_pop());
    AFTER_OK(close(dialog.lock), dialog.lock = -1))
#endif

static char root[] = "./factory-reset-XXXXXX";

static void enter_root(void)
{
    EXPECT_AFTER(strcpy(root, "./factory-reset-XXXXXX"), mkdtemp(root) && !chdir(root));

    EXPECT_EACH_TEXT(path, !mkdir(path, 0700),
        "sys", "sys/class", "sys/class/block", "sys/class/block/mmcblk0", "home", HOME,
        HOME "deneb-uploads", HOME "deneb-uploads/nested", HOME "deneb-materials",
        HOME "deneb-logs", HOME "notes", HOME "deneb-uploads-old", HOME ".deneb-usb-import",
        HOME ".deneb-usb-import/sub");
    put("sys/class/block/mmcblk0/diskseq", "7\n");
    RUN_TABLE(i, deneb_files, put(deneb_files[i], "deneb"));
    RUN_TABLE(i, owner_files, put(owner_files[i], "owner"));
    /* A link inside Deneb's folder is removed. Its target stays. */
    assert(!symlink("../owner.gcode", HOME "deneb-uploads/link.gcode"));

    linux_fixture();
    mounts("overlayfs:/overlay");
    put(DENEB_RESET_INPUT, "0\n");
}

static void leave_root(void)
{
    FIXTURE_RESULT(char *command, fixture_text(64, "rm -rf -- '%s'", root), !chdir("..") && !system(command));
}

int main(void)
{
    start_maintenance_ui();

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

    stop_graphics();
    return 0;
}
