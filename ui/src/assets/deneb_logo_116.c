/* SPDX-License-Identifier: MPL-2.0
 * Home artwork from assets/branding/deneb-mark.svg. See the branding README.
 */
#if defined(LV_LVGL_H_INCLUDE_SIMPLE)
#include "lvgl.h"
#elif defined(LV_LVGL_H_INCLUDE_SYSTEM)
#include <lvgl.h>
#elif defined(LV_BUILD_TEST)
#include "../lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif

#ifndef LV_ATTRIBUTE_MEM_ALIGN
#define LV_ATTRIBUTE_MEM_ALIGN
#endif

#ifndef LV_ATTRIBUTE_LARGE_CONST
#define LV_ATTRIBUTE_LARGE_CONST
#endif

static const
LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST
uint8_t deneb_logo_116_map[] = {
#include "deneb_logo_116.inc"
};
_Static_assert(sizeof(deneb_logo_116_map) == 116 * 116 * 2, "Expected a 116x116 RGB565 logo");

const lv_image_dsc_t deneb_logo_116 = {
  .header = {
    .magic = LV_IMAGE_HEADER_MAGIC,
    .cf = LV_COLOR_FORMAT_RGB565,
    .flags = 0,
    .w = 116,
    .h = 116,
    .stride = 232,
    .reserved_2 = 0,
  },
  .data_size = sizeof(deneb_logo_116_map),
  .data = deneb_logo_116_map,
  .reserved = NULL,
};
