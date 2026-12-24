/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "app_fonts.h"
#include "image_platform.h"
#include "locale.h"
#include "printer_identity.h"
#include "screen_mgr.h"
#include <assert.h>
#include <stdlib.h>

extern const screen_ops_t screen_about;
static unsigned read_calls;
static int fragment;
static const char *host_guid, *deneb_guid, *address;
static int command_status;
static uint16_t pixels[240][320];
ssize_t __real_read(int fd, void *data, size_t length);
ssize_t __wrap_read(int fd, void *data, size_t length)
{
    if (fragment) {
        if (++read_calls == 1) {
            errno = EINTR;
            return -1;
        }
        if (length > 3)
            length = 3;
    }
    return __real_read(fd, data, length);
}

/* Keep the real shared identity selection and normalization in the test. */
FILE *__wrap_popen(const char *command, const char *mode)
{
    assert(!strcmp(mode, "r"));
    FILE *f = tmpfile();
    assert(f);
    const char *value;
    command_status = 0;
    if (strstr(command, "ultimaker.option.host_guid"))
        value = host_guid;
    else if (strstr(command, "deneb.system.guid"))
        value = deneb_guid;
    else {
        assert(strstr(command, "/address"));
        value = address;
    }
    if (value)
        assert(fprintf(f, "%s\n", value) > 0);
    else if (strstr(command, "uci ")) {
        assert(fputs("uci: Entry not found\n", f) >= 0);
        command_status = 1 << 8;
    }
    rewind(f);
    return f;
}

int __wrap_pclose(FILE *f)
{
    assert(!fclose(f));
    return command_status;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *data)
{
    (void)area;
    (void)data;
    lv_display_flush_ready(display);
}

static void check_id(const char *id, bool expect_code)
{
    lv_obj_t *page = screen_about.create();
    lv_obj_update_layout(page);
    lv_obj_t *card = lv_obj_get_child(page, 1);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(card, 1)), id));
    assert(lv_obj_get_child_count(card) == (expect_code ? 6 : 5));
    if (expect_code) {
        lv_obj_t *frame = lv_obj_get_child(card, 2);
        lv_obj_t *qr = lv_obj_get_child(frame, 0);
        assert(lv_obj_check_type(qr, &lv_qrcode_class) && lv_qrcode_is_render_valid(qr));
        lv_obj_scroll_to_view_recursive(frame, LV_ANIM_OFF);
        lv_refr_now(NULL);
        lv_area_t box;
        lv_obj_get_coords(frame, &box);
        assert(box.x1 >= 0 && box.x2 < 320 && box.y1 >= 32 && box.y2 < 240);
        /* A white quiet zone and the first black finder square must survive
         * the indexed bitmap to RGB565 conversion on the actual display. */
        for (int x = 0; x < 16; ++x)
            assert(pixels[box.y1 + 16][box.x1 + x] == 0xffff);
        assert(pixels[box.y1 + 16][box.x1 + 16] == 0);
    }
    lv_obj_t *cert = lv_obj_get_child(card, -1);
    lv_obj_scroll_to_view_recursive(cert, LV_ANIM_OFF);
    assert(lv_obj_is_visible(cert) && strstr(lv_label_get_text(cert), "R-R-UVB-2PC"));
    screen_about.destroy();
    lv_obj_delete(page);
}

static void check(const char *content, const char *prefix)
{
    if (content) {
        FILE *f = fopen(DENEB_OS_RELEASE, "wx");
        assert(f && fputs(content, f) >= 0 && !fclose(f));
    }
    lv_obj_t *page = screen_about.create();
    lv_obj_update_layout(page);
    lv_obj_t *card = lv_obj_get_child(page, 0);
    lv_obj_t *title = lv_obj_get_child(card, 0);
    lv_obj_t *name = lv_obj_get_child(title, 0);
    lv_obj_t *revision = lv_obj_get_child(title, 1);
    assert(!strcmp(lv_label_get_text(name), "Deneb RAM"));
    assert(!strcmp(lv_label_get_text(revision), DENEB_VERSION));
    /* A complete label string can still scroll through a clipped viewport. */
    lv_point_t size;
    lv_text_get_size(&size, DENEB_VERSION, lv_obj_get_style_text_font(revision, 0),
                     lv_obj_get_style_text_letter_space(revision, 0), 0,
                     LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_area_t visible;
    lv_obj_get_content_coords(revision, &visible);
    assert(lv_obj_area_is_visible(revision, &visible));
    assert(lv_area_get_width(&visible) >= size.x && lv_area_get_height(&visible) >= size.y);
    assert(lv_obj_get_x2(name) < lv_obj_get_x(revision) ||
           lv_obj_get_y2(name) < lv_obj_get_y(revision));
    const char *platform = lv_label_get_text(lv_obj_get_child(card, 1));
    struct utsname os;
    char kernel[25], expected[80];
    assert(!uname(&os) && sscanf(os.release, "%24[0-9.]", kernel) == 1);
    snprintf(expected, sizeof(expected), "%s%s", prefix, kernel);
    assert(!strcmp(platform, expected));
    assert(!strstr(platform, "Stock") && !strstr(platform, "extra"));
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(card, 3)),
                   locale_get("about.description")));
    screen_about.destroy();
    lv_obj_delete(page);
    if (content)
        assert(!unlink(DENEB_OS_RELEASE));
}

