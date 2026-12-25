/* SPDX-License-Identifier: MPL-2.0 */
/* Update notice records and the touchscreen notice screen. */
#undef NDEBUG
#include "app_fonts.h"
#include "backend_comm.h"
#include "command_format.h"
#include "locale.h"
#include "record_file.h"
#include "screen_mgr.h"
#include "screens/screen_notice.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern const screen_ops_t screen_notice, screen_plate;

static printer_state_t state;
static char sent_cmd[64], sent_args[64];
static unsigned sends, pops;
static int send_rc;

const printer_state_t *backend_get_state(void) { return &state; }
/* The service's status arrives only when a test sets it. Expiry uses the
 * real rule; LVGL's clock is the monotonic clock on the target. */
void backend_poll(void) { deneb_status_state_expire(&state, lv_tick_get()); }

int backend_send_command(const char *cmd, const char *args_json)
{
    snprintf(sent_cmd, sizeof(sent_cmd), "%s", cmd);
    snprintf(sent_args, sizeof(sent_args), "%s", args_json);
    sends++;
    return send_rc;
}

void screen_mgr_pop(void) { pops++; }

static void put(int dir, const char *name, const char *text)
{
    int fd = openat(dir, name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    assert(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text) && !close(fd));
}

static int exists(int dir, const char *name)
{
    struct stat st;
    return fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0;
}

static void booted(int dir, const char *version)
{
    char text[128];
    snprintf(text, sizeof(text), "deneb-booted-version 1\nversion=%s\nend=1\n", version);
    put(dir, DENEB_BOOTED_VERSION_NAME, text);
}

static void expect_booted(int dir, const char *version)
{
    char text[DENEB_RECORD_FILE_MAX + 1], value[64];
    assert(deneb_record_file_read(dir, DENEB_BOOTED_VERSION_NAME, text, sizeof(text)) > 0);
    assert(!deneb_record_file_field(text, "version", value, sizeof(value)));
    assert(!strcmp(value, version));
}

/* The image's version file, as image/build.sh writes it. */
static void running(int dir, const char *version)
{
    char text[128];
    snprintf(text, sizeof(text), "%s\n", version);
    put(dir, DENEB_IMAGE_VERSION_NAME, text);
}

static int check(int dir, const char *version, deneb_update_notice_t *n)
{
    running(dir, version);
    return deneb_update_notice_check(dir, n);
}

static int notice_for(int dir, const char *version, deneb_update_notice_t *n)
{
    running(dir, version);
    return deneb_update_notice_read(dir, n);
}

