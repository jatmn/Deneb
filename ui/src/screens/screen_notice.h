/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_UI_SCREEN_NOTICE_H
#define DENEB_UI_SCREEN_NOTICE_H

#include "print_record.h"
#include "update_notice.h"

#include <stdbool.h>

/* Once at startup, before the first screen. Records the running version. */
void notice_screen_check_update(void);
bool notice_screen_pending(void);
/* True after a navigation change. Call only on the main UI thread. */
bool plate_screen_poll(const char *current);
/* Open a new controller fault or file refusal once. True after a navigation
 * change and while its page is open, so that no other prompt covers it. */
bool fault_screen_poll(const char *current);
/* The visible page shows the reported fault, or this refusal if not zero. */
void fault_report_shown(uint64_t refusal);
/* Poll only while the real notice is the visible screen. */
bool notice_screen_close_if_cleared(void);

#endif
