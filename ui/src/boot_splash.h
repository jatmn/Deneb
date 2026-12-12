/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_BOOT_SPLASH_H
#define DENEB_BOOT_SPLASH_H

typedef enum {
    DENEB_BOOT_TOUCH,
    DENEB_BOOT_SERVICE,
    DENEB_BOOT_SETTINGS
} deneb_boot_stage_t;

void deneb_boot_show(deneb_boot_stage_t stage);
void deneb_boot_finish(void);
#endif
