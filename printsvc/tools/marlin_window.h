/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_MARLIN_WINDOW_H
#define DENEB_MARLIN_WINDOW_H

#include <stddef.h>
#include <stdint.h>

/* Offline, read-only traces. No device, command-string or automatic retry API.
 * M105 bypasses ADVANCED_OK, so it cannot participate in this numbered window. */
typedef enum {
    DENEB_PROBE_REPLAY = 0,
    DENEB_PROBE_M114 = 114,
    DENEB_PROBE_M115 = 115
} deneb_probe_t;
enum { DENEB_PROBE_WINDOW = 2, DENEB_PROBE_BYTES = 24 };

typedef struct {
    uint32_t next, replay;
    unsigned count, limit;
    enum {
        DENEB_TRACE_CLOSED, DENEB_TRACE_OPEN, DENEB_WAIT_RESEND, DENEB_WAIT_TRAILER, DENEB_TRACE_REPLAY
    } phase;
    char frames[DENEB_PROBE_WINDOW][DENEB_PROBE_BYTES];
} deneb_marlin_window_t;

/* Begin only with a fresh, independently synchronized trace. Reset or a
 * conflicting replay request closes the old trace and discards its frames. */
deneb_marlin_window_t deneb_marlin_window_begin(int32_t first);

/* Return bytes including LF, excluding the terminating NUL. Zero means
 * blocked or invalid. An explicit REPLAY takes at most one retained frame. */
size_t deneb_marlin_window_frame(deneb_marlin_window_t *w, deneb_probe_t probe,
                                char *out, size_t capacity);
void deneb_marlin_window_observe(deneb_marlin_window_t *w, const char *data, size_t size);

#endif
