/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_UI_WATCH_H
#define DENEB_UI_WATCH_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#ifndef _WIN32
#include <stdarg.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <syslog.h>
#include <unistd.h>

#ifndef DENEB_UI_LOG_SOCKET
#define DENEB_UI_LOG_SOCKET "/dev/log"
#endif

/* The header syslog() writes after openlog("deneb-ui", LOG_PID, LOG_DAEMON),
 * RFC 3164 timestamp included. OpenWrt logd drops the 16 bytes after the
 * priority when the 16th is a space; without the timestamp that would be
 * the tag itself for a four-digit PID. Fixed English month names, as the
 * format requires, whatever the locale. */
static inline int ui_watch_log_header(char *dst, size_t size, int pid, time_t now)
{
    static const char months[12][4] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    struct tm tm;
    if (!gmtime_r(&now, &tm) || tm.tm_mon < 0 || tm.tm_mon > 11)
        return -1;
    return snprintf(dst, size, "<%d>%s %2d %02d:%02d:%02d deneb-ui[%d]: ", LOG_DAEMON | LOG_WARNING,
                    months[tm.tm_mon], tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, pid);
}

/* A warning for OpenWrt logd. Never wait for the syslog lock or room in a
 * busy logger's queue: drop the warning instead, so touch input and status
 * updates carry on. */
__attribute__((format(printf, 1, 2)))
static inline void ui_watch_warn(const char *format, ...)
{
    static const struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = DENEB_UI_LOG_SOCKET};
    char line[160];
    int size = ui_watch_log_header(line, sizeof(line), (int)getpid(), time(NULL));
    if (size < 0 || (size_t)size >= sizeof(line))
        return;
    va_list args;
    va_start(args, format);
    int text = vsnprintf(line + size, sizeof(line) - (size_t)size, format, args);
    va_end(args);
    if (text < 0)
        return;
    size_t length = (size_t)size + (size_t)text;
    if (length >= sizeof(line))
        length = sizeof(line) - 1;
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return;
    (void)sendto(fd, line, length, 0, (const struct sockaddr *)&addr, sizeof(addr));
    close(fd);
}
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
    ui_watch_warn("slow %s %u ms", activity, (unsigned)elapsed);
#endif
}

#endif
