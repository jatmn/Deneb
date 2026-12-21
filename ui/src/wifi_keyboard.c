/* SPDX-License-Identifier: MPL-2.0 */
#define _DEFAULT_SOURCE
#include "wifi_keyboard.h"
#include "ui_theme.h"

#include <stdlib.h>
#include <string.h>

enum { TEXT, SPACE, SHIFT, SYMBOLS, BACKSPACE, CANCEL, ACCEPT };
enum { SSID_MAX = 32, PASS_MAX = 63 };

typedef struct {
    char value[PASS_MAX + 1];
    unsigned len;
    bool password, upper, symbols;
    lv_obj_t *panel, *field, *count, *ok, *shift, *mode;
    wifi_keyboard_done_t done;
    void *user;
} editor_t;

static void destroy(lv_event_t *event)
{
    editor_t *editor = lv_event_get_user_data(event);
    explicit_bzero(editor, sizeof(*editor));
    free(editor);
}

static void finish(editor_t *editor, bool accept)
{
    wifi_keyboard_done_t done = editor->done;
    void *user = editor->user;
    char result[PASS_MAX + 1];
    if (accept) memcpy(result, editor->value, editor->len + 1);
    lv_obj_delete(editor->panel);
    done(accept ? result : NULL, user);
    explicit_bzero(result, sizeof(result));
}

static void show_input(editor_t *editor)
{
    unsigned len = editor->len;
    unsigned limit = editor->password ? PASS_MAX : SSID_MAX;
    bool valid = len >= (editor->password ? 8u : 1u) && strspn(editor->value, " ") != len;
    lv_obj_set_disabled(editor->ok, !valid);
    lv_label_set_text_fmt(editor->count, "%u/%u", len, limit);
    lv_obj_set_style_text_color(editor->count,
        lv_color_hex(len == limit ? UI_COLOR_WARN : UI_COLOR_CYAN), 0);

    /* Never send even the last passphrase character to LVGL. Keep the
     * newest characters visible when the input outgrows the display. */
    char mask[PASS_MAX + 1];
    memset(mask, '*', len);
    mask[len] = 0;
    const char *text = editor->password ? mask : editor->value;
    unsigned first = len, width = 0;
    while (first) {
        width += lv_font_get_glyph_width(&deneb_font_14, text[first - 1], text[first]);
        if (width > 300) break;
        --first;
    }
    lv_label_set_text(editor->field, text + first);
}

/* The first 40 buttons are in row order. Reuse all keys when switching
 * layouts. The period and hyphen stay next to the space bar. */
static void show_layout(editor_t *editor)
{
    static const char *const layouts[] = {
        "qwertyuiop" "asdfghjkl@" "zxcvbnm,/_",
        "QWERTYUIOP" "ASDFGHJKL@" "ZXCVBNM,/_",
        "!@#$%^&*()" "[]{}<>|\\/~" "`'\";:,?=+_"
    };
    const char *keys = layouts[editor->symbols ? 2 : editor->upper];
    for (int i = 0; i < 30; ++i) {
        lv_obj_t *key = lv_obj_get_child(editor->panel, i + 10);
        char label[] = {keys[i], 0};
        lv_label_set_text(lv_obj_get_child(key, 0), label);
    }
    lv_label_set_text(lv_obj_get_child(editor->mode, 0), editor->symbols ? "ABC" : "#+=");
    lv_obj_set_disabled(editor->shift, editor->symbols);
    lv_obj_set_state(editor->shift, LV_STATE_CHECKED, editor->upper && !editor->symbols);
}

