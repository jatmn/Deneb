/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include <dirent.h>
static struct dirent *scan_readdir(DIR *dir);
#define readdir scan_readdir
#define DENEB_USB_ROOTS "usb", "other"
#include "../src/screens/screen_image_update.c"
#undef readdir
#include "../src/screens/screen_image_reset.c"
#include "../src/screens/release_button.h"

#include <assert.h>
#include <stdio.h>

/* Change the first root while the worker reads the other directory. */
enum root_change { UNCHANGED, REPLACE, REMOVE, APPEAR };
static atomic_int change_usb;
static struct dirent *scan_readdir(DIR *dir)
{
    struct dirent *entry = readdir(dir);
    if (entry && !strcmp(entry->d_name, "unrelated")) {
        int change = atomic_exchange(&change_usb, UNCHANGED);
        if (change == REPLACE)
            assert(!rename("usb", "detached"));
        if (change == REMOVE)
            assert(!rmdir("usb"));
        if (change == REPLACE || change == APPEAR)
            assert(!mkdir("usb", 0700));
    }
    return entry;
}

static void write_fixture(const char *name, const char *bytes, size_t length)
{
    int fd = open(name, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    assert(fd >= 0 && write(fd, bytes, length) == (ssize_t)length);
    assert(!close(fd));
}

static lv_obj_t *visible(void)
{
    lv_obj_t *screen = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_update_layout(screen);
    return screen;
}

static void release_reply(const char *text)
{
    write_fixture("release-reply", text, strlen(text));
}

static void check_release_button(void)
{
    const char client[] =
        "#!/bin/sh\nset -eu\n"
        "test \"$#\" = 1 && test \"$1\" = '--check-release' || exit 2\n"
        "printf . >> release-called\n"
        "test ! -f stall || exec /bin/sleep 3\n"
        "test ! -f fail || exit 60\n"
        "exec /bin/cat release-reply\n";
    write_fixture("mock-release", client, sizeof(client) - 1);
    assert(!chmod("mock-release", 0700));
    release_reply("none\n\n200");
    lv_obj_t *page = lv_obj_create(lv_screen_active());
    add_release_button(page);
    refresh_release();
    assert(access("release-called", F_OK) < 0 && errno == ENOENT);
    lv_obj_send_event(release_check_button, LV_EVENT_CLICKED, NULL);
    assert(lv_obj_has_state(release_check_button, LV_STATE_DISABLED));
    for (int i = 0; i < 1000 && atomic_load(&release_state) == RELEASE_CHECKING; ++i)
        usleep(1000);
    refresh_release();
    assert(!lv_obj_has_state(release_check_button, LV_STATE_DISABLED));
    assert(strstr(lv_label_get_text(check_result), "No stable release"));
    struct stat st;
    assert(!stat("release-called", &st) && st.st_size == 1);
    lv_obj_delete(page);

    char stable[DENEB_RELEASE_SIZE];
    release_reply("1.10.0\n\n200");
    assert(deneb_check_release("1.9.999999", stable) == DENEB_RELEASE_NEWER);
    assert(!strcmp(stable, "1.10.0"));
    assert(deneb_check_release("1.10.0", stable) == DENEB_RELEASE_CURRENT);
    assert(deneb_check_release("2.0.0", stable) == DENEB_RELEASE_CURRENT);
    assert(deneb_check_release("abcdef012345", stable) == DENEB_RELEASE_DEVELOPMENT);
    assert(!strcmp(stable, "1.10.0"));
    release_reply("999999.999999.999999\n200");
    assert(deneb_check_release("0.0.1", stable) == DENEB_RELEASE_NEWER);
    assert(deneb_check_release("0.0.0-test+0123456789ab", stable) == DENEB_RELEASE_DEVELOPMENT);
    release_reply("0.0.0\n200");
    assert(deneb_check_release("0.0.1", stable) == DENEB_RELEASE_FAILED && !stable[0]);
    const char *invalid[] = {
        "1.2.3\n302", "1.2.3\n404", "none\n500", "\n200", "1.2\n200",
        "1.02.3\n200", "1.2.3-rc\n200", "1.2.3\n4.5.6\n200", "1000000.2.3\n200",
        "1.2.3\n200........................................\n200"
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        release_reply(invalid[i]);
        assert(deneb_check_release("1.0.0", stable) == DENEB_RELEASE_FAILED && !stable[0]);
    }
    const char embedded[] = "1.2.3\0extra\n200";
    write_fixture("release-reply", embedded, sizeof(embedded) - 1);
    assert(deneb_check_release("1.0.0", stable) == DENEB_RELEASE_FAILED);
    release_reply("1.2.3\n200");
    write_fixture("fail", "", 0);
    assert(deneb_check_release("1.0.0", stable) == DENEB_RELEASE_FAILED);
    assert(!unlink("fail"));
    write_fixture("stall", "", 0);
    alarm(2);
    assert(deneb_check_release("1.0.0", stable) == DENEB_RELEASE_FAILED);
    alarm(0);
    assert(!unlink("stall") && !unlink("release-called"));
    assert(!unlink("release-reply") && !unlink("mock-release"));
}

/* A stand-in for usign that gives the verdict, and the key it is given.
 * Real signatures are checked in test_install_file.c and against real
 * usign in tools/check-image-update-selftest.sh. */
static const char trusted_key[] = "untrusted comment: test key\n"
                                  "RWQxMjM0NTY3OGtra2tra2tra2tra2tra2tra2tra2tra2tra2tra2tr\n";
static void usign_exits(int status)
{
    char script[64];
    int length = snprintf(script, sizeof(script), "#!/bin/sh\ncat > /dev/null\nexit %d\n", status);
    write_fixture("usign", script, (size_t)length);
    assert(!chmod("usign", 0700));
}

static void scan_and_wait(lv_obj_t *scan)
{
    lv_obj_send_event(scan, LV_EVENT_CLICKED, NULL);
    for (int i = 0; i < 1000 && atomic_load(&result) == SCANNING; i++)
        usleep(1000);
    assert(atomic_load(&result) != SCANNING);
    screen_update.refresh();
}

/* The version, the result and the notice share one card, above the buttons.
 * They need no scrolling. */
static void check_update_text(void)
{
    lv_obj_t *page = visible(), *text = lv_obj_get_child(page, 0);
    lv_obj_update_layout(page);
    assert(lv_obj_get_child_count(page) == 2 && !lv_obj_get_scroll_bottom(text));
    assert(lv_obj_get_y2(text) < lv_obj_get_y(lv_obj_get_child(page, 1)));
    text = lv_obj_get_child(text, 0);
    assert(strstr(lv_label_get_text(lv_obj_get_child(text, 0)), "Version"));
    assert(lv_obj_get_child(text, 1) == label && lv_obj_get_child(text, 2) == notice);
    assert(lv_obj_get_y2(label) < lv_obj_get_y(notice));
}

static void check_usb(void)
{
    assert(count_candidates() == 0);
    assert(!mkdir("usb", 0700));
    assert(count_candidates() == 0);
    char image[100] = "test";
    memcpy(image + sizeof(image) - 72, "DENEB002", 8);
    write_fixture("usb/omega2.bin", image, sizeof(image));
    image[sizeof(image) - 72] = '?';
    write_fixture("usb/old.deneb", image, sizeof(image));
    assert(!symlink("omega2.bin", "usb/link.deneb"));
    assert(!mkfifo("usb/pipe.deneb", 0600));
    /* Identified by content: a Deneb envelope under the recovery file name.
     * After the envelope marker identifies it, usign decides the signature
     * before the record, metadata or payload is read. */
    usign_exits(1);
    assert(count_candidates() == (1 | 1 << INSTALL_FILE_DENEB_BAD_SIGNATURE << KIND_SHIFT));
    /* A valid signature over an invalid record still refuses the file. */
    usign_exits(0);
    assert(count_candidates() == (1 | 1 << INSTALL_FILE_WRONG_BOARD_OR_LAYOUT << KIND_SHIFT));
    /* A check that cannot run, or ends abnormally, is no verdict. */
    usign_exits(2);
    assert(count_candidates() == -1);
    assert(!unlink("usign"));
    assert(count_candidates() == -1);
    usign_exits(1);
    assert(!rename("update-key.pub", "key.saved"));
    assert(count_candidates() == -1);
    assert(!rename("key.saved", "update-key.pub"));
    assert(count_candidates() == (1 | 1 << INSTALL_FILE_DENEB_BAD_SIGNATURE << KIND_SHIFT));
    /* Model a detached reader across Back and reopen. The global scan
     * slot stays occupied, but the old count belongs to neither new view. */
    screen_mgr_push(&screen_update);
    atomic_store(&result, SCANNING);
    requested = true;
    screen_mgr_pop();
    screen_mgr_push(&screen_update);
    screen_update.refresh();
    assert(lv_obj_has_state(scan_button, LV_STATE_DISABLED));
    scan_usb(NULL);
    assert(!requested && atomic_load(&result) == SCANNING);
    atomic_store(&result, 47);
    screen_update.refresh();
    assert(!lv_obj_has_state(scan_button, LV_STATE_DISABLED));
    lv_obj_t *count = label, *scan = scan_button;
    assert(strstr(lv_label_get_text(count), "Insert a USB"));
    scan_and_wait(scan);
    assert(strstr(lv_label_get_text(count), "USB install files  1"));
    check_update_text();
    assert(!mkdir("other", 0700));
    write_fixture("other/unrelated", "", 0);
    /* Replace the populated root with an empty one, remove it, then
     * recreate it. Each stable rescan should find zero candidates. */
    const enum root_change changes[] = {REPLACE, REMOVE, APPEAR};
    for (size_t i = 0; i < sizeof(changes) / sizeof(*changes); ++i) {
        atomic_store(&change_usb, changes[i]);
        scan_and_wait(scan);
        assert(atomic_load(&change_usb) == UNCHANGED);
        assert(!strcmp(lv_label_get_text(count), locale_get("update.incomplete")));
        assert(!lv_obj_has_state(scan, LV_STATE_DISABLED));
        scan_and_wait(scan);
        assert(strstr(lv_label_get_text(count), "USB install files  0"));
    }
    assert(!unlink("other/unrelated") && !rmdir("other"));
    assert(!rmdir("usb") && !rename("detached", "usb"));
    assert(!unlink("usb/omega2.bin"));
    assert(!unlink("usb/old.deneb") && !unlink("usb/link.deneb") && !unlink("usb/pipe.deneb"));
    screen_mgr_pop();
    char path[32];
    for (int i = 0; i < 129; i++) {
        if (i == 128)
            assert(count_candidates() == 0);
        snprintf(path, sizeof(path), "usb/%d", i);
        write_fixture(path, "", 0);
    }
    assert(count_candidates() == -1);
    for (int i = 0; i < 129; i++) {
        snprintf(path, sizeof(path), "usb/%d", i);
        assert(!unlink(path));
    }
    assert(!rmdir("usb"));
}

static void write_sparse(const char *name, off_t size, const void *head, size_t head_length, off_t tail)
{
    int fd = open(name, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    assert(fd >= 0 && write(fd, head, head_length) == (ssize_t)head_length && !ftruncate(fd, size));
    if (tail)
        assert(pwrite(fd, "DENEB002", 8, tail) == 8);
    assert(!close(fd));
}

/* The stick stops answering while a stock-sized file is hashed, after the
 * 8-byte trailer read and the header read have succeeded. */
static atomic_bool fail_stock_reads;
ssize_t __real_pread(int fd, void *buffer, size_t length, off_t offset);
ssize_t __wrap_pread(int fd, void *buffer, size_t length, off_t offset)
{
    struct stat st;
    if (atomic_load(&fail_stock_reads) && length > 64 && !fstat(fd, &st) && st.st_size == STOCK_ARCHIVE_SIZE) {
        errno = EIO;
        return -1;
    }
    return __real_pread(fd, buffer, length, offset);
}

static uint32_t crc32_bits(const unsigned char *p, size_t length)
{
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0; i < length; ++i) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = crc >> 1 ^ (crc & 1 ? 0xedb88320U : 0);
    }
    return ~crc;
}