static void test_update_records(int dir)
{
    deneb_update_notice_t n;

    /* First start after installation or factory reset: silent. */
    memset(&n, 0x5a, sizeof(n));
    assert(check(dir, "1.0.0", &n) == 0);
    expect_booted(dir, "1.0.0");
    assert(!exists(dir, DENEB_UPDATE_NOTICE_NAME));
    assert(check(dir, "1.0.0", &n) == 0);

    /* A newer image shows one notice naming both versions. */
    assert(check(dir, "1.1.0", &n) == 1);
    assert(!strcmp(n.version, "1.1.0") && !strcmp(n.previous, "1.0.0"));
    expect_booted(dir, "1.1.0");
    /* A touchscreen respawn before dismissal shows it again. */
    memset(&n, 0, sizeof(n));
    assert(check(dir, "1.1.0", &n) == 1);
    assert(!strcmp(n.version, "1.1.0") && !strcmp(n.previous, "1.0.0"));
    assert(notice_for(dir, "1.1.0", NULL) == 1);
    assert(notice_for(dir, "1.0.0", NULL) == 0);
    /* Without the image's version file nothing is shown or recorded. */
    assert(!unlinkat(dir, DENEB_IMAGE_VERSION_NAME, 0));
    assert(deneb_update_notice_read(dir, &n) == 0);
    assert(deneb_update_notice_check(dir, &n) == 0);
    assert(exists(dir, DENEB_UPDATE_NOTICE_NAME));
    expect_booted(dir, "1.1.0");

    /* Dismissal removes it for good. */
    assert(!deneb_update_notice_dismiss(dir) && !exists(dir, DENEB_UPDATE_NOTICE_NAME));
    assert(!deneb_update_notice_dismiss(dir));
    assert(check(dir, "1.1.0", &n) == 0);
    assert(notice_for(dir, "1.1.0", &n) == 0);

    /* Factory reset wipes both files: the next start is a first start. */
    assert(!unlinkat(dir, DENEB_BOOTED_VERSION_NAME, 0));
    assert(check(dir, "1.2.0", &n) == 0);
    expect_booted(dir, "1.2.0");

    /* A torn or corrupt version record is replaced without a notice. */
    put(dir, DENEB_BOOTED_VERSION_NAME, "deneb-booted-version 1\nversion=0.9.0\n");
    assert(check(dir, "1.2.0", &n) == 0);
    expect_booted(dir, "1.2.0");
    put(dir, DENEB_BOOTED_VERSION_NAME, "garbage\nversion=0.9.0\nend=1\n");
    assert(check(dir, "1.2.0", &n) == 0);
    put(dir, DENEB_BOOTED_VERSION_NAME, "deneb-booted-version 1\nversion=\nend=1\n");
    assert(check(dir, "1.2.0", &n) == 0);
    put(dir, DENEB_BOOTED_VERSION_NAME, "deneb-booted-version 1\nversion=0.9");
    assert(check(dir, "1.2.0", &n) == 0);
    expect_booted(dir, "1.2.0");
    assert(!exists(dir, DENEB_UPDATE_NOTICE_NAME));

    /* Staging files are never read, and removed. */
    put(dir, "." DENEB_BOOTED_VERSION_NAME ".tmp",
        "deneb-booted-version 1\nversion=0.1.0\nend=1\n");
    put(dir, "." DENEB_UPDATE_NOTICE_NAME ".tmp",
        "deneb-update-notice 1\nversion=1.2.0\nprevious=0.1.0\nend=1\n");
    assert(check(dir, "1.2.0", &n) == 0);
    assert(!exists(dir, "." DENEB_BOOTED_VERSION_NAME ".tmp"));
    assert(!exists(dir, "." DENEB_UPDATE_NOTICE_NAME ".tmp"));

    /* A notice for another version is stale: removed, never shown. */
    put(dir, DENEB_UPDATE_NOTICE_NAME,
        "deneb-update-notice 1\nversion=1.1.0\nprevious=1.0.0\nend=1\n");
    assert(notice_for(dir, "1.2.0", &n) == 0);
    assert(check(dir, "1.2.0", &n) == 0);
    assert(!exists(dir, DENEB_UPDATE_NOTICE_NAME));

    /* A crash after the notice but before the version record repeats the
     * step with the same result. */
    put(dir, DENEB_UPDATE_NOTICE_NAME,
        "deneb-update-notice 1\nversion=1.3.0\nprevious=1.2.0\nend=1\n");
    assert(check(dir, "1.3.0", &n) == 1);
    assert(!strcmp(n.version, "1.3.0") && !strcmp(n.previous, "1.2.0"));
    expect_booted(dir, "1.3.0");

    /* An undismissed notice gives way to the next update's notice. */
    assert(check(dir, "1.4.0", &n) == 1);
    assert(!strcmp(n.version, "1.4.0") && !strcmp(n.previous, "1.3.0"));
    assert(!deneb_update_notice_dismiss(dir));

    /* An invalid version file or an unreadable directory changes nothing. */
    static const char *const invalid[] = {
        "", "\n", "1.5.0", "1.5.0\n\n", "1.5 0\n", "1.5.0/\n", "1.5.0\r\n",
        "1234567890123456789012345678901234567890123456789012345678901234\n",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        put(dir, DENEB_IMAGE_VERSION_NAME, invalid[i]);
        assert(deneb_update_notice_check(dir, &n) == 0);
        assert(deneb_update_notice_read(dir, &n) == 0);
    }
    int fd = openat(dir, DENEB_IMAGE_VERSION_NAME, O_WRONLY | O_TRUNC | O_CLOEXEC);
    assert(fd >= 0 && write(fd, "1.5\0.0\n", 7) == 7 && !close(fd));
    assert(deneb_update_notice_check(dir, &n) == 0);
    char version[64];
    /* The longest accepted version fills the buffer. */
    put(dir, DENEB_IMAGE_VERSION_NAME,
        "123456789012345678901234567890123456789012345678901234567890123\n");
    assert(deneb_update_notice_version(dir, version) == 1 && strlen(version) == 63);
    assert(!unlinkat(dir, DENEB_IMAGE_VERSION_NAME, 0));
    put(dir, "other-version", "1.5.0\n");
    assert(!symlinkat("other-version", dir, DENEB_IMAGE_VERSION_NAME));
    assert(deneb_update_notice_version(dir, version) == -2 && !version[0]);
    assert(deneb_update_notice_check(dir, &n) == 0);
    assert(!unlinkat(dir, "other-version", 0));
    assert(!unlinkat(dir, DENEB_IMAGE_VERSION_NAME, 0));
    assert(!mkdirat(dir, DENEB_IMAGE_VERSION_NAME, 0700));
    assert(deneb_update_notice_check(dir, &n) == 0);
    assert(!unlinkat(dir, DENEB_IMAGE_VERSION_NAME, AT_REMOVEDIR));
    running(dir, "9.9.9");
    assert(deneb_update_notice_check(-1, &n) == -1);
    expect_booted(dir, "1.4.0");
    assert(!exists(dir, DENEB_UPDATE_NOTICE_NAME));
}

