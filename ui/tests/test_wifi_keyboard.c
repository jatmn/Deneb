/* SPDX-License-Identifier: MPL-2.0 */
#include "../../common/tests/fixture_host.h"
#include "wifi_keyboard.h"
#include "app_fonts.h"
#include "drivers/fb_driver.h"

static void *editor;
static lv_obj_t *field;
static bool masked;
static unsigned callbacks;
static char expected[64];

/* Check the actual release path, including deletion by an enclosing view. */
void __real_free(void *ptr);
void __wrap_free(void *ptr)
{
    if (ptr && ptr == editor) {
        const char zero[sizeof(expected)] = {0};
        assert(!memcmp(ptr, zero, sizeof(zero)));
        editor = NULL;
        field = NULL;
    }
    __real_free(ptr);
}

/* Inspect every update, not just what is visible after the last refresh. */
void __real_lv_label_set_text(lv_obj_t *label, const char *text);
void __wrap_lv_label_set_text(lv_obj_t *label, const char *text)
{
    if (masked && label == field)
        assert(text && strspn(text, "*") == strlen(text));
    __real_lv_label_set_text(label, text);
}

static void done(const char *text, void *user)
{
    assert(!editor && user == expected);
    if (expected[0]) assert(text && !strcmp(text, expected));
    else assert(!text);
    callbacks++;
}

static lv_obj_t *open_editor(lv_obj_t *parent, bool password)
{
    lv_obj_t *panel = wifi_keyboard_open(parent, "Wi-Fi", password, done, expected);
    assert(panel && !editor);
    editor = lv_obj_get_user_data(panel);
    field = lv_obj_get_child(panel, -1);
    masked = password;
    assert(editor && !*lv_label_get_text(field));
    return panel;
}

static lv_obj_t *find(lv_obj_t *panel, const char *text)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(panel); ++i) {
        lv_obj_t *button = lv_obj_get_child(panel, i);
        if (lv_obj_check_type(button, &lv_button_class) &&
            !strcmp(lv_label_get_text(lv_obj_get_child(button, 0)), text)) return button;
    }
    assert(0);
    return NULL;
}

static void tap(lv_obj_t *panel, const char *text)
{
    lv_obj_send_event(find(panel, text), LV_EVENT_CLICKED, NULL);
}

static void bounds(lv_obj_t *panel)
{
    lv_refr_now(NULL);
    for (uint32_t i = 0; i < lv_obj_get_child_count(panel); ++i) {
        lv_obj_t *obj = lv_obj_get_child(panel, i);
        lv_area_t a;
        EXPECT_AFTER(lv_obj_get_coords(obj, &a), a.x1 >= 0 && a.y1 >= 0 && a.x2 < 320 && a.y2 < 240);
        if (!lv_obj_check_type(obj, &lv_button_class)) continue;
        assert(lv_obj_get_width(obj) >= 30 && lv_obj_get_height(obj) >= 30);
        for (uint32_t j = 0; j < i; ++j) {
            lv_area_t b;
            lv_obj_get_coords(lv_obj_get_child(panel, j), &b);
            assert(a.x2 < b.x1 || a.x1 > b.x2 || a.y2 < b.y1 || a.y1 > b.y2);
        }
    }
}

int main(void)
{
    lv_init();
    deneb_fonts_init();
    assert(!fb_driver_init());
    lv_obj_t *parent = lv_layer_top();
    lv_obj_t *panel = open_editor(parent, false);
    bool typed[128] = {0};
    tap(panel, LV_SYMBOL_BACKSPACE);
    EXPECT_AFTER(tap(panel, ""), lv_obj_is_disabled(find(panel, LV_SYMBOL_OK)));
    typed[' '] = !strcmp(lv_label_get_text(field), " ");
    tap(panel, LV_SYMBOL_BACKSPACE);
    for (int page = 0; page < 3; ++page) {
        if (page == 1) tap(panel, LV_SYMBOL_UP);
        if (page == 2) tap(panel, "#+=");
        bounds(panel);
        for (uint32_t i = 0; i < lv_obj_get_child_count(panel); ++i) {
            lv_obj_t *button = lv_obj_get_child(panel, i);
            if (!lv_obj_check_type(button, &lv_button_class)) continue;
            const char *label = lv_label_get_text(lv_obj_get_child(button, 0));
            if (strlen(label) != 1) continue;
            lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
            assert(!strcmp(lv_label_get_text(field), label));
            typed[(unsigned char)*label] = true;
            tap(panel, LV_SYMBOL_BACKSPACE);
        }
    }
    for (unsigned i = 32; i < 127; ++i) assert(typed[i]);
    tap(panel, "ABC");
    memset(expected, 'W', 32);
    for (int i = 0; i < 33; ++i) tap(panel, "W");
    bounds(panel);
    EXPECT_AFTER(tap(panel, LV_SYMBOL_OK), callbacks == 1);

    panel = open_editor(parent, true);
    for (int i = 0; i < 8; ++i) tap(panel, "");
    EXPECT_AFTER(tap(panel, LV_SYMBOL_OK), callbacks == 1);
    for (int i = 0; i < 8; ++i) tap(panel, LV_SYMBOL_BACKSPACE);
    for (int i = 0; i < 7; ++i) tap(panel, "x");
    assert(lv_obj_is_disabled(find(panel, LV_SYMBOL_OK)));
    EXPECT_AFTER(tap(panel, ""), !lv_obj_is_disabled(find(panel, LV_SYMBOL_OK)));
    tap(panel, "#+=");
    memset(expected, 'x', 7);
    expected[7] = ' ';
    memset(expected + 8, '&', 55);
    for (int i = 0; i < 56; ++i) tap(panel, "&");
    bounds(panel);
    EXPECT_AFTER(tap(panel, LV_SYMBOL_OK), callbacks == 2);
    expected[0] = 0;
    panel = open_editor(parent, true);
    tap(panel, "x");
    EXPECT_AFTER(tap(panel, LV_SYMBOL_CLOSE), callbacks == 3);
    lv_obj_t *owner = lv_obj_create(parent);
    panel = open_editor(owner, true);
    tap(panel, "y");
    EXPECT_AFTER(lv_obj_delete(owner), !editor && callbacks == 3 && !lv_obj_get_child_count(parent));
    fb_driver_deinit();
    lv_deinit();
    return 0;
}