/* Every kind at once must fit above the button, by content alone. The
 * classifier itself has its own fixtures in test_install_file.c. */
static void check_usb_kinds(void)
{
    assert(!mkdir("usb", 0700));
    char deneb[100] = "test";
    memcpy(deneb + sizeof(deneb) - 72, "DENEB002", 8);
    write_fixture("usb/update.deneb", deneb, sizeof(deneb));
    write_sparse("usb/huge.bin", 0x1f30000 + 1, "x", 1, 0x1f30000 + 1 - 72);
    static const unsigned char gzip[] = {0x1f, 0x8b, 0x08};
    /* This target swaps in a synthetic UltiMaker identity: the size and
     * SHA-256 of these 4096 bytes. */
    write_sparse("usb/firmware.img", STOCK_ARCHIVE_SIZE, gzip, sizeof(gzip), 0);

    unsigned char openwrt[96] = {0x27, 0x05, 0x19, 0x56};
    uint32_t crc = crc32_bits(openwrt, 64);
    for (int i = 0; i < 4; ++i)
        openwrt[4 + i] = (unsigned char)(crc >> (24 - 8 * i));
    memcpy(openwrt + 80, "FWx0\0\0\0\0\1\0\0\0\0\0\0\020", 16);
    write_fixture("usb/openwrt.bin", (const char *)openwrt, sizeof(openwrt));

    /* An old package under the new update name. */
    char tar[2048] = "update.sh";
    memcpy(tar + 100, "0000644", 7);
    memcpy(tar + 124, "00000000004", 11);
    tar[156] = '0';
    memcpy(tar + 257, "ustar\00000", 8);
    memset(tar + 148, ' ', 8);
    unsigned sum = 0;
    for (int i = 0; i < 512; ++i)
        sum += (unsigned char)tar[i];
    snprintf(tar + 148, 8, "%06o", sum);
    memcpy(tar + 512, "true", 4);
    write_fixture("usb/Deneb.deneb", tar, sizeof(tar));
    char notes[120];
    memset(notes, 'n', sizeof(notes));
    write_fixture("usb/notes.txt", notes, sizeof(notes));

    screen_mgr_push(&screen_update);
    lv_obj_t *found = label, *scan = scan_button;
    scan_and_wait(scan);
    const char *text = lv_label_get_text(found);
    assert(strstr(text, "USB install files  5"));
    assert(strstr(text, locale_get("update.refused")));
    const char *keys[] = {"update.bad_signature", "update.wrong_board", "update.openwrt", "update.legacy"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i)
        assert(strstr(text, locale_get(keys[i])));
    assert(!strcmp(lv_label_get_text(notice), locale_get("update.stock_warning")));
    assert(lv_color_eq(lv_obj_get_style_text_color(notice, 0), lv_color_hex(UI_COLOR_DANGER)));
    check_update_text();
    assert(!strstr(text, locale_get("update.signed")));
    /* A valid signature is named on its own line, above every refused
     * kind, and the text still fits above the button. */
    int every = 6;
    const enum install_file_kind all[] = {
        INSTALL_FILE_DENEB_SIGNED_VALID, INSTALL_FILE_DENEB_BAD_SIGNATURE, INSTALL_FILE_WRONG_BOARD_OR_LAYOUT,
        INSTALL_FILE_STOCK_ULTIMAKER, INSTALL_FILE_RAW_OPENWRT, INSTALL_FILE_LEGACY_DENEB_PACKAGE,
    };
    for (size_t i = 0; i < sizeof(all) / sizeof(*all); ++i)
        every |= 1 << all[i] << KIND_SHIFT;
    assert(scan_result_valid(every));
    atomic_store(&result, every);
    screen_update.refresh();
    text = lv_label_get_text(found);
    char line[96];
    snprintf(line, sizeof(line), "USB install files  6\n%s\n%s", locale_get("update.signed"),
             locale_get("update.refused"));
    assert(strstr(text, line));
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i)
        assert(strstr(text, locale_get(keys[i])));
    check_update_text();

    /* A read error while the UltiMaker file is hashed makes the whole scan
     * incomplete. It must not drop the warning and report the rest. */
    atomic_store(&fail_stock_reads, true);
    scan_and_wait(scan);
    atomic_store(&fail_stock_reads, false);
    assert(!strcmp(lv_label_get_text(found), locale_get("update.incomplete")));
    assert(!strcmp(lv_label_get_text(notice), locale_get("update.disabled")));

    /* Same size and gzip magic, one changed byte: the digest decides, so
     * the file is unknown and the warning returns to the plain notice. */
    int changed = open("usb/firmware.img", O_WRONLY | O_CLOEXEC);
    assert(changed >= 0 && pwrite(changed, "x", 1, 100) == 1 && !close(changed));
    scan_and_wait(scan);
    text = lv_label_get_text(found);
    assert(strstr(text, "USB install files  4"));
    assert(!strcmp(lv_label_get_text(notice), locale_get("update.disabled")));
    assert(lv_color_eq(lv_obj_get_style_text_color(notice, 0), lv_color_hex(UI_COLOR_WARN)));
    screen_mgr_pop();
    const char *names[] = {"update.deneb", "huge.bin", "firmware.img", "openwrt.bin", "Deneb.deneb", "notes.txt"};
    char path[32];
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        snprintf(path, sizeof(path), "usb/%s", names[i]);
        assert(!unlink(path));
    }
    assert(!rmdir("usb"));
}

