/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "admin_settings.h"
#include "background_action.h"
#include "drivers/fb_driver.h"
#include "locale.h"
#include "screen_mgr.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern const screen_ops_t screen_network;
static bool idle = true;
static const char *shown_ssid = "Test ' station";

int backend_manual_action_allowed(void) { return idle; }
int backend_is_stop_print_inflight(void) { return 0; }
int __wrap_system(const char *cmd) { (void)cmd; abort(); }
void __wrap_net_read_command(char *buf, size_t size, const char *cmd)
{
    assert(!strstr(cmd, "sta.key"));
    const char *value = "";
    if (strstr(cmd, "sta.ssid") && access("committed-mode", F_OK)) value = shown_ssid;
    if (strstr(cmd, ".disabled")) value = "1"; /* A powered-off station is still saved. */
    snprintf(buf, size, "%s", value);
}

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

static void click(const char *key)
{
    lv_obj_t *text = label(lv_screen_active(), locale_get(key));
    assert(text);
    lv_obj_t *btn = lv_obj_get_parent(text);
    assert(lv_obj_check_type(btn, &lv_button_class) && !lv_obj_is_disabled(btn));
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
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

int main(void)
{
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
    lv_init();
    deneb_fonts_init();
    assert(!fb_driver_init() && !locale_init("en"));
    screen_mgr_init();
    screen_mgr_push(&screen_network);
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
    FILE *mode = fopen("committed-mode", "r");
    char result[16];
    assert(mode && fgets(result, sizeof(result), mode) && !strcmp(result, "removed") && !fclose(mode));
    fb_driver_deinit();
    lv_deinit();
    assert(!unlink("reloaded") && !unlink("sbin/wifi"));
    assert(deneb_wifi_forget(saved) == 1 && !unlink("committed-mode"));
    assert(!unlink("etc/config/wireless") && !rmdir("etc/config") && !rmdir("etc"));
    assert(!unlink("tmp/deneb-admin.lock") && !unlink("tmp/deneb-maintenance.lock"));
    assert(!rmdir("tmp") && !rmdir("sbin") && !chdir("..") && !rmdir(root));
    return 0;
}
