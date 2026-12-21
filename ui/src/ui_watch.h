/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_UI_WATCH_H
#define DENEB_UI_WATCH_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#ifndef _WIN32
#include <syslog.h>
#endif

#ifdef DENEB_UI_WATCHDOG
void ui_watchdog_start(void);
void ui_watchdog_expect(uint32_t tick);
void ui_watchdog_stop(void);
#else
#define ui_watchdog_start() ((void)0)
#define ui_watchdog_expect(tick) ((void)0)
#define ui_watchdog_stop() ((void)0)
#endif

static inline uint32_t monotonic_ms(void)
{
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

/* One gate per activity on the UI thread. Unsigned subtraction also
 * covers a 32-bit LVGL clock wrapping during an operation or cooldown. */
typedef struct {
    uint32_t last;
    bool used;
} ui_watch_t;

static inline bool ui_watch_due(ui_watch_t *gate, uint32_t now)
{
    if (gate->used && now - gate->last < 60000)
        return false;
    gate->last = now;
    gate->used = true;
    return true;
}

static inline void ui_watch_elapsed(ui_watch_t *gate, const char *activity,
                                    uint32_t start, uint32_t now)
{
    uint32_t elapsed = now - start;
    if (elapsed < 250 || !ui_watch_due(gate, now))
        return;
#ifndef _WIN32
    /* Only fixed activity names. Never log the page text or request. */
    syslog(LOG_WARNING, "slow %s %u ms", activity, (unsigned)elapsed);
#endif
}

#endif