static uint64_t generation = 1;
static bool busy, ssh = true, default_password, web_enabled, defaults, controller;
static bool printing, stopping, disconnected;
int backend_manual_action_allowed(void) { return !disconnected; }
int backend_has_active_print_context(void) { return printing; }
int backend_is_stop_print_inflight(void) { return stopping; }
static enum reset_step next_step;
static int fail_at = -1;
static const char *const names[] = {
    [PRINT_FILES] = "card/prints", [PRINT_HISTORY] = "card/history",
    [MATERIAL_CATALOG] = "card/materials", [DENEB_LOGS] = "card/logs"
};

static uint64_t idle_card(void)
{
    return busy ? 0 : generation;
}

static bool simulate(enum reset_step step, uint64_t card)
{
    assert(card && card == generation);
    assert(deneb_background_action_share(DENEB_SETUP_LOCK) < 0);
    assert(deneb_background_action_exclusive(DENEB_SETUP_LOCK) < 0);
    assert(step == next_step++);
    if ((int)step == fail_at)
        return false;
    switch (step) {
    case SSH_OFF: ssh = false; break;
    case PRINTER_DEFAULTS: controller = true; break;
    case PRINT_FILES:
    case PRINT_HISTORY:
    case MATERIAL_CATALOG:
    case DENEB_LOGS: assert(!unlink(names[step])); break;
    case LINUX_DEFAULTS: defaults = true; break;
    case SSH_DEFAULT_PASSWORD: assert(!ssh); default_password = true; break;
    case WEB_DEFAULTS: web_enabled = true; break;
    case REQUIRE_SETUP: assert(!unlink(DENEB_SETUP_DIR "/setup-v1.complete")); break;
    case RESTART: assert(!ssh && controller && defaults && default_password && web_enabled); break;
    }
    return true;
}

