/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "app_fonts.h"
#include "image_platform.h"
#include "locale.h"
#include "screen_mgr.h"
#include <assert.h>
#include <stdlib.h>

extern const screen_ops_t screen_about;
static unsigned read_calls;
static int fragment;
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

void deneb_printer_identity_display_id(char *out, size_t size)
{
    snprintf(out, size, "Fixture");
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

int main(void)
{
    char tmp[] = "about-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    lv_display_t *display = lv_display_create(320, 240);
    assert(display);
    fragment = 1;
    check("DISTRIB_ID='OpenWrt'\nDISTRIB_RELEASE='25.12.6'\nDISTRIB_EXTRA='extra'\n",
          "OpenWrt 25.12.6  /  Linux ");
    fragment = 0;
    assert(read_calls > 2);
    check("DISTRIB_RELEASE='25.12.6' extra\n", "OpenWrt  /  Linux ");
    check(NULL, "OpenWrt  /  Linux ");
    FILE *fr = fopen("fr.json", "wx");
    assert(fr && fputs("{\"about.description\":\"Description en français\"}", fr) >= 0 && !fclose(fr));
    assert(!locale_set("fr"));
    assert(!strcmp(locale_get("about.description"), "Description en français"));
    check("DISTRIB_RELEASE='25.12.6'\n", "OpenWrt 25.12.6  /  Linux ");
    assert(!unlink("fr.json"));
    locale_deinit();
    lv_deinit();
    assert(!chdir("..") && !rmdir(tmp));
}
