/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_HISTORY_QUEUE_H
#define DENEB_HISTORY_QUEUE_H

#include "print_history.h"
#include <stdbool.h>
#include <time.h>

/* Owned by the status subscriber. The queue is volatile, bounded and only
 * replays completions against the receipt pinned for the original print. */
void history_queue_begin(void);
void history_queue_finish(const deneb_print_history_entry_t *entry);
/* Changes once per asynchronous retirement, including an approval loss. */
unsigned history_queue_retry(time_t now);
void history_queue_close(void);
unsigned history_queue_pending(void);
bool history_queue_flushing(void);
/* Cumulative for this API session, even after the queue drains. */
unsigned history_queue_overflow_dropped(void);
unsigned history_queue_approval_dropped(void);
bool history_queue_unconfirmed(void);

#endif
