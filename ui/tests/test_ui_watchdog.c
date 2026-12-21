/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include <assert.h>
#include <fcntl.h>
#include <string.h>

/* Intercept the log destination even when the host has a system logger. */
#define sendto test_sendto
#include "../src/ui_watchdog.c"
#undef sendto

static int notified[2];

ssize_t test_sendto(int fd, const void *buf, size_t len, int flags,
                    const struct sockaddr *to, socklen_t size)
{
    const struct sockaddr_un *addr = (const struct sockaddr_un *)to;
    assert(size == sizeof(*addr) && addr->sun_family == AF_UNIX);
    assert(!strcmp(addr->sun_path, "/dev/log"));
    assert((fcntl(fd, F_GETFL) & O_NONBLOCK) && (fcntl(fd, F_GETFD) & FD_CLOEXEC));
    char message[80];
    int length = snprintf(message, sizeof(message), "deneb-ui[%d]: main loop stalled for at least 3 s",
                          (int)getpid());
    /* Priority, then the 16-byte timestamp logd drops, then the tag. */
    const char *line = buf;
    assert(flags == 0 && len == 20 + (size_t)length && !memcmp(line, "<28>", 4) && line[19] == ' ');
    assert(!memcmp(line + 20, message, (size_t)length));
    assert(write(notified[1], "!", 1) == 1);
    return (ssize_t)len;
}

int main(void)
{
    stall_t state = {0};
    uint32_t start = UINT32_MAX - 4000;
    /* A long poll crosses the clock wrap. An early wake replaces its
     * deadline before touch or status processing can stall. */
    assert(!stall_due(&state, start, start + INT32_MAX));
    assert(!stall_due(&state, start + 500, start + 9000));
    uint32_t early = start + 600;
    assert(!stall_due(&state, early + 2999, early));
    assert(stall_due(&state, early + 3000, early));
    assert(!stall_due(&state, early + 63000, early));

    /* Progress rearms the observer. A second stall shares the minute
     * throttle, including when the cooldown crosses the tick wrap. */
    state = (stall_t){0};
    assert(stall_due(&state, early + 3000, early));
    uint32_t resumed = early + 4000;
    assert(!stall_due(&state, resumed, resumed));
    assert(!stall_due(&state, early + 62999, resumed));
    assert(stall_due(&state, early + 63000, resumed));

    assert(pipe(notified) == 0);
    struct pollfd event = {.fd = notified[0], .events = POLLIN};
    ui_watchdog_start();
    assert(wake >= 0);
    uint32_t now = monotonic_ms();
    ui_watchdog_expect(now + 60000);
    report_stall(now); /* Progress after sampling cancels a stale report. */
    ui_watchdog_stop();
    assert(wake == -1);
    report_stall(now + 60000);
    assert(poll(&event, 1, 0) == 0);

    /* Block the main thread until the real observer reports the stall. */
    now = monotonic_ms();
    ui_watchdog_start();
    assert(poll(&event, 1, 10000) == 1);
    assert(monotonic_ms() - now >= 3000);
    ui_watchdog_expect(monotonic_ms());
    ui_watchdog_stop();
    assert(wake == -1);
    char buf[2];
    assert(read(notified[0], buf, sizeof(buf)) == 1);
    close(notified[0]);
    close(notified[1]);
    return 0;
}
