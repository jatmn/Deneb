/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "../src/screens/screen_setup.c"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static unsigned inspections;
deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *info, bool check_empty)
{
    assert(!check_empty);
    if (++inspections == 1) return DENEB_SD_MISSING;
    *info = (deneb_sd_info_t){.sectors = 8192 * 2048, .partitions = 2};
    return DENEB_SD_FIRST_USE;
}

/* Only link the destinations that a preview menu may offer. */
static lv_obj_t *blank(void) { return ui_create_screen(0, 0, false); }
#define LEAF(id) const screen_ops_t screen_##id = {.name = #id, .create = blank, .show_back = true}
LEAF(status);
LEAF(language);
LEAF(set_material);
LEAF(nozzle_size);
int deneb_ssh_running(void) { return 0; }
int deneb_web_pages_enabled(void) { return 0; }
bool deneb_web_pages_set(bool enabled) { (void)enabled; assert(0); return false; }
bool deneb_sd_preview(deneb_sd_state_t state, const deneb_sd_info_t *info, deneb_sd_layout_t *out)
{
    (void)state;
    (void)info;
    *out = (deneb_sd_layout_t){0};
    return false;
}
extern const screen_ops_t screen_admin;
LEAF(about);
LEAF(update);
LEAF(diagnostics);

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    assert(area && pixels);
    lv_display_flush_ready(display);
}

static lv_obj_t *root(void)
{
    lv_obj_t *page_root = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_update_layout(page_root);
    return page_root;
}

static void step(const char *message, int button)
{
    assert(deneb_setup_active());
    lv_obj_t *content = root();
    assert(lv_obj_get_child_count(content) == 5);
    lv_obj_t *body = lv_obj_get_child(content, -3);
    assert(strstr(lv_label_get_text(body), message));
    assert(lv_obj_get_y2(body) < lv_obj_get_y(lv_obj_get_child(content, -1)));
    lv_obj_send_event(lv_obj_get_child(content, button), LV_EVENT_CLICKED, NULL);
}

static void select_row(unsigned rows, int row, const char *name)
{
    lv_obj_t *content = root();
    assert(lv_obj_get_child_count(content) == rows);
    lv_obj_send_event(lv_obj_get_child(content, row), LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), name));
}

int main(void)
{
    char tmp[] = "./preview-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp) && !mkdir(DENEB_SETUP_DIR, 0700));
    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    static uint16_t buffer[320 * 40];
    lv_display_t *display = lv_display_create(320, 240);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    screen_mgr_init();
    assert(deneb_setup_begin());
    step("until reboot", -1);
    step("No microSD", -2);
    step("disabled", -1);
    step("8192 MiB, 2 partition", -1);
    step("trusted network", -1);
    assert(setup_complete() && !deneb_setup_active() && inspections == 2);
    assert(!strcmp(screen_mgr_current_name(), "status"));
    screen_mgr_pop();
    select_row(4, 1, "set_material");
    screen_mgr_pop();
    select_row(4, 2, "menu.maintenance");
    select_row(2, 1, "diagnostics");
    screen_mgr_pop();
    screen_mgr_pop();
    select_row(4, 3, "menu.settings");
    select_row(4, 2, "settings.admin");
    lv_obj_t *ssh = lv_obj_get_child(root(), 1);
    lv_obj_t *web = lv_obj_get_child(root(), 3);
    assert(lv_obj_has_state(ssh, LV_STATE_DISABLED));
    for (int i = 0; i < 500 && lv_obj_has_state(web, LV_STATE_DISABLED); ++i) {
        usleep(2000);
        screen_admin.refresh();
    }
    assert(!lv_obj_has_state(web, LV_STATE_DISABLED));
    assert(lv_obj_has_state(ssh, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(ssh, 0)), "SSH disabled"));
    locale_deinit();
    lv_deinit();
    assert(!unlink(DENEB_SETUP_DIR "/" SETUP_MARKER) && !unlink(DENEB_SETUP_LOCK));
    assert(!rmdir(DENEB_SETUP_DIR) && !chdir("..") && !rmdir(tmp));
    return 0;
}