static void tap(lv_obj_t *button)
{
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
}

static void attempt_refused(void)
{
    tap(dialog.confirm);
    assert(!dialog.card && dialog.lock < 0 && next_step == SSH_OFF);
    assert(!access(DENEB_SETUP_DIR "/setup-v1.complete", F_OK));
    tap(dialog.cancel);
}

static void button(int value, unsigned elapsed)
{
    const char *text = value == 1 ? "1\n" : value == 0 ? "0\n" : "?\n";
    write_fixture(DENEB_RESET_INPUT, text, 2);
    for (unsigned i = 0; i < elapsed; i += 50) {
        lv_tick_inc(50);
        sample_reset(NULL);
    }
}

static void hold_and_release(void)
{
    button(1, 6050);
    button(0, 50);
}

static void check_button(void)
{
    int depth = screen_mgr_depth();
    hold_and_release(); /* already held at startup */
    button(1, 6000); /* observed for only 5950 ms */
    button(0, 100);
    button(1, 5000);
    button(-1, 50);
    hold_and_release();
    button(1, 5000);
    lv_tick_inc(250);
    hold_and_release();
    assert(screen_mgr_depth() == depth);
    printing = true;
    hold_and_release();
    assert(screen_mgr_depth() == depth);
    printing = false;
    hold_and_release();
    assert(screen_mgr_depth() == depth + 1 && dialog.card && !next_step);
    hold_and_release();
    assert(screen_mgr_depth() == depth + 1 && !next_step);
    tap(dialog.cancel);
    assert(screen_mgr_depth() == depth && !dialog.card);
}

