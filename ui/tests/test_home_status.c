/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "../src/screens/screen_home.c"
#include "drivers/fb_driver.h"
#include "background_action.h"
#include "printer_identity.h"
#include "sd_card_prompt.h"
#include "../src/screens/screen_image_reset.h"
#include "../src/screens/screen_setup.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

const screen_ops_t screen_status, screen_print, screen_maintenance, screen_material;
const screen_ops_t screen_temp, screen_settings, screen_jog, screen_language;
static lv_obj_t *blank(void) { return lv_obj_create(lv_screen_active()); }
const screen_ops_t screen_network = { .name = "settings.network", .create = blank };

/* The setup captures show a simulated card. Inspecting or preparing real
 * media, starting the wizard or saving its marker fails the test. */
extern const screen_ops_t screen_setup_welcome_example, screen_setup_ready_example;
extern const screen_ops_t screen_setup_card_example, screen_replace_card_example;
extern const screen_ops_t screen_setup_network_example, screen_setup_unsaved_example;
static _Noreturn void forbidden(const char *call)
{
    fprintf(stderr, "setup example called %s\n", call);
    abort();
}
deneb_sd_state_t deneb_sd_prepare(void) { forbidden(__func__); }
deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *out, bool check_empty)
{
    (void)out;
    (void)check_empty;
    forbidden(__func__);
}
bool deneb_sd_format_supported(void) { forbidden(__func__); }
uint64_t deneb_sd_replacement_choices(uint64_t *reformat) { (void)reformat; forbidden(__func__); }
uint64_t deneb_sd_offer_replacement(void) { forbidden(__func__); }
deneb_sd_state_t deneb_sd_accept_replacement(uint64_t token) { (void)token; forbidden(__func__); }
void sd_format_replacement(uint64_t replacement, const screen_ops_t *origin)
{
    (void)replacement;
    (void)origin;
    forbidden(__func__);
}
void deneb_reset_button_init(void) { forbidden(__func__); }
int deneb_background_action_share(const char *lock_path) { (void)lock_path; forbidden(__func__); }

static bool shows(lv_obj_t *obj, const char *text)
{
    if (lv_obj_check_type(obj, &lv_label_class) && !strcmp(lv_label_get_text(obj), text))
        return true;
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i)
        if (shows(lv_obj_get_child(obj, i), text))
            return true;
    return false;
}

static const char *hostname = "deneb";
static const char *friendly;
static unsigned lookups;
void deneb_printer_identity_hostname(char *out, size_t size)
{
    snprintf(out, size, "%s", hostname);
}

void deneb_printer_identity_friendly_name(char *out, size_t size)
{
    ++lookups;
    snprintf(out, size, "%s", friendly ? friendly : hostname);
}

static void frame(void)
{
    lv_tick_inc(510);
    lv_timer_handler();
    fb_driver_present();
}

static void expect_link(bool online)
{
    frame();
    const char *key = online ? "digital_factory.status_connected" : "home.no_link";
    assert(!strcmp(lv_label_get_text(cloud), locale_get(key)));
}

int main(void)
{
    char dir[] = "./home-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    lv_init();
    deneb_fonts_init();
    assert(!fb_driver_init() && !locale_init("en"));
    screen_mgr_init();
    screen_mgr_push(&screen_home);
    expect_link(false);
    assert(!strcmp(lv_label_get_text(printer), "deneb") && lookups == 1);
    lv_obj_send_event(lv_obj_get_parent(printer), LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "settings.network"));
    hostname = "new-host";
    frame();
    assert(lookups == 1); /* Covered menus do no work. */
    screen_mgr_pop();
    assert(!strcmp(lv_label_get_text(printer), hostname) && lookups == 2);
    friendly = "West studio";
    int config = open(DENEB_PRINTER_NAME_CONFIG, O_WRONLY | O_CREAT, 0600);
    assert(config >= 0 && !close(config));
    frame();
    assert(!strcmp(lv_label_get_text(printer), friendly) && lookups == 3);

    int report = open(DF_STATUS_FILE, O_WRONLY | O_CREAT, 0600);
    assert(report >= 0 && dprintf(report, "state=connected\n") > 0);
    expect_link(false); /* A stale report is insufficient. */
    assert(!flock(report, LOCK_EX | LOCK_NB));
    expect_link(true);
    assert(!fchmod(report, 0666));
    expect_link(false);
    assert(!fchmod(report, 0600));
    expect_link(true);
    lv_obj_send_event(lv_obj_get_parent(cloud), LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "settings.digital_factory"));
    assert(!close(report));
    screen_mgr_pop();
    expect_link(false);

    report = open(DF_STATUS_FILE, O_WRONLY | O_TRUNC);
    assert(report >= 0 && dprintf(report, "state=enter_pin pin=4321\n") > 0);
    assert(!flock(report, LOCK_EX | LOCK_NB));
    expect_link(false);
    assert(!close(report) && !unlink(DF_STATUS_FILE));
    assert(!symlink(DENEB_PRINTER_NAME_CONFIG, DF_STATUS_FILE));
    expect_link(false);
    assert(!unlink(DF_STATUS_FILE));
    assert(!mkfifo(DF_STATUS_FILE, 0600));
    expect_link(false);
    assert(!unlink(DF_STATUS_FILE) && lookups == 3);

    friendly = "A very long printer name that must not overlap Digital Factory";
    assert(!unlink(DENEB_PRINTER_NAME_CONFIG));
    frame();
    lv_area_t left, right;
    lv_obj_get_coords(printer, &left);
    lv_obj_get_coords(cloud, &right);
    assert(left.x1 >= 0 && left.x2 < right.x1 && right.x2 < 320);
    assert(left.y1 >= 52 && left.y2 < 76);

    /* Installed catalog captures stay synthetic on initial draw and reveal. */
    unsigned before = lookups;
    report = open(DF_STATUS_FILE, O_WRONLY | O_CREAT, 0600);
    assert(report >= 0 && dprintf(report, "state=connected\n") > 0);
    assert(!flock(report, LOCK_EX | LOCK_NB));
    screen_mgr_replace(&screen_home_example);
    expect_link(false);
    assert(!strcmp(lv_label_get_text(printer), "Studio west"));
    screen_mgr_push(&screen_network);
    screen_mgr_pop();
    expect_link(false);
    assert(!strcmp(lv_label_get_text(printer), "Studio west") && lookups == before);
    assert(!close(report) && !unlink(DF_STATUS_FILE));

    /* The ready card capture shows the ready prompt and no card choice. */
    screen_mgr_replace(&screen_setup_ready_example);
    frame();
    assert(shows(lv_screen_active(), locale_get("setup.card")));
    assert(shows(lv_screen_active(), locale_get("setup.card_ready")));
    assert(!shows(lv_screen_active(), locale_get("storage.use")));
    assert(!shows(lv_screen_active(), locale_get("admin.format")));
    const screen_ops_t *setup[] = {
        &screen_setup_welcome_example, &screen_setup_card_example,
        &screen_replace_card_example, &screen_setup_network_example,
        &screen_setup_unsaved_example,
    };
    for (size_t i = 0; i < sizeof(setup) / sizeof(setup[0]); ++i) {
        screen_mgr_replace(setup[i]);
        frame();
    }
    assert(!deneb_setup_active());

    fb_driver_deinit();
    lv_deinit();
    assert(!chdir("..") && !rmdir(dir));
    return 0;
}
