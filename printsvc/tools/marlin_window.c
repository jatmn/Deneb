/* SPDX-License-Identifier: MPL-2.0 */
#include "marlin_window.h"
#include "marlin_reply.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

deneb_marlin_window_t deneb_marlin_window_begin(int32_t first)
{
    if (first < 1)
        return (deneb_marlin_window_t){0};
    /* One probe before the first numbered report supplies P and B. */
    return (deneb_marlin_window_t){.next = (uint32_t)first, .limit = 1, .phase = DENEB_TRACE_OPEN};
}

static bool format(char frame[DENEB_PROBE_BYTES], uint32_t line, deneb_probe_t probe)
{
    if (probe != DENEB_PROBE_M114 && probe != DENEB_PROBE_M115)
        return false;
    int n = snprintf(frame, DENEB_PROBE_BYTES, "N%" PRIu32 " M%u", line, (unsigned)probe);
    if (n <= 0 || n >= DENEB_PROBE_BYTES)
        return false;
    unsigned checksum = 0;
    for (int i = 0; i < n; ++i)
        checksum ^= (unsigned char)frame[i];
    size_t room = DENEB_PROBE_BYTES - (size_t)n;
    int tail = snprintf(frame + n, room, "*%u\n", checksum);
    return tail > 0 && (size_t)tail < room;
}

size_t deneb_marlin_window_frame(deneb_marlin_window_t *w, deneb_probe_t probe,
                                char *out, size_t capacity)
{
    if (!out || !capacity)
        return 0;
    out[0] = '\0';
    if (!w || !w->limit)
        return 0;
    char frame[DENEB_PROBE_BYTES] = {0};
    if (probe == DENEB_PROBE_REPLAY) {
        /* Older commands must have their own ACK. Replay one at a time. */
        if (w->phase != DENEB_TRACE_REPLAY || !w->count || w->replay != w->next - w->count)
            return 0;
        memcpy(frame, w->frames[0], sizeof(frame));
    } else if (w->phase != DENEB_TRACE_OPEN || w->count >= w->limit ||
               w->next > INT32_MAX || !format(frame, w->next, probe))
        return 0;

    size_t size = strlen(frame);
    if (size >= capacity)
        return 0;
    memcpy(out, frame, size + 1);
    if (probe == DENEB_PROBE_REPLAY)
        ++w->replay;
    else {
        memcpy(w->frames[w->count++], frame, sizeof(frame));
        ++w->next;
    }
    return size;
}

void deneb_marlin_window_observe(deneb_marlin_window_t *w, const char *data, size_t size)
{
    if (!w || w->phase == DENEB_TRACE_CLOSED || !data)
        return;
    deneb_marlin_reply_t r = deneb_marlin_parse_reply(data, size);
    uint32_t first = w->next - w->count;
    if (r.kind == DENEB_MARLIN_LINE_ERROR || r.kind == DENEB_MARLIN_RESEND) {
        /* Last Line reflects RX admission only. Do not retire anything.
         * A second request during recovery could cause an unbounded loop. */
        bool error = r.kind == DENEB_MARLIN_LINE_ERROR;
        int64_t requested = (int64_t)r.line + error;
        bool expected = !error && w->phase == DENEB_WAIT_RESEND && requested == w->replay;
        if (requested < first || requested >= w->next ||
            (w->phase != DENEB_TRACE_OPEN && !expected)) {
            *w = (deneb_marlin_window_t){0};
            return;
        }
        w->replay = (uint32_t)requested;
        w->phase = error ? DENEB_WAIT_RESEND : DENEB_WAIT_TRAILER;
    } else if (r.kind == DENEB_MARLIN_START ||
               (r.kind == DENEB_MARLIN_UNKNOWN &&
                (size > PTRDIFF_MAX || (size >= 6 && !memcmp(data, "Error:", 6)) ||
                 (size >= 7 && !memcmp(data, "Resend:", 7))))) {
        *w = (deneb_marlin_window_t){0};
    } else if (r.kind == DENEB_MARLIN_PLAIN_OK && w->phase == DENEB_WAIT_TRAILER) {
        w->phase = DENEB_TRACE_REPLAY;
    } else if (r.kind == DENEB_MARLIN_ADVANCED_OK && r.has_line && r.line > 0 &&
               w->count && (uint32_t)r.line == first && first != w->replay) {
        --w->count;
        memmove(w->frames, w->frames + 1, w->count * sizeof(w->frames[0]));
        if (!w->count) {
            w->phase = DENEB_TRACE_OPEN;
            w->replay = 0;
        }
        /* Reserve room for all still-outstanding probes, even if the
         * controller has already counted some of them in its report. */
        w->limit = r.planner_free < r.command_free ? r.planner_free : r.command_free;
        if (w->limit > DENEB_PROBE_WINDOW)
            w->limit = DENEB_PROBE_WINDOW;
    }
}
