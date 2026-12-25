/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "admin_settings.h"
#include "background_action.h"
#include "drivers/fb_driver.h"
#include "locale.h"
#include "screen_mgr.h"
#include "wifi_setup.h"
#include <arpa/inet.h>
#include <assert.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern const screen_ops_t screen_network;
void screen_network_set_catalog_placeholder_mode(int enabled);
extern const screen_ops_t screen_wifi_time_sync_example, screen_eth_time_sync_example;
static bool idle = true, stopping, setup_ready;
static pthread_t ui_thread;
static const char *shown_ssid = "Test ' station";
static unsigned uci_reads;
static const char *radio_off = "1", *station_off = "1"; /* A powered-off station is still saved. */
static const char *wire = "", *unseen = "";
static bool fail; /* The next answer about the address stays out. */

int backend_manual_action_allowed(void) { return idle; }
int backend_is_stop_print_inflight(void) { return stopping; }
bool deneb_setup_ready(void) { return setup_ready; }

int __real_deneb_wifi_client(const char *ssid, const char *password, bool sae);
int __wrap_deneb_wifi_client(const char *ssid, const char *password, bool sae)
{
    if (password) assert(!pthread_equal(ui_thread, pthread_self()));
    return __real_deneb_wifi_client(ssid, password, sae);
}

int __wrap_system(const char *cmd) { (void)cmd; abort(); }
void __wrap_net_read_command(char *buf, size_t size, const char *cmd)
{
    uci_reads++;
    assert(!strstr(cmd, "sta.key"));
    const char *value = "";
    if (strstr(cmd, "sta.ssid") && access("committed-mode", F_OK)) value = shown_ssid;
    if (strstr(cmd, "radio0.disabled")) value = radio_off;
    if (strstr(cmd, "sta.disabled")) value = station_off;
    if (strstr(cmd, "addr show eth0")) {
        value = fail ? "" : wire;
        fail = false;
    }
    snprintf(buf, size, "%s", value);
}

/* Loopback, a port with an address that the page does not know, if any, and the
 * wire between two more addresses. */
int __wrap_getifaddrs(struct ifaddrs **all)
{
    static struct sockaddr_in address[5] = {
        { .sin_family = AF_INET }, { .sin_family = AF_INET }, { .sin_family = AF_INET }, { .sin_family = AF_INET },
        { .sin_family = AF_INET }
    };
    static struct ifaddrs list[5] = {
        { .ifa_next = &list[1], .ifa_name = "lo", .ifa_addr = (struct sockaddr *)&address[0] },
        { .ifa_name = "wlan0" },
        { .ifa_next = &list[3], .ifa_name = "eth0", .ifa_addr = (struct sockaddr *)&address[1] },
        { .ifa_next = &list[4], .ifa_name = "eth0", .ifa_addr = (struct sockaddr *)&address[2] },
        { .ifa_name = "eth0", .ifa_addr = (struct sockaddr *)&address[3] },
    };
    address[0].sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address[1].sin_addr.s_addr = htonl(0xc6336407); /* 198.51.100.7 */
    address[3].sin_addr.s_addr = htonl(0xc6336408);
    list[1].ifa_addr = *unseen ? (struct sockaddr *)&address[4] : NULL;
    assert(!*unseen || inet_pton(AF_INET, unseen, &address[4].sin_addr) == 1);
    list[1].ifa_next = *wire ? &list[2] : NULL;
    assert(!*wire || inet_pton(AF_INET, wire, &address[2].sin_addr) == 1);
    *all = list;
    return 0;
}
void __wrap_freeifaddrs(struct ifaddrs *all) { assert(all); }

static void write_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "w");
    assert(file && fputs(text, file) >= 0 && !fclose(file));
}

static lv_obj_t *label(lv_obj_t *obj, const char *text)
{
    if (lv_obj_is_hidden(obj)) return NULL;
    if (lv_obj_check_type(obj, &lv_label_class) && !strcmp(lv_label_get_text(obj), text))
        return obj;
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); i++) {
        lv_obj_t *found = label(lv_obj_get_child(obj, i), text);
        if (found) return found;
    }
    return NULL;
}

static void press(lv_obj_t *root, const char *caption)
{
    lv_obj_t *text = label(root, caption);
    assert(text);
    lv_obj_t *btn = lv_obj_get_parent(text);
    assert(lv_obj_check_type(btn, &lv_button_class) && !lv_obj_is_disabled(btn));
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
}

static void click(const char *key)
{
    press(lv_screen_active(), locale_get(key));
}

static void await_result(const char *key)
{
    const char *done = locale_get(key);
    for (int i = 0; i < 100 && !label(lv_screen_active(), done); i++) {
        usleep(10000);
        lv_tick_inc(210);
        lv_timer_handler();
    }
    assert(label(lv_screen_active(), done));
}

