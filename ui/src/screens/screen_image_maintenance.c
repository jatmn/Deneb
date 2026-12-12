/* SPDX-License-Identifier: MPL-2.0
 * Development image. Do not link the legacy archive executor or firstboot
 * reset into the image while recovery and signed installation are unproven.
 */
#include "screen_mgr.h"
#include "ui_theme.h"

static lv_obj_t *unavailable(void)
{
    lv_obj_t *screen = ui_create_screen(10, 0, false);
    lv_obj_t *label = lv_label_create(screen);
    lv_label_set_text(label, "Updates and factory reset are disabled on this test image.");
    lv_obj_set_width(label, 268);
    lv_obj_set_style_text_font(label, &deneb_font_16, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(UI_COLOR_DANGER), 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(label);
    return screen;
}

const screen_ops_t screen_factory_reset = {
    .name = "settings.factory_reset", .create = unavailable, .show_back = true,
};
const screen_ops_t screen_update = {
    .name = "maintenance.update_firmware", .create = unavailable, .show_back = true,
};