static void press(lv_event_t *event)
{
    lv_obj_t *button = lv_event_get_current_target_obj(event);
    if (lv_obj_is_disabled(button)) return;
    editor_t *editor = lv_obj_get_user_data(lv_obj_get_parent(button));
    int action = (int)(uintptr_t)lv_event_get_user_data(event);
    switch (action) {
    case CANCEL:
    case ACCEPT:
        finish(editor, action == ACCEPT);
        return;
    case SHIFT:
        editor->upper = !editor->upper;
        show_layout(editor);
        return;
    case SYMBOLS:
        editor->symbols = !editor->symbols;
        show_layout(editor);
        return;
    case BACKSPACE:
        if (!editor->len) return;
        editor->value[--editor->len] = 0;
        break;
    default:
        if (editor->len >= (editor->password ? PASS_MAX : SSID_MAX)) return;
        editor->value[editor->len++] = action == SPACE ? ' ' :
            lv_label_get_text(lv_obj_get_child(button, 0))[0];
        break;
    }
    show_input(editor);
}

static lv_obj_t *key(lv_obj_t *panel, int x, int y, int w, const char *text, int action)
{
    ui_btn_variant_t style = action == ACCEPT ? UI_BTN_PRIMARY :
                             action == TEXT || action == SPACE ? UI_BTN_DEFAULT : UI_BTN_COOL;
    lv_obj_t *button = ui_create_btn(panel, w, 32, text, &deneb_font_16, style,
                                     press, (void *)(uintptr_t)action, NULL);
    lv_obj_set_style_pad_hor(button, 0, 0);
    lv_obj_set_pos(button, x, y);
    return button;
}

lv_obj_t *wifi_keyboard_open(lv_obj_t *parent, const char *title, bool password,
                             wifi_keyboard_done_t done, void *user)
{
    if (!parent || !title || !done) return NULL;
    editor_t *editor = calloc(1, sizeof(*editor));
    if (!editor) return NULL;
    editor->password = password;
    editor->done = done;
    editor->user = user;
    lv_obj_t *panel = editor->panel = ui_create_transparent_box(parent, 320, 240);
    lv_obj_set_user_data(panel, editor);
    lv_obj_add_event_cb(panel, destroy, LV_EVENT_DELETE, editor);
    lv_obj_set_style_bg_color(panel, lv_color_hex(UI_COLOR_BG), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(panel, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(panel, &deneb_font_14, 0);
    for (int i = 0; i < 40; ++i) {
        char label[] = {"1234567890"[i % 10], 0};
        key(panel, 1 + 32 * (i % 10), 62 + 36 * (i / 10), 30, label, TEXT);
    }
    editor->shift = key(panel, 1, 206, 45, LV_SYMBOL_UP, SHIFT);
    lv_obj_set_style_bg_color(editor->shift, lv_color_hex(UI_COLOR_PRIMARY), LV_STATE_CHECKED);
    editor->mode = key(panel, 48, 206, 55, "#+=", SYMBOLS);
    key(panel, 105, 206, 32, "-", TEXT);
    lv_obj_t *space = key(panel, 139, 206, 93, "", SPACE);
    lv_obj_t *mark = lv_obj_get_child(space, 0);
    lv_obj_set_size(mark, 26, 8);
    lv_obj_set_style_border_side(mark, LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(mark, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_border_width(mark, 2, 0);
    key(panel, 234, 206, 32, ".", TEXT);
    key(panel, 268, 206, 51, LV_SYMBOL_BACKSPACE, BACKSPACE);
    key(panel, 2, 2, 44, LV_SYMBOL_CLOSE, CANCEL);
    editor->ok = key(panel, 270, 2, 48, LV_SYMBOL_OK, ACCEPT);
    lv_obj_t *heading = lv_label_create(panel);
    lv_obj_set_pos(heading, 52, 10);
    lv_obj_set_width(heading, 150);
    lv_label_set_long_mode(heading, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(heading, title);
    editor->count = lv_label_create(panel);
    lv_obj_set_pos(editor->count, 208, 10);
    editor->field = lv_label_create(panel);
    lv_obj_set_pos(editor->field, 8, 39);
    show_layout(editor);
    show_input(editor);
    return panel;
}