static void wait_ms(int ms)
{
    for (; ms > 0; ms -= 100) {
        lv_tick_inc(100);
        lv_timer_handler();
    }
}

/* The address comes a few seconds after the change, and a lost one goes. When
 * an address is missing, also one that is a part of another, the page asks
 * again at each look. Without a change it asks nothing, and after 20 seconds
 * it no longer looks. */
static void check_followed(void)
{
    const char *none = locale_get("network.not_connected");
    wire = "192.0.2.9";
    assert(label(lv_screen_active(), none));
    wait_ms(2500);
    assert(label(lv_screen_active(), "192.0.2.9 (DHCP)"));
    unsigned reads = uci_reads;
    wait_ms(4000);
    assert(uci_reads == reads);
    wire = "192.0.2.10";
    fail = true;
    wait_ms(2000);
    assert(label(lv_screen_active(), none) && !fail);
    wait_ms(2000);
    assert(label(lv_screen_active(), "192.0.2.10 (DHCP)"));
    static const char *const parts[] = { "192.0.2.1", "92.0.2.10" };
    for (int i = 0; i < 2; i++) {
        unseen = parts[i];
        wait_ms(2000);
        reads = uci_reads;
        wait_ms(2000);
        assert(uci_reads > reads);
    }
    unseen = "";
    wire = "";
    wait_ms(2000);
    assert(label(lv_screen_active(), none));
    wait_ms(10000);
    wire = "192.0.2.9";
    wait_ms(10000);
    assert(label(lv_screen_active(), none));
}

/* The fixture UCI accepts only these two synthetic values. Drive the
 * actual keys, including spaces, a quote and a shift on each keyboard. */
static void tap(const char *text)
{
    press(lv_layer_top(), text);
}

static void enter_name(void)
{
    click("network.setup_wifi");
    assert(label(lv_layer_top(), "SSID"));
    tap(LV_SYMBOL_UP);
    tap("T");
    tap(LV_SYMBOL_UP);
    tap("e"); tap("s"); tap("t"); tap("");
    tap("#+="); tap("'"); tap("ABC"); tap("");
    tap("s"); tap("t"); tap("a"); tap("t"); tap("i"); tap("o"); tap("n");
    tap(LV_SYMBOL_OK);
    assert(label(lv_layer_top(), locale_get("network.password")));
}

static void review_wifi(void)
{
    enter_name();
    tap(LV_SYMBOL_UP);
    tap("S");
    tap(LV_SYMBOL_UP);
    tap("y"); tap("n"); tap("t"); tap("h"); tap("e"); tap("t"); tap("i"); tap("c");
    tap(""); tap("k"); tap("e"); tap("y");
    assert(label(lv_layer_top(), "*************"));
    tap(LV_SYMBOL_OK);
    assert(label(lv_layer_top(), "Test ' station"));
    assert(label(lv_layer_top(), locale_get("network.replace_wifi")));
    assert(!label(lv_layer_top(), "Synthetic key"));
    assert(!label(lv_screen_active(), "Synthetic key"));
}

static void saved_mode(const char *expected)
{
    FILE *mode = fopen("committed-mode", "r");
    char result[16];
    assert(mode && fgets(result, sizeof(result), mode) && !strcmp(result, expected) && !fclose(mode));
}

static lv_obj_t *notice_create(void)
{
    return lv_obj_create(lv_screen_active());
}

/* The longest name must leave the replacement warning and both
 * localized choices readable on the 320x240 panel. */
static void check_languages(const char *locales)
{
    const char *langs[] = {"de", "fr", "nl", "zh-Hans", "en-1337", "en-pirate", "en"};
    int dir = open(".", O_DIRECTORY | O_RDONLY);
    assert(dir >= 0);
    for (size_t i = 0; i < sizeof(langs) / sizeof(*langs); i++) {
        assert(!chdir(locales) && !locale_set(langs[i]) && !fchdir(dir));
        assert(!strcmp(langs[i], "en") || strcmp(locale_get("network.setup_wifi"), "Set up Wi-Fi"));
        screen_mgr_replace(&screen_network);
        lv_obj_update_layout(lv_screen_active());
        lv_obj_t *host = label(lv_screen_active(), locale_get("network.hostname_label"));
        assert(host);
        lv_obj_t *row = lv_obj_get_parent(host);
        lv_obj_t *value = lv_obj_get_child(row, -1);
        assert(lv_obj_get_x2(host) < lv_obj_get_x(value));
        assert(lv_obj_get_x2(value) <= lv_obj_get_content_width(row));
        click("network.setup_wifi");
        tap(LV_SYMBOL_UP);
        for (int j = 0; j < 32; j++) tap("W");
        tap(LV_SYMBOL_OK);
        lv_obj_t *top = lv_layer_top();
        lv_refr_now(NULL);
        assert(label(top, locale_get("network.password")));
        for (int j = 0; j < 8; j++) tap("x");
        tap(LV_SYMBOL_OK);
        lv_refr_now(NULL);
        lv_obj_t *name = label(top, "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW");
        lv_obj_t *note = label(top, locale_get("network.replace_wifi"));
        lv_obj_t *cancel = label(top, locale_get("print.cancel"));
        assert(name && note && cancel);
        assert(lv_obj_get_y2(name) < lv_obj_get_y(note));
        assert(lv_obj_get_y2(note) < lv_obj_get_y(lv_obj_get_parent(cancel)));
        for (int mode = 2; mode <= 3; mode++) {
            char text[128];
            assert(!locale_format_s(text, sizeof(text), "network.save_wifi_fmt", mode == 2 ? "WPA2" : "WPA3"));
            lv_obj_t *save = label(top, text);
            assert(save && lv_obj_get_width(save) <= lv_obj_get_content_width(lv_obj_get_parent(save)));
        }
        tap(locale_get("print.cancel"));
    }
    assert(!close(dir));
}