/* One line in every shipped language says where to read the notices. */
static void check_notices(const char *catalogs)
{
    static const char *const languages[] = {"en", "nl", "de", "fr", "zh-Hans", "en-pirate", "en-1337"};
    assert(!symlink(catalogs, "locales"));
    for (size_t i = 0; i < sizeof(languages) / sizeof(*languages); ++i) {
        assert(!locale_set(languages[i]));
        /* A catalog that did not load would show English here. */
        assert(!i == !strcmp(locale_get("about.description"), locale_english("about.description")));
        lv_obj_t *page = screen_about.create();
        lv_obj_update_layout(page);
        lv_obj_t *card = lv_obj_get_child(page, 0);
        lv_obj_t *line = lv_obj_get_child(card, 5);
        const char *text = lv_label_get_text(line);
        assert(!strcmp(text, locale_get("about.notices")) && strchr(text, '>'));
        const lv_font_t *font = lv_obj_get_style_text_font(line, 0);
        assert(lv_obj_get_height(line) == lv_font_get_line_height(font));
        assert(lv_obj_get_width(line) <= lv_obj_get_content_width(card));
        screen_about.destroy();
        lv_obj_delete(page);
    }
    assert(!locale_set("en") && !unlink("locales"));
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    char tmp[] = "about-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    lv_display_t *display = lv_display_create(320, 240);
    assert(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, pixels, NULL, sizeof(pixels), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(display, flush);
    fragment = 1;
    check("DISTRIB_ID='OpenWrt'\nDISTRIB_RELEASE='25.12.6'\nDISTRIB_EXTRA='extra'\n",
          "OpenWrt 25.12.6  /  Linux ");
    fragment = 0;
    assert(read_calls > 2);
    check("DISTRIB_RELEASE='25.12.6' extra\n", "OpenWrt  /  Linux ");
    check(NULL, "OpenWrt  /  Linux ");
    assert(!mkdir("locales", 0700));
    FILE *fr = fopen("locales/fr.json", "wx");
    assert(fr && fputs("{\"about.description\":\"Description en français\"}", fr) >= 0 && !fclose(fr));
    assert(!locale_set("fr"));
    assert(!strcmp(locale_get("about.description"), "Description en français"));
    check("DISTRIB_RELEASE='25.12.6'\n", "OpenWrt 25.12.6  /  Linux ");
    assert(!unlink("locales/fr.json") && !rmdir("locales"));
    check_notices(argv[1]);
    address = "02:11:22:33:44:55";
    deneb_guid = "F10DB942-D39B-4666-B2B1-6302C7CD58F9";
    host_guid = "00000000-0000-0000-0000-021122334455";
    check_id(host_guid, true);
    host_guid = NULL;
    check_id("f10db942-d39b-4666-b2b1-6302c7cd58f9", true);
    host_guid = DENEB_PRINTER_DEFAULT_GUID;
    check_id(address, false);
    host_guid = "00000000-0000-0000-0000-021122334455-extra";
    check_id(address, false);
    host_guid = deneb_guid = NULL;
    check_id(address, false);
    address = NULL;
    check_id(DENEB_PRINTER_UNAVAILABLE_ID, false);
    host_guid = "00000000-0000-0000-0000-021122334455";
    check_id(host_guid, true);
    locale_deinit();
    lv_deinit();
    assert(!chdir("..") && !rmdir(tmp));
}
