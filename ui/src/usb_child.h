/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_USB_CHILD_H
#define DENEB_USB_CHILD_H
#include <errno.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef DENEB_USB_TIMEOUT_MS
#define DENEB_USB_TIMEOUT_MS 4000
#endif

static inline long long usb_milliseconds(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return -1;
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* A numeric PID can be reused after a reap. On a waitpid failure use
 * waitid to reap an exited child or confirm we still own a live one.
 * If both calls fail, keep tracking it until ownership is clear. */
static inline void usb_child_wait_failed(pid_t *pending)
{
    siginfo_t info = {0};
    if (waitid(P_PID, *pending, &info, WEXITED | WNOHANG) < 0) {
        if (errno == ECHILD)
            *pending = 0;
    } else if (info.si_pid == *pending) {
        *pending = 0;
    } else {
        kill(*pending, SIGKILL);
    }
}

/* The worker owns pending until it publishes completion. After that the
 * UI can poll it. Never start a second child behind a blocked read. */
static inline bool usb_child_finished(pid_t *pending)
{
    if (!*pending)
        return true;
    pid_t child = waitpid(*pending, NULL, WNOHANG);
    if (child == *pending)
        *pending = 0;
    else if (!child)
        /* Both waits may have failed before we could signal this child. */
        kill(*pending, SIGKILL);
    else if (child < 0 && errno != EINTR)
        usb_child_wait_failed(pending);
    return !*pending;
}

static inline bool usb_child_wait(pid_t pid, pid_t *pending, const atomic_bool *cancel)
{
    long long start = usb_milliseconds();
    for (;;) {
        int status;
        pid_t child = waitpid(pid, &status, WNOHANG);
        if (child == pid)
            return WIFEXITED(status) && !WEXITSTATUS(status);
        if (child < 0 && errno != EINTR) {
            *pending = pid;
            usb_child_wait_failed(pending);
            return false;
        }
        long long now = usb_milliseconds();
        if (start < 0 || now < start || now - start >= DENEB_USB_TIMEOUT_MS ||
            (cancel && atomic_load(cancel)))
            break;
        usleep(10000);
    }
    kill(pid, SIGKILL);
    *pending = pid;
    for (int i = 0; i < 10 && !usb_child_finished(pending); ++i)
        usleep(5000);
    return false;
}
#endif