static void check_refusals(void)
{
    screen_mgr_push(&screen_factory_reset);
    lv_obj_t *card = lv_obj_get_child(visible(), 0);
    lv_obj_t *warning = lv_obj_get_child(lv_obj_get_child(card, 0), 0);
    const char *scope = lv_label_get_text(warning);
    assert(strstr(scope, "settings") && strstr(scope, "passwords") && strstr(scope, "SD card"));
    assert(strstr(scope, "print files") && strstr(scope, "print history") &&
           strstr(scope, "material catalog") && strstr(scope, "logs"));
    assert(lv_color_eq(lv_obj_get_style_text_color(warning, 0), lv_color_hex(UI_COLOR_DANGER)));
    lv_obj_update_layout(card);
    assert(!lv_obj_get_scroll_bottom(card) && lv_obj_get_y2(card) < lv_obj_get_y(dialog.status));
    assert(lv_obj_get_y2(dialog.status) < lv_obj_get_y(lv_obj_get_parent(dialog.confirm)));
    assert(lv_obj_has_state(dialog.confirm, LV_STATE_DISABLED));
    attempt_refused();

    static const struct reset_executor fake = {idle_card, simulate};
    executor = &fake;
    check_button();
    screen_mgr_push(&screen_factory_reset);
    stopping = true;
    attempt_refused();
    stopping = false;
    screen_mgr_push(&screen_factory_reset);
    disconnected = true;
    attempt_refused();
    disconnected = false;
    busy = true;
    screen_mgr_push(&screen_factory_reset);
    assert(!dialog.card);
    busy = false;
    attempt_refused();
    screen_mgr_push(&screen_factory_reset);
    busy = true;
    attempt_refused();
    busy = false;
    screen_mgr_push(&screen_factory_reset);
    ++generation;
    attempt_refused();
    screen_mgr_push(&screen_factory_reset);
    lv_tick_inc(30000);
    attempt_refused();
    screen_mgr_push(&screen_factory_reset);
    button(1, 100);
    attempt_refused();
    button(0, 100);
    screen_mgr_push(&screen_factory_reset);
    int upload = deneb_background_action_share(DENEB_SETUP_LOCK);
    assert(upload >= 0);
    attempt_refused();
    screen_mgr_push(&screen_factory_reset);
    assert(!dialog.card);
    assert(!close(upload));
    attempt_refused();
}