static void test_setup_wifi(const char *locales)
{
    lv_obj_t *top = lv_layer_top();
    lv_obj_t *name = label(lv_screen_active(), "Set up Wi-Fi");
    assert(name && lv_obj_is_disabled(lv_obj_get_parent(name)));
    setup_ready = true;
    check_languages(locales);
    idle = false;
    click("network.setup_wifi");
    assert(!lv_obj_get_child_count(top));
    idle = true;
    click("network.setup_wifi");
    tap(LV_SYMBOL_CLOSE);
    enter_name();
    tap("x");
    tap(LV_SYMBOL_CLOSE);
    review_wifi();
    tap("Cancel");
    assert(!lv_obj_get_child_count(top));

    /* A notice can cover Network without destroying it. */
    enter_name();
    static const screen_ops_t notice = { .name = "notice.title", .create = notice_create };
    screen_mgr_push(&notice);
    assert(!lv_obj_get_child_count(top));
    screen_mgr_pop();
    review_wifi();
    screen_mgr_replace(&screen_network);
    assert(!lv_obj_get_child_count(top));
    review_wifi();
    stopping = true;
    tap("Save WPA3");
    stopping = false;
    assert(label(lv_screen_active(), locale_get("material.busy")));
    review_wifi();
    setup_ready = false;
    tap("Save WPA2");
    setup_ready = true;
    assert(!lv_obj_get_child_count(top) && access("committed-mode", F_OK) && access("reloaded", F_OK));

    write_file("second-iface", "");
    review_wifi();
    tap("Save WPA3");
    await_result("settings.save_unconfirmed");
    assert(!unlink("second-iface") && access("committed-mode", F_OK) && access("reloaded", F_OK));
    write_file("missing-wireless", "");
    review_wifi();
    tap("Save WPA3");
    await_result("admin.unknown");
    assert(!unlink("missing-wireless") && access("reloaded", F_OK));

    review_wifi();
    tap("Save WPA2");
    assert(lv_obj_is_disabled(lv_obj_get_parent(label(lv_screen_active(), "Set up Wi-Fi"))));
    assert(lv_obj_is_disabled(lv_obj_get_parent(label(lv_screen_active(), locale_get("network.import_wifi")))));
    await_result("network.wifi_configured");
    check_followed();
    saved_mode("psk2");
    assert(!unlink("reloaded") && !rename("sbin/wifi", "sbin/off"));
    review_wifi();
    tap("Save WPA3");
    await_result("network.wifi_reload");
    saved_mode("sae");
    assert(access("reloaded", F_OK) && !rename("sbin/off", "sbin/wifi"));
    assert(!unlink("committed-mode"));
    screen_mgr_replace(&screen_network);
    unsigned reads = uci_reads;
    wait_ms(5000);
    assert(uci_reads == reads);
}

static lv_obj_t *find_switch(lv_obj_t *obj)
{
    if (lv_obj_check_type(obj, &lv_switch_class)) return obj;
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); i++) {
        lv_obj_t *found = find_switch(lv_obj_get_child(obj, i));
        if (found) return found;
    }
    return NULL;
}

/* The guide's time-sync examples. A Wi-Fi import reaches the time-sync
 * restart only after it saved and powered on the station, so its example
 * shows Wi-Fi on and saved. An Ethernet import leaves Wi-Fi as it was. */
