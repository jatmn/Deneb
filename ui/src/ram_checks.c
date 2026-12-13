/* SPDX-License-Identifier: MPL-2.0 */
#include "ram_checks.h"
#include "drivers/touch_driver.h"

#include <stdio.h>
#include <stdlib.h>

const int ram_targets[RAM_POINTS][2] = {
    {25, 25}, {294, 25}, {160, 120}, {25, 214}, {294, 214}
};

/* A live subscriber alone does not establish controller communication.
 * Require advancing controller acknowledgements before and after the checks. */
const char *ram_check_status(ram_checks_t *c, const printer_state_t *s, uint32_t now)
{
    if (now - c->started >= 180000)
        return "Check timed out";
    if (s->has_error)
        return "Check controller status";
    if (!s->connected || now - s->last_update_ms >= DENEB_STATUS_STALE_MS)
        return "Status unavailable";
    if (deneb_status_state_manual_busy(s) || s->is_printing || s->is_paused || s->native_active ||
        s->nozzle_temp_set != 0 || s->bed_temp_set != 0)
        return "Printer is not idle";
    if (s->nozzle_temp_missing || s->bed_temp_missing ||
        !(s->nozzle_temp_cur > 0 && s->nozzle_temp_cur < 50 &&
          s->bed_temp_cur > 0 && s->bed_temp_cur < 50))
        return "Check temperatures";
    if (s->flow_ack < 0 || s->flow_ack < c->ack || now - c->last_ack_at >= DENEB_STATUS_STALE_MS)
        return "Controller link interrupted";
    if (s->flow_ack > c->ack) {
        c->ack = s->flow_ack;
        c->updates++;
        c->last_ack_at = now;
        if (c->step == RAM_LINK) c->step = RAM_TOUCH;
        else if (c->step == RAM_VERIFY) c->step = RAM_DONE;
    }
    return NULL;
}

/* Observe the kernel reports independently of LVGL, which can coalesce a
 * drag into one pointer update. Keep the first point even if it missed. */
const char *ram_check_touch(ram_checks_t *c, const struct input_event *e)
{
    if (e->type == EV_ABS) {
        if (e->code == ABS_X) c->x = e->value;
        if (e->code == ABS_Y) c->y = e->value;
        if (e->code == ABS_MT_TRACKING_ID) {
            c->contacts += e->value < 0 ? -1 : 1;
            if (c->contacts < 0 || c->contacts > 1) return "Use one finger";
        }
    } else if (e->type == EV_KEY && e->code == BTN_TOUCH) {
        c->pressed = e->value != 0;
    } else if (e->type == EV_SYN && e->code == SYN_DROPPED) {
        return "Touch reports lost";
    } else if (e->type == EV_SYN && e->code == SYN_REPORT && c->down != c->pressed) {
        if (c->step != RAM_TOUCH || c->point >= RAM_POINTS)
            return "Unexpected touch";
        if (c->contacts != (int)c->pressed || c->x < 0 || c->x > TOUCH_RAW_MAX_X ||
            c->y < 0 || c->y > TOUCH_RAW_MAX_Y)
            return "Check touch report";
        c->down = c->pressed;
        if (c->down) {
            int x, y;
            touch_map_point(c->x, c->y, &x, &y);
            int dx = x - ram_targets[c->point][0], dy = y - ram_targets[c->point][1];
            if (abs(dx) > 15 || abs(dy) > 15) c->misses++;
            if (abs(dx) > c->max_dx) c->max_dx = abs(dx);
            if (abs(dy) > c->max_dy) c->max_dy = abs(dy);
            fprintf(stderr, "ram-check tap=%d raw=%d,%d mapped=%d,%d error=%d,%d\n",
                    c->point + 1, c->x, c->y, x, y, dx, dy);
        } else if (++c->point == RAM_POINTS) {
            c->step = RAM_SHORT;
        }
    }
    return NULL;
}

/* Arm only after observing release. Discard a partial pulse across a
 * sampling gap or a screen transition, including an initially held key. */
void ram_check_reset(ram_checks_t *c, bool high, uint32_t now)
{
    if (c->step != RAM_SHORT && c->step != RAM_LONG) return;
    uint32_t observed_high = c->last_sample - c->edge;
    uint32_t gap = now - c->last_sample;
    if (c->armed && gap > c->max_gap_ms) c->max_gap_ms = gap;
    if (c->armed && gap > 100) {
        if (high || c->high) c->interrupted = true;
        c->armed = false;
        c->high = false;
    }
    c->last_sample = now;
    if (!c->armed) {
        c->armed = !high;
        return;
    }
    if (high == c->high) return;
    c->high = high;
    if (high) {
        c->interrupted = false;
        c->edge = now;
        return;
    }
    uint32_t elapsed = now - c->edge;
    fprintf(stderr, "ram-check reset_ms=%u\n", (unsigned)elapsed);
    if (c->step == RAM_SHORT && elapsed >= 50 && elapsed < 3000) {
        c->short_ms = elapsed;
        c->step = RAM_LONG;
        c->armed = false;
    } else if (c->step == RAM_LONG && observed_high >= RAM_HOLD_MS) {
        c->long_ms = elapsed;
        c->step = RAM_VERIFY;
    }
}
