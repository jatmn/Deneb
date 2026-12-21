/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_MARLIN_REPLY_H
#define DENEB_MARLIN_REPLY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Offline observations of Marlin 2.1.2.8 queue and keepalive records.
 * A bare ok also follows Resend. Never infer acceptance or credits from it. */
typedef enum {
    DENEB_MARLIN_UNKNOWN,
    DENEB_MARLIN_PLAIN_OK,
    DENEB_MARLIN_ADVANCED_OK,
    DENEB_MARLIN_RESEND,
    DENEB_MARLIN_PROCESSING,
    DENEB_MARLIN_PAUSED_USER,
    DENEB_MARLIN_PAUSED_INPUT,
    DENEB_MARLIN_START,
    DENEB_MARLIN_LINE_ERROR
} deneb_marlin_reply_kind_t;

typedef struct {
    deneb_marlin_reply_kind_t kind;
    bool has_line;
    int32_t line; /* Echoed N, requested resend, or Last Line in a queue error. */
    uint8_t planner_free, command_free; /* Both valid only for ADVANCED_OK. */
} deneb_marlin_reply_t;

/* One complete record of up to 128 bytes, including any LF or CRLF.
 * Unrecognized records (including M105 heater reports), malformed or
 * overlong inputs return UNKNOWN with no fields. No stream state or I/O. */
deneb_marlin_reply_t deneb_marlin_parse_reply(const char *data, size_t size);

#endif