static lv_obj_t *dismiss_button(lv_obj_t *page)
{
    lv_obj_t *card = lv_obj_get_child(page, 0);
    return lv_obj_get_child(card, -1);
}

static const char *body_text(lv_obj_t *page, int index)
{
    lv_obj_t *body = lv_obj_get_child(lv_obj_get_child(page, 0), 1);
    return lv_label_get_text(lv_obj_get_child(body, index));
}

static void test_interrupted_screen(void)
{
    deneb_print_record_t record = {
        .uuid = "job-1", .file = "Bracket.gcode", .source = "usb", .started_at = 1000,
        .updated_at = 1500, .progress_tenths = 423, .elapsed = 500, .time_total = 1200,
        .history_saved = 1,
    };
    int cwd = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(cwd >= 0 && !deneb_print_record_save(cwd, DENEB_PRINT_RECORD_INTERRUPTED, &record));
    assert(!close(cwd));
    assert(!notice_screen_pending());
    state.print_interrupted = true;
    state.print_interrupted_known = true;
    assert(!notice_screen_pending()); /* Only with a live service. */
    state.connected = true;
    assert(notice_screen_pending());

    lv_obj_t *page = screen_notice.create();
    assert(screen_notice.name && !strcmp(screen_notice.name, "notice.title"));
    assert(!screen_notice.show_back);
    assert(!strcmp(body_text(page, 0), "Bracket.gcode"));
    assert(strstr(body_text(page, 1), "42%"));
    assert(!strcmp(body_text(page, 2), locale_get("notice.interrupted_body")));

    /* A refused dismissal keeps the screen while the flag stays set. */
    send_rc = -1;
    lv_obj_send_event(dismiss_button(page), LV_EVENT_CLICKED, NULL);
    assert(sends == 1 && pops == 0);
    /* Only the dismissal verb is sent: never resume, motion or heat. */
    assert(!strcmp(sent_cmd, DENEB_COMMAND_VERB_DISMISS_NOTICE) && !strcmp(sent_args, "{}"));

    send_rc = 0;
    lv_obj_send_event(dismiss_button(page), LV_EVENT_CLICKED, NULL);
    assert(sends == 2 && pops == 1);
    assert(!strcmp(sent_cmd, DENEB_COMMAND_VERB_DISMISS_NOTICE) && !strcmp(sent_args, "{}"));
    screen_notice.destroy();
    lv_obj_delete(page);
    /* The next status frame can trail the reply: do not reopen meanwhile. */
    assert(!notice_screen_pending());
    state.print_interrupted = false;
    assert(!notice_screen_pending());
    /* A later notice opens again. */
    state.print_interrupted = true;
    assert(notice_screen_pending());

    /* A failed tap cannot dismiss the notice while the link is down or
     * the service is still reading the card after reconnecting. */
    page = screen_notice.create();
    assert(!notice_screen_close_if_cleared());
    send_rc = -1;
    state.connected = false;
    state.print_interrupted = false;
    assert(!notice_screen_close_if_cleared());
    lv_obj_send_event(dismiss_button(page), LV_EVENT_CLICKED, NULL);
    assert(sends == 3 && pops == 1);
    state.print_interrupted_known = false;
    state.connected = true;
    assert(!notice_screen_close_if_cleared());
    lv_obj_send_event(dismiss_button(page), LV_EVENT_CLICKED, NULL);
    assert(sends == 4 && pops == 1);
    /* A confirmed clear closes the notice without another command. */
    state.print_interrupted_known = true;
    assert(notice_screen_close_if_cleared());
    assert(sends == 4 && pops == 2);
    screen_notice.destroy();
    lv_obj_delete(page);

    /* Without readable details the screen still informs. */
    assert(!unlink(DENEB_PRINT_RECORD_INTERRUPTED));
    state.print_interrupted = true;
    page = screen_notice.create();
    assert(!strcmp(body_text(page, 0), locale_get("notice.interrupted_body")));
    screen_notice.destroy();
    lv_obj_delete(page);
    state.print_interrupted = false;
}

