/* SPDX-License-Identifier: MPL-2.0 */
#include "marlin_reply.h"

#include <string.h>

typedef struct {
    const char *p, *end;
} cursor_t;

static bool take(cursor_t *s, const char *token)
{
    size_t len = strlen(token);
    if ((size_t)(s->end - s->p) < len || memcmp(s->p, token, len))
        return false;
    s->p += len;
    return true;
}

typedef enum { ECHOED_LINE, REQUESTED_LINE, FREE_SLOTS } number_kind_t;

/* Only the echoed N retains a plus sign or leading zeros. Marlin prints
 * Resend and slot counts in decimal. Use the AVR's 32-bit long range. */
static bool number(cursor_t *s, number_kind_t kind, int32_t *out)
{
    bool negative = kind != FREE_SLOTS && take(s, "-");
    if (kind == ECHOED_LINE && !negative)
        take(s, "+");
    const char *start = s->p;
    int64_t value = 0;
    while (s->p != s->end && *s->p >= '0' && *s->p <= '9') {
        value = value * 10 + (*s->p++ - '0');
        if (value > (int64_t)INT32_MAX + negative)
            return false;
    }
    if (s->p == start)
        return false;
    if (kind != ECHOED_LINE && *start == '0' && (negative || s->p != start + 1))
        return false;
    *out = (int32_t)(negative ? -value : value);
    return true;
}

deneb_marlin_reply_t deneb_marlin_parse_reply(const char *data, size_t size)
{
    const deneb_marlin_reply_t unknown = {0};
    if (!data || !size || size > 128)
        return unknown;
    if (data[size - 1] == '\n') {
        --size;
        if (size && data[size - 1] == '\r')
            --size;
    }
    cursor_t s = {data, data + size};
    deneb_marlin_reply_t reply = {0};
    if (take(&s, "ok")) {
        if (s.p == s.end)
            return (deneb_marlin_reply_t){.kind = DENEB_MARLIN_PLAIN_OK};
        reply.kind = DENEB_MARLIN_ADVANCED_OK;
        reply.has_line = take(&s, " N");
        if (reply.has_line && !number(&s, ECHOED_LINE, &reply.line))
            return unknown;

        /* Planner::moves_free reserves one of at most 64 blocks. The
         * command ring uses byte indices. Never clamp an impossible report. */
        int32_t planner, commands;
        if (!take(&s, " P") || !number(&s, FREE_SLOTS, &planner) || planner > 63 ||
            !take(&s, " B") || !number(&s, FREE_SLOTS, &commands) || commands > UINT8_MAX)
            return unknown;
        reply.planner_free = (uint8_t)planner;
        reply.command_free = (uint8_t)commands;
    } else if (take(&s, "Resend: ")) {
        if (!number(&s, REQUESTED_LINE, &reply.line))
            return unknown;
        reply.kind = DENEB_MARLIN_RESEND;
        reply.has_line = true;
    } else if (take(&s, "Error:checksum mismatch, Last Line: ") ||
               take(&s, "Error:No Checksum with line number, Last Line: ") ||
               take(&s, "Error:Line Number is not Last Line Number+1, Last Line: ")) {
        if (!number(&s, REQUESTED_LINE, &reply.line))
            return unknown;
        reply.kind = DENEB_MARLIN_LINE_ERROR;
        reply.has_line = true;
    } else if (take(&s, "start"))
        reply.kind = DENEB_MARLIN_START;
    else if (take(&s, "echo:busy: processing"))
        reply.kind = DENEB_MARLIN_PROCESSING;
    else if (take(&s, "echo:busy: paused for user"))
        reply.kind = DENEB_MARLIN_PAUSED_USER;
    else if (take(&s, "echo:busy: paused for input"))
        reply.kind = DENEB_MARLIN_PAUSED_INPUT;
    return s.p == s.end ? reply : unknown;
}
