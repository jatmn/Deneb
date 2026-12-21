/* SPDX-License-Identifier: MPL-2.0 */
#include "ui_watch.h"
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* Only the UI thread starts/stops the observer. It publishes the next
 * expected progress tick, never a pointer to the screen or its data. */
static pthread_t observer;
static int wake = -1;
static atomic_bool stopping;
static _Atomic uint32_t expected;

void ui_watchdog_expect(uint32_t tick)
{
    atomic_store_explicit(&expected, tick, memory_order_relaxed);
}

typedef struct {
    ui_watch_t cooldown;
    bool reported;
} stall_t;

static bool stall_due(stall_t *state, uint32_t now, uint32_t tick)
{
    /* poll() accepts at most INT32_MAX ms. A future tick, including
     * one across the clock wrap, is still part of the scheduled wait. */
    uint32_t late = now - tick;
    if (late > INT32_MAX || late < 3000) {
        state->reported = false;
        return false;
    }
    if (state->reported || !ui_watch_due(&state->cooldown, now))
        return false;
    state->reported = true;
    return true;
}

static void report_stall(uint32_t tick)
{
    /* OpenWrt logd. Don't wait for a syslog lock held by the UI thread
     * or a full log socket, including while shutdown joins this worker. */
    _Static_assert((LOG_DAEMON | LOG_WARNING) == 28, "unexpected syslog priority");
    static const char message[] = "<28>deneb-ui: main loop stalled for at least 3 s";
    static const struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = "/dev/log"};
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return;
    if (!stopping && expected == tick)
        (void)sendto(fd, message, sizeof(message) - 1, 0, (const struct sockaddr *)&addr, sizeof(addr));
    close(fd);
}

static void *watch_loop(void *unused)
{
    (void)unused;
    struct pollfd stop = {.fd = wake, .events = POLLIN};
    stall_t state = {0};
    while (!stopping) {
        int rc = poll(&stop, 1, 1000);
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc != 0 || stopping)
            break;
        /* Read the deadline first. Even a maximum-length poll published
         * between samples must not appear late against an older clock. */
        uint32_t tick = expected;
        uint32_t now = monotonic_ms();
        if (tick == expected && stall_due(&state, now, tick))
            report_stall(tick);
    }
    return NULL;
}

void ui_watchdog_start(void)
{
    wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (wake >= 0) {
        stopping = false;
        ui_watchdog_expect(monotonic_ms());
        if (!pthread_create(&observer, NULL, watch_loop, NULL))
            return;
        close(wake);
        wake = -1;
    }
    syslog(LOG_WARNING, "main loop observer unavailable");
}

void ui_watchdog_stop(void)
{
    if (wake < 0)
        return;
    stopping = true;
    (void)eventfd_write(wake, 1);
    pthread_join(observer, NULL);
    close(wake);
    wake = -1;
}