/* The print service names each time that it turned unused heaters off. */
static void test_heat_off_screen(void)
{
    sends = pops = 0;
    assert(!notice_screen_pending());
    state.heat_off_id = 1000;
    state.connected = false;
    assert(!notice_screen_pending());
    state.connected = true;
    assert(notice_screen_pending());
    lv_obj_t *page = screen_notice.create();
    assert(!strcmp(body_text(page, 0), locale_get("notice.heat_off_body")));
    state.connected = false;
    assert(!notice_screen_close_if_cleared());
    state.connected = true;
    assert(!notice_screen_close_if_cleared());

    /* Dismissal stays on this panel. The service still reports the ID. */
    lv_obj_send_event(dismiss_button(page), LV_EVENT_CLICKED, NULL);
    assert(pops == 1 && sends == 0 && !notice_screen_pending());
    screen_notice.destroy();
    lv_obj_delete(page);

    /* A material change in a pause: the plate stays warm. */
    state.heat_off_id = 1500;
    state.is_paused = true;
    page = screen_notice.create();
    assert(!strcmp(body_text(page, 0), locale_get("notice.heat_off_paused")));
    screen_notice.destroy();
    lv_obj_delete(page);
    state.is_paused = false;

    /* The next time opens again. Heating again closes it without a tap. */
    state.heat_off_id = 0;
    assert(!notice_screen_pending());
    state.heat_off_id = 2000;
    assert(notice_screen_pending());
    page = screen_notice.create();
    state.heat_off_id = 0;
    assert(notice_screen_close_if_cleared() && pops == 2 && !notice_screen_pending());
    screen_notice.destroy();
    lv_obj_delete(page);

    /* An interrupted print comes first and does not swallow this one. */
    state.heat_off_id = 3000;
    state.print_interrupted = state.print_interrupted_known = true;
    page = screen_notice.create();
    assert(!strcmp(body_text(page, 0), locale_get("notice.interrupted_body")));
    lv_obj_send_event(dismiss_button(page), LV_EVENT_CLICKED, NULL);
    screen_notice.destroy();
    lv_obj_delete(page);
    state.print_interrupted = false;
    assert(sends == 1 && notice_screen_pending());
    state.heat_off_id = 0;
}

static void test_update_screen(int dir)
{
    sends = pops = 0;
    /* The running version comes from the image's version file. */
    running(dir, "0.0.0-test+0123456789ab");
    booted(dir, "0.0.1-old");
    notice_screen_check_update();
    assert(notice_screen_pending());
    lv_obj_t *page = screen_notice.create();
    char expected[256];
    locale_format_ss(expected, sizeof(expected), "notice.updated_fmt", "0.0.0-test+0123456789ab", "0.0.1-old");
    assert(!strcmp(body_text(page, 0), expected));
    lv_obj_send_event(dismiss_button(page), LV_EVENT_CLICKED, NULL);
    assert(pops == 1 && sends == 0); /* Nothing goes to the print service. */
    assert(!exists(dir, DENEB_UPDATE_NOTICE_NAME) && !notice_screen_pending());
    screen_notice.destroy();
    lv_obj_delete(page);
    /* The next touchscreen start shows nothing. */
    notice_screen_check_update();
    assert(!notice_screen_pending());
    expect_booted(dir, "0.0.0-test+0123456789ab");

    running(dir, "1.0.0");
    notice_screen_check_update();
    page = screen_notice.create();
    assert(!notice_screen_close_if_cleared());
    assert(!rename(DENEB_UPDATE_NOTICE_DIR, "offline"));
    assert(!notice_screen_close_if_cleared());
    assert(!rename("offline", DENEB_UPDATE_NOTICE_DIR));
    assert(!deneb_update_notice_dismiss(dir)); /* Same operation as the API. */
    assert(notice_screen_close_if_cleared() && !notice_screen_pending());
    assert(pops == 2 && sends == 0);
    screen_notice.destroy();
    lv_obj_delete(page);
}

static unsigned pushed;
void screen_mgr_push(const screen_ops_t *screen)
{
    assert(screen == &screen_plate);
    pushed++;
}

