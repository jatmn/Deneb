/* SPDX-License-Identifier: MPL-2.0 */
#include "lvgl_fixture.h"
#include "wifi_keyboard.h"

static void *editor;
static lv_obj_t *field;
static bool masked;
static unsigned callbacks;
static char expected[64];

/* Check the actual release path, including deletion by an enclosing view. */
WRAP_HOST_CALL(void, free, void *ptr)
{
    if (ptr && ptr == editor) {
        FIXTURE_OUTPUT(const char zero[sizeof(expected)] = {0}, !memcmp(ptr, zero, sizeof(zero)));
        editor = NULL;
        field = NULL;
    }
    __real_free(ptr);
}

/* Inspect every update, not just what is visible after the last refresh. */
WRAP_HOST_CALL(void, lv_label_set_text, lv_obj_t *label, const char *text)
{
    EXPECT_WHEN(masked && label == field, text && strspn(text, "*") == strlen(text));
    __real_lv_label_set_text(label, text);
}

static void done(const char *text, void *user)
{
    CHECK_THEN(!editor && user == expected, EXPECT_BRANCH(expected[0], text && !strcmp(text, expected), !text));
    callbacks++;
}

static lv_obj_t *open_editor(lv_obj_t *parent, bool password)
{
    FIXTURE_RESULT(lv_obj_t *panel, wifi_keyboard_open(parent, "Wi-Fi", password, done, expected), panel && !editor);
    editor = lv_obj_get_user_data(panel);
    field = child_at(panel, -1);
    masked = password;
    return FIXTURE_REPLY(editor && !*lv_label_get_text(field), panel);
}

FIXTURE_READING(lv_obj_t *find(lv_obj_t *panel, const char *text),
    lv_obj_t *key = find_widget(panel, &lv_button_class, text, false),
    FIXTURE_REPLY(key && lv_obj_get_parent(key) == panel && label_reads(caption_of(key), text), key))

FIXTURE_ACTION(void tap(lv_obj_t *panel, const char *text), panel && text,
    send_click(find(panel, text)))

static void bounds(lv_obj_t *panel)
{
    lv_refr_now(NULL);
    uint32_t count = lv_obj_get_child_count(panel);
    FIXTURE_RESULT(lv_area_t *boxes, calloc(count, sizeof(*boxes)), count && boxes);
    for (uint32_t i = 0; i < count; ++i) {
        lv_obj_t *obj = child_at(panel, i);
        boxes[i] = panel_bounds(obj, 0);
        if (!lv_obj_check_type(obj, &lv_button_class)) continue;
        assert(lv_obj_get_width(obj) >= 30 && lv_obj_get_height(obj) >= 30);
        lv_area_t a = boxes[i];
        EXPECT_RANGE(uint32_t, j, 0, i,
                     a.x2 < boxes[j].x1 || a.x1 > boxes[j].x2 || a.y2 < boxes[j].y1 || a.y1 > boxes[j].y2);
    }
    free(boxes);
}

int main(void)
{
    start_framebuffer();
    lv_obj_t *parent = lv_layer_top();
    lv_obj_t *panel = open_editor(parent, false);
    bool typed[128] = {0};
    tap(panel, LV_SYMBOL_BACKSPACE);
    EXPECT_AFTER(tap(panel, ""), lv_obj_is_disabled(find(panel, LV_SYMBOL_OK)));
    DRIVE_VALUE(typed[' '], label_reads(field, " "), tap(panel, LV_SYMBOL_BACKSPACE));
    for (int page = 0; page < 3; ++page) {
        if (page == 1) tap(panel, LV_SYMBOL_UP);
        if (page == 2) tap(panel, "#+=");
        bounds(panel);
        for (uint32_t i = 0; i < lv_obj_get_child_count(panel); ++i) {
            lv_obj_t *button = lv_obj_get_child(panel, i);
            if (!lv_obj_check_type(button, &lv_button_class)) continue;
            const char *label = lv_label_get_text(caption_of(button));
            if (strlen(label) != 1) continue;
            EXPECT_CLICK(button, label_reads(field, label));
            DRIVE_VALUE(typed[(unsigned char)*label], true, tap(panel, LV_SYMBOL_BACKSPACE));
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
    FILL_RECORD(expected, 'x', 7, ' ');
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
