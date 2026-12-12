/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "../src/boot_splash.c"
#include "../src/screens/screen_setup.c"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>

static unsigned flush_count;
static uint16_t panel[320 * 240];
static deneb_sd_state_t media = DENEB_SD_MISSING;

deneb_sd_state_t deneb_sd_prepare(void) { return media; }
static uint64_t inserted;
static unsigned confirmations;
uint64_t deneb_sd_offer_replacement(void) { return inserted; }
deneb_sd_state_t deneb_sd_accept_replacement(uint64_t token)
{
    ++confirmations;
    if (!token || token != inserted)
        return DENEB_SD_UNKNOWN;
    media = DENEB_SD_READY;
    return media;
}

static unsigned commands;
int __wrap_system(const char *command)
{
    assert(strstr(command, "deneb.system.language='nl'"));
    ++commands;
    return 0;
}

static lv_obj_t *blank(void)
{
    return ui_create_screen(0, 0, false);
}

const screen_ops_t screen_home = {.name = "home", .create = blank};
const screen_ops_t screen_status = {.name = "status", .create = blank, .show_back = true};

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    assert(area && pixels);
    unsigned width = lv_area_get_width(area);
    unsigned stride = lv_draw_buf_width_to_stride(width, LV_COLOR_FORMAT_RGB565);
    for (int y = area->y1; y <= area->y2; ++y) {
        memcpy(panel + y * 320 + area->x1, pixels, width * 2);
        pixels += stride;
    }
    ++flush_count;
    lv_display_flush_ready(display);
}

static lv_obj_t *setup_page(void)
{
    assert(!strcmp(screen_mgr_current_name(), "setup.title"));
    lv_obj_t *root = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_update_layout(root);
    bool offered = lv_obj_get_child_count(root) == 6;
    lv_obj_t *body = lv_obj_get_child(root, offered ? -4 : -3);
    if (offered) {
        lv_obj_t *use = lv_obj_get_child(root, -3);
        assert(lv_obj_get_y2(body) < lv_obj_get_y(use));
        assert(lv_obj_get_y2(use) < lv_obj_get_y(lv_obj_get_child(root, -2)));
    }
    lv_obj_t *left = lv_obj_get_child(root, -2);
    lv_obj_t *right = lv_obj_get_child(root, -1);
    assert(lv_obj_get_y2(body) < lv_obj_get_y(left));
    assert(lv_obj_get_x2(left) < lv_obj_get_x(right));
    assert(lv_obj_get_width(lv_obj_get_child(left, 0)) <= lv_obj_get_width(left));
    assert(lv_obj_get_width(lv_obj_get_child(right, 0)) <= lv_obj_get_width(right));
    return root;
}

static void click(int index, const char *text)
{
    lv_obj_t *button = lv_obj_get_child(setup_page(), index);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(button, 0)), text));
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
}

static void check_message(const char *text)
{
    lv_obj_t *root = setup_page();
    int body = lv_obj_get_child_count(root) == 6 ? -4 : -3;
    assert(strstr(lv_label_get_text(lv_obj_get_child(root, body)), text));
}

static void check_frame(int stage)
{
    /* Check the driver and LVGL against the same RGB565 artwork and layout. */
    for (unsigned y = 0; y < 116; ++y)
        assert(!memcmp(panel + (20 + y) * 320 + 102, deneb_logo_116.data + y * 232, 232));
    assert(panel[0] == lv_color_to_u16(lv_color_hex(UI_COLOR_BG)));
    unsigned filled = 196 * stage / 6;
    for (unsigned x = 0; x < 196; ++x) {
        uint32_t color = x < filled ? UI_COLOR_CYAN : UI_COLOR_TRACK;
        for (unsigned y = 177; y < 182; ++y)
            assert(panel[y * 320 + 62 + x] == lv_color_to_u16(lv_color_hex(color)));
    }
}

static void test_boot(void)
{
    memset(panel, 0, sizeof(panel));
    deneb_boot_advance(panel, DENEB_BOOT_PREINIT);
    assert(panel[179 * 320 + 62] == 0);
    deneb_boot_frame(panel, deneb_logo_116.data);
    panel[181 * 320 + 120] = 0;
    deneb_boot_advance(panel, DENEB_BOOT_SERVICES);
    assert(panel[181 * 320 + 120] == 0);
    assert(panel[179 * 320 + 120] == DENEB_BAR_TRACK);
    deneb_boot_frame(panel, deneb_logo_116.data);
    deneb_boot_advance(panel, DENEB_BOOT_SERVICES);
    check_frame(3);

    deneb_boot_frame(panel, deneb_logo_116.data);
    check_frame(1);
    deneb_boot_advance(panel, DENEB_BOOT_PREINIT);
    check_frame(2);
    deneb_boot_advance(panel, DENEB_BOOT_SERVICES);
    deneb_boot_advance(panel, DENEB_BOOT_PREINIT);
    check_frame(3);
    deneb_boot_show(DENEB_BOOT_SERVICES);
    assert(!splash);
    for (int stage = DENEB_BOOT_TOUCH; stage <= DENEB_BOOT_SETTINGS; ++stage) {
        unsigned before = flush_count;
        deneb_boot_show(stage);
        assert(flush_count > before);
        assert(lv_obj_get_width(splash) == 320 && lv_obj_get_height(splash) == 240);
        assert(lv_bar_get_value(progress) == stage);
        check_frame(stage);
        assert(!strstr(lv_label_get_text(boot_message), "boot."));
        if (stage == DENEB_BOOT_BACKEND)
            assert(!strcmp(lv_label_get_text(boot_message), locale_get("boot.service")));
    }
    assert(!setup_complete());
    screen_mgr_init();
    assert(deneb_setup_begin() && deneb_setup_active());
    deneb_boot_finish();
    assert(!splash && !progress && !boot_message);
    assert(memcmp(panel + 70 * 320 + 102, deneb_logo_116.data + 50 * 232, 232));
    assert(screen_mgr_depth() == 1);
}