static void test_plate(void)
{
    state = (printer_state_t){.connected = true, .plate_id = UINT64_MAX,
                              .bed_temp_cur = 60, .nozzle_temp_cur = 37};
    sends = pops = 0;
    assert(!plate_screen_poll("install.updating"));
    assert(plate_screen_poll("app.name") && pushed == 1);
    lv_obj_t *page = screen_plate.create();
    lv_obj_t *card = lv_obj_get_child(page, 0);
    lv_obj_t *btn = lv_obj_get_child(card, -1);
    lv_obj_t *msg = lv_obj_get_child(card, 1);
    assert(screen_plate.show_back && lv_obj_has_state(btn, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(msg), locale_get("plate.cool")));
    state.bed_temp_cur = 35;
    state.nozzle_temp_missing = true;
    screen_plate.refresh();
    assert(lv_obj_has_state(btn, LV_STATE_DISABLED));
    state.nozzle_temp_missing = false;
    state.nozzle_temp_set = 100;
    screen_plate.refresh();
    assert(lv_obj_has_state(btn, LV_STATE_DISABLED));
    state.nozzle_temp_set = 0;
    screen_plate.refresh();
    assert(!lv_obj_has_state(btn, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(msg), locale_get("plate.inspect")));
    /* A service that has just started still ends the moves of the last job.
     * It would refuse, also on a tap before the next refresh. */
    strcpy(state.current_req, DENEB_PRINT_REQ_STARTING);
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
    assert(!sends && lv_obj_has_state(btn, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(msg), locale_get("status.wait")));
    state.nozzle_temp_cur = 180;
    screen_plate.refresh();
    assert(!strcmp(lv_label_get_text(msg), locale_get("plate.cool")));
    state.nozzle_temp_cur = 37;
    strcpy(state.current_req, DENEB_PRINT_REQ_IDLE);
    screen_plate.refresh();
    assert(!lv_obj_has_state(btn, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(msg), locale_get("plate.inspect")));
    /* A new service, heater target or loss of status between refresh and tap. */
    state.connected = false;
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
    state.connected = true;
    state.plate_id--;
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
    assert(!sends && plate_screen_poll("plate.title") && pops == 1);
    lv_obj_delete(page);

    assert(plate_screen_poll("app.name") && pushed == 2);
    /* Back defers the question. Entering Status offers it again. */
    assert(!plate_screen_poll("app.name"));
    assert(plate_screen_poll("menu.status") && pushed == 3);
    page = screen_plate.create();
    btn = dismiss_button(page);
    assert(!lv_obj_has_state(btn, LV_STATE_DISABLED));
    /* The tap is handled at the expiry boundary, before the main loop
     * polls: nothing is sent until fresh readings arrive. */
    state.last_update_ms = lv_tick_get();
    lv_tick_inc(DENEB_STATUS_STALE_MS);
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
    assert(!sends && pops == 1 && !state.connected);
    assert(lv_obj_has_state(btn, LV_STATE_DISABLED));
    msg = lv_obj_get_child(lv_obj_get_child(page, 0), 1);
    assert(!strcmp(lv_label_get_text(msg), locale_get("status.wait")));
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
    assert(!sends && !plate_screen_poll("plate.title") && pops == 1);
    state.connected = true;
    state.last_update_ms = lv_tick_get();
    screen_plate.refresh();
    assert(!lv_obj_has_state(btn, LV_STATE_DISABLED));
    send_rc = -1;
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
    assert(sends == 1 && pops == 1);
    assert(!strcmp(sent_cmd, "PLATE_CLEAR") && !strcmp(sent_args, "{\"id\":\"18446744073709551614\"}"));
    send_rc = 0;
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
    assert(sends == 2 && pops == 2);
    lv_obj_delete(page);
    assert(!plate_screen_poll("menu.print")); /* Trailing status frame. */
    state.plate_id = 0;
    assert(!plate_screen_poll("menu.status"));
    state.plate_id = 9;
    assert(plate_screen_poll("print_conflict.title"));
}

int main(void)
{
    char tmp[] = "notice-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp) && !mkdir(DENEB_UPDATE_NOTICE_DIR, 0700));
    int dir = open(DENEB_UPDATE_NOTICE_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(dir >= 0);
    test_update_records(dir);
    assert(!unlinkat(dir, DENEB_BOOTED_VERSION_NAME, 0));

    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    assert(lv_display_create(320, 240));
    test_interrupted_screen();
    test_heat_off_screen();
    test_update_screen(dir);
    test_plate();

    assert(!unlinkat(dir, DENEB_BOOTED_VERSION_NAME, 0) && !unlinkat(dir, DENEB_IMAGE_VERSION_NAME, 0));
    assert(!close(dir));
    assert(!rmdir(DENEB_UPDATE_NOTICE_DIR) && !chdir("..") && !rmdir(tmp));
    puts("notice tests passed");
    return 0;
}
