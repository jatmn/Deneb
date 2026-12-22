/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_RAM_CHECKS_H
#define DENEB_RAM_CHECKS_H

#include "backend_comm.h"
#include <linux/input.h>

enum { RAM_POINTS = 5, RAM_POLL_MS = 20, RAM_HOLD_MS = 6500 };
typedef enum { RAM_LINK, RAM_TOUCH, RAM_SHORT, RAM_LONG, RAM_VERIFY, RAM_DONE } ram_step_t;
typedef struct {
    ram_step_t step;
    uint32_t started, last_ack_at, last_sample, edge, short_ms, long_ms;
    int ack, updates;
    int x, y, contacts, point, misses, max_dx, max_dy;
    uint32_t max_gap_ms;
    bool pressed, down, armed, high, interrupted;
} ram_checks_t;

extern const int ram_targets[RAM_POINTS][2];
/* A failed check returns the locale key of its message, NULL otherwise. */
const char *ram_check_status(ram_checks_t *c, const printer_state_t *s, uint32_t now);
const char *ram_check_touch(ram_checks_t *c, const struct input_event *e);
void ram_check_reset(ram_checks_t *c, bool high, uint32_t now);

#endif