static void check_time_sync_examples(void)
{
    unsigned reads = uci_reads;
    screen_network_set_catalog_placeholder_mode(1);
    for (int ethernet = 0; ethernet <= 1; ethernet++) {
        screen_mgr_replace(ethernet ? &screen_eth_time_sync_example : &screen_wifi_time_sync_example);
        lv_refr_now(NULL);
        lv_obj_t *root = lv_screen_active();
        lv_obj_t *power = find_switch(root);
        assert(power && lv_obj_has_state(power, LV_STATE_CHECKED) == !ethernet);
        assert(lv_obj_is_disabled(power) == ethernet);
        /* The capture is taken without waiting: the knob must not be moving. */
        assert(!lv_anim_get(power, NULL));
        assert(!label(root, locale_get("network.disconnect_wifi")) == ethernet);
        /* The warning stays inside the scrolled page, below the header. */
        lv_obj_t *warning = label(root, locale_get(ethernet ? "network.eth_ntp_restart_failed" :
                                                              "network.wifi_ntp_restart_failed"));
        assert(warning);
        lv_area_t shown, page;
        lv_obj_get_coords(warning, &shown);
        lv_obj_get_coords(lv_obj_get_parent(warning), &page);
        assert(shown.y1 >= page.y1 && shown.y2 <= page.y2);
    }
    assert(uci_reads == reads); /* No live network settings were read. */
    screen_network_set_catalog_placeholder_mode(0);
    screen_mgr_replace(&screen_network);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    char root[] = "./forget-wifi-XXXXXX";
    assert(mkdtemp(root) && !chdir(root));
    assert(!mkdir("tmp", 0700) && !mkdir("etc", 0700) && !mkdir("etc/config", 0700));
    assert(!mkdir("sbin", 0700));
    write_file("sbin/wifi", "#!/bin/sh\n[ \"$1\" = reload ] && touch reloaded\n");
    assert(!chmod("sbin/wifi", 0700));
    const char *saved = "Test ' station";
    assert(deneb_wifi_forget("Old network") == -1);
    assert(deneb_wifi_client(saved, NULL, false) == -1);
    int lock = deneb_background_action_share("./tmp/deneb-maintenance.lock");
    assert(lock >= 0 && deneb_wifi_forget(saved) == -1 && !close(lock));
    lock = deneb_background_action_exclusive("./tmp/deneb-admin.lock");
    assert(lock >= 0 && deneb_wifi_forget(saved) == -1 && !close(lock));
    write_file("fail-commit", "");
    assert(deneb_wifi_forget(saved) == -1 && !unlink("fail-commit"));
    assert(access("committed-mode", F_OK) && access("reloaded", F_OK));
    static const struct { const char *radio, *station; bool on; } switches[] = {
        {"0", "0", true}, {"1", "0", false}, {"0", "1", false}, {"00", "0", false}, {"0", "", false}
    };
    for (size_t i = 0; i < sizeof(switches) / sizeof(switches[0]); i++) {
        radio_off = switches[i].radio;
        station_off = switches[i].station;
        assert(wifi_setup_is_enabled() == switches[i].on);
    }
    radio_off = station_off = "1";
    lv_init();
    deneb_fonts_init();
    assert(!fb_driver_init() && !locale_init("en"));
    ui_thread = pthread_self();
    screen_mgr_init();
    screen_mgr_push(&screen_network);
    check_time_sync_examples();
    test_setup_wifi(argv[1]);
    click("network.disconnect_wifi");
    assert(label(lv_screen_active(), "Test ' station"));
    click("print.cancel");
    assert(screen_mgr_depth() == 1 && access("committed-mode", F_OK));

    click("network.disconnect_wifi");
    idle = false;
    click("network.disconnect_wifi");
    assert(screen_mgr_depth() == 1 && access("committed-mode", F_OK));
    assert(label(lv_screen_active(), locale_get("install.busy")));
    idle = true;
    shown_ssid = "Previous network";
    click("network.disconnect_wifi");
    assert(label(lv_screen_active(), shown_ssid));
    shown_ssid = saved;
    click("network.disconnect_wifi");
    await_result("network.forget_failed");
    assert(access("committed-mode", F_OK) && access("reloaded", F_OK));
    click("network.disconnect_wifi");
    click("network.disconnect_wifi");
    await_result("network.wifi_disconnected");
    assert(!access("reloaded", F_OK));
    assert(!label(lv_screen_active(), locale_get("network.disconnect_wifi")));
    struct stat st;
    assert(!stat("etc/config/wireless", &st) && (st.st_mode & 0777) == 0600);
    saved_mode("removed");
    fb_driver_deinit();
    lv_deinit();
    assert(!unlink("reloaded") && !unlink("sbin/wifi"));
    assert(deneb_wifi_forget(saved) == 1 && !unlink("committed-mode"));
    assert(!unlink("etc/config/wireless") && !rmdir("etc/config") && !rmdir("etc"));
    assert(!unlink("tmp/deneb-admin.lock") && !unlink("tmp/deneb-maintenance.lock"));
    assert(!rmdir("tmp") && !rmdir("sbin") && !chdir("..") && !rmdir(root));
    return 0;
}