static void test_setup(void)
{
    check_message("microSD");
    click(-2, "Language");
    assert(deneb_setup_active() && !strcmp(screen_mgr_current_name(), "settings.language"));
    lv_obj_t *languages = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_send_event(lv_obj_get_child(languages, 1), LV_EVENT_CLICKED, NULL);
    assert(commands == 1 && !strcmp(locale_current(), "nl"));
    screen_mgr_pop();
    click(-1, "Next");
    check_message("4 GB minimum");
    click(-2, "Back");
    media = DENEB_SD_READ_ONLY;
    click(-1, "Next");
    check_message("another microSD card");
    click(-2, "Back");
    media = DENEB_SD_CHANGED;
    click(-1, "Next");
    check_message("Card changed");
    click(-2, "Back");
    media = DENEB_SD_EMPTY;
    click(-1, "Next");
    check_message("cannot prepare");
    click(-2, "Back");
    media = DENEB_SD_CHANGED;
    inserted = 100;
    click(-1, "Next");
    check_message("keep its files");
    click(-2, "Back");
    assert(!confirmations);
    click(-1, "Next");
    inserted++;
    click(-3, "Use as is");
    check_message("Card not accepted");
    assert(confirmations == 1 && !setup_complete());
    click(-2, "Back");
    click(-1, "Next");
    click(-3, "Use as is");
    assert(confirmations == 2 && !setup_complete());
    check_message("ready");
    click(-1, "Next");
    check_message("local network");
    check_message("change the default root password (deneb)");
    assert(!setup_complete());

    int lock = open(DENEB_SETUP_LOCK, O_CREAT | O_RDWR, 0600);
    assert(lock >= 0 && !flock(lock, LOCK_EX | LOCK_NB));
    click(-1, "Finish");
    assert(!setup_complete() && deneb_setup_active());
    check_message("Try again");
    assert(!close(lock));
    click(-1, "Try again");
    assert(setup_complete() && !deneb_setup_active());
    assert(screen_mgr_depth() == 2 && !strcmp(screen_mgr_current_name(), "status"));
    assert(!deneb_setup_begin()); /* next startup */
    assert(save_setup()); /* idempotent */
    assert(!unlink(DENEB_SETUP_DIR "/" SETUP_MARKER)); /* simulate reset */
    assert(!setup_complete());
}

static void test_continue_once(void)
{
    assert(deneb_setup_begin());
    click(-1, "Next");
    click(-1, "Next");
    assert(!chmod(DENEB_SETUP_DIR, 0777));
    click(-1, "Finish");
    click(-2, "Continue once");
    assert(!chmod(DENEB_SETUP_DIR, 0700));
    assert(!deneb_setup_active() && !setup_complete());
    assert(!strcmp(screen_mgr_current_name(), "status"));
}

static void test_invalid_marker(void)
{
    const char *path = DENEB_SETUP_DIR "/" SETUP_MARKER;
    assert(!symlink("../maintenance.lock", path));
    assert(!setup_complete() && !save_setup());
    assert(!unlink(path));
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    assert(fd >= 0 && write(fd, "?", 1) == 1 && !close(fd));
    struct stat st;
    assert(!stat(path, &st) && st.st_size == 1);
    struct stat foreign = st;
    foreign.st_uid ^= 1;
    assert(classify_marker(&foreign) == MARKER_UNSAFE);
    assert(!link(path, "second-name"));
    assert(!setup_complete() && !save_setup());
    assert(!stat(path, &st) && st.st_size == 1 && st.st_nlink == 2);
    assert(!unlink("second-name"));
    assert(!chmod(path, 0666));
    assert(!setup_complete() && !save_setup());
    assert(!stat(path, &st) && st.st_size == 1);
    assert(!chmod(path, 0600));

    /* A malformed marker triggers setup. Finish must repair it so the next
     * startup can skip the wizard. Reading alone must leave it untouched. */
    assert(deneb_setup_begin());
    assert(!stat(path, &st) && st.st_size == 1);
    click(-1, "Next");
    click(-1, "Next");
    click(-1, "Finish");
    assert(setup_complete() && !deneb_setup_active() && !deneb_setup_begin());
    assert(!stat(path, &st) && !st.st_size && !(st.st_mode & 077));
    assert(!chmod(path, 0644));
    assert(!setup_complete() && save_setup() && setup_complete());
    assert(!unlink(path));
    assert(!mkfifo(path, 0600));
    assert(!setup_complete() && !save_setup());
    assert(!unlink(path));
    assert(!chmod(DENEB_SETUP_DIR, 0777));
    assert(!save_setup());
    assert(!chmod(DENEB_SETUP_DIR, 0700));
}

int main(void)
{
    char tmp[] = "./setup-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp) && !mkdir(DENEB_SETUP_DIR, 0700));
    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    static uint16_t buffer[320 * 40];
    lv_display_t *display = lv_display_create(320, 240);
    assert(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    test_boot();
    test_setup();
    test_invalid_marker();
    test_continue_once();
    locale_deinit();
    lv_deinit();
    assert(!unlink(DENEB_SETUP_LOCK) && !rmdir(DENEB_SETUP_DIR));
    assert(!chdir("..") && !rmdir(tmp));
    return 0;
}
