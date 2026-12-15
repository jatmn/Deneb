/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_UI_SCREEN_NOTICE_H
#define DENEB_UI_SCREEN_NOTICE_H

#include "print_record.h"
#include "update_notice.h"

#include <stdbool.h>

/* Once at startup, before the first screen. Records the running version. */
void notice_screen_check_update(void);
bool notice_screen_pending(void);

#endif
