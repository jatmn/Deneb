/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_WIFI_KEYBOARD_H
#define DENEB_WIFI_KEYBOARD_H

#include "lvgl.h"
#include <stdbool.h>

/* Open on a 320x240 parent such as lv_layer_top(). Supply a short localized
 * title, never a saved credential. The editor always starts empty.
 * The panel deletes itself before calling done. The value is borrowed until
 * done returns, or NULL for Cancel. Deleting the panel externally wipes it
 * without calling done. */
typedef void (*wifi_keyboard_done_t)(const char *value, void *user);
lv_obj_t *wifi_keyboard_open(lv_obj_t *parent, const char *title, bool password,
                             wifi_keyboard_done_t done, void *user);

#endif