static void check_reset_locked(const char *message)
{
    assert(!dialog.card && dialog.lock >= 0);
    assert(lv_obj_has_state(dialog.confirm, LV_STATE_DISABLED));
    assert(lv_obj_has_state(dialog.cancel, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(dialog.status), locale_get(message)));
    int depth = screen_mgr_depth();
    enum reset_step attempted = next_step;
    tap(dialog.confirm);
    tap(dialog.cancel);
    assert(screen_mgr_depth() == depth && next_step == attempted);
    assert(deneb_background_action_share(DENEB_SETUP_LOCK) < 0 && errno == EWOULDBLOCK);
    assert(deneb_background_action_exclusive(DENEB_SETUP_LOCK) < 0 && errno == EWOULDBLOCK);
}

static void simulate_power_cycle(void)
{
    screen_mgr_pop();
    assert(deneb_background_action_share(DENEB_SETUP_LOCK) < 0 && errno == EWOULDBLOCK);
    assert(!close(dialog.lock));
    dialog.lock = -1;
    /* Losing the process is insufficient. Only a fresh /tmp admits work. */
    assert(deneb_background_action_share(DENEB_SETUP_LOCK) < 0 && errno == EBUSY);
    assert(!unlink(DENEB_SETUP_LOCK));
    assert(!deneb_background_action_running(DENEB_SETUP_LOCK));
}

