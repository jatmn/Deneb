/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_STATUS_MONITOR_H
#define DENEB_STATUS_MONITOR_H

#include "service.h"

typedef struct {
    long long retry_at_ms;
    int retry_delay_ms;
    long long head_deadline_ms;
    long long bed_deadline_ms;
} deneb_status_monitor_t;

/* Start with a zeroed monitor. Return true to publish a transition now. */
bool deneb_status_monitor_poll(deneb_status_monitor_t *monitor,
                               deneb_print_service_t *svc,
                               long long now_ms, bool poll_error);

#endif