static void check_interrupted_reset(int step)
{
    fail_at = step;
    screen_mgr_push(&screen_factory_reset);
    tap(dialog.confirm);
    assert((int)next_step == step + 1);
    check_reset_locked("reset.incomplete");

    /* Neither another button hold nor rebuilding the prompt may rearm it. */
    screen_mgr_pop();
    int depth = screen_mgr_depth();
    hold_and_release();
    assert(screen_mgr_depth() == depth);
    screen_mgr_push(&screen_factory_reset);
    check_reset_locked("reset.incomplete");
    assert((int)next_step == step + 1);

    /* Only steps strictly before the failed operation took effect. */
    assert(ssh == (step <= SSH_OFF) && controller == (step > PRINTER_DEFAULTS));
    assert(defaults == (step > LINUX_DEFAULTS));
    assert(default_password == (step > SSH_DEFAULT_PASSWORD));
    assert(web_enabled == (step > WEB_DEFAULTS));
    for (int i = PRINT_FILES; i <= DENEB_LOGS; ++i) {
        if (i < step)
            assert(access(names[i], F_OK) < 0 && errno == ENOENT);
        else
            assert(!access(names[i], F_OK));
    }
    if (step > REQUIRE_SETUP)
        assert(access(DENEB_SETUP_DIR "/setup-v1.complete", F_OK) < 0 && errno == ENOENT);
    else
        assert(!access(DENEB_SETUP_DIR "/setup-v1.complete", F_OK));
    simulate_power_cycle();

    /* Restore the synthetic starting state for an independent trial. */
    ssh = true;
    controller = defaults = default_password = web_enabled = false;
    next_step = SSH_OFF;
    for (int i = PRINT_FILES; i <= DENEB_LOGS && i < step; ++i)
        write_fixture(names[i], "test", 4);
    if (step > REQUIRE_SETUP)
        write_fixture(DENEB_SETUP_DIR "/setup-v1.complete", "", 0);
}

void test_image_maintenance(void)
{
    check_release_button();
    write_fixture("update-key.pub", trusted_key, sizeof(trusted_key) - 1);
    check_usb();
    check_usb_kinds();
    assert(!unlink("usign") && !unlink("update-key.pub"));
    write_fixture(DENEB_SETUP_DIR "/setup-v1.complete", "", 0);
    check_refusals();
    assert(!mkdir("card", 0700));
    write_fixture("card/owner", "user", 4);
    for (int i = PRINT_FILES; i <= DENEB_LOGS; i++)
        write_fixture(names[i], "test", 4);

    for (int step = SSH_OFF; step <= RESTART; ++step)
        check_interrupted_reset(step);

    fail_at = -1;
    hold_and_release();
    assert(dialog.card && !next_step && !access(names[PRINT_FILES], F_OK));
    tap(dialog.confirm);
    check_reset_locked("reset.restarting");
    simulate_power_cycle();
    assert(next_step == RESTART + 1);
    for (int i = PRINT_FILES; i <= DENEB_LOGS; i++)
        assert(access(names[i], F_OK) && errno == ENOENT);
    char data[4];
    int owner = open("card/owner", O_RDONLY);
    assert(owner >= 0 && read(owner, data, 4) == 4 && !memcmp(data, "user", 4) && !close(owner));
    assert(!unlink("card/owner") && !rmdir("card") && !unlink(DENEB_RESET_INPUT));
    executor = NULL;
}
