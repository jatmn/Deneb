/* SPDX-License-Identifier: MPL-2.0 */
#include "../../common/tests/fixture_host.h"
#include "marlin_reply.h"

/* Synthetic records based on queue.cpp and gcode.cpp in
 * https://github.com/MarlinFirmware/Marlin/tree/1cd56c4ccd483045eb5a92c99e3ad3b5ab1bea6d/Marlin/src/gcode
 * The production Connect protocol has its own independent fixtures. */
static const struct {
    const char *record;
    deneb_marlin_reply_t expected;
} fixtures[] = {
    {"ok N257 P15 B3", {DENEB_MARLIN_ADVANCED_OK, true, 257, 15, 3}},
    {"ok N0 P0 B0\n", {DENEB_MARLIN_ADVANCED_OK, true, 0, 0, 0}},
    {"ok P0 B0", {DENEB_MARLIN_ADVANCED_OK, false, 0, 0, 0}},
    {"ok P11 B2\r\n", {DENEB_MARLIN_ADVANCED_OK, false, 0, 11, 2}},
    {"ok N+007 P2 B0", {DENEB_MARLIN_ADVANCED_OK, true, 7, 2, 0}},
    {"ok N-2147483648 P63 B255", {DENEB_MARLIN_ADVANCED_OK, true, INT32_MIN, 63, 255}},
    {"ok N2147483647 P1 B2", {DENEB_MARLIN_ADVANCED_OK, true, INT32_MAX, 1, 2}},
    {"Resend: -1\n", {DENEB_MARLIN_RESEND, true, -1, 0, 0}},
    {"ok\n", {.kind = DENEB_MARLIN_PLAIN_OK}},
    {"Resend: 0", {DENEB_MARLIN_RESEND, true, 0, 0, 0}},
    {"Resend: 65536", {DENEB_MARLIN_RESEND, true, 65536, 0, 0}},
    {"ok", {.kind = DENEB_MARLIN_PLAIN_OK}},
    {"start\n", {.kind = DENEB_MARLIN_START}},
    {"Error:checksum mismatch, Last Line: 1", {DENEB_MARLIN_LINE_ERROR, true, 1, 0, 0}},
    {"Error:No Checksum with line number, Last Line: 0", {DENEB_MARLIN_LINE_ERROR, true, 0, 0, 0}},
    {"Error:Line Number is not Last Line Number+1, Last Line: 256",
        {DENEB_MARLIN_LINE_ERROR, true, 256, 0, 0}},
    {"echo:busy: processing", {.kind = DENEB_MARLIN_PROCESSING}},
    {"echo:busy: paused for user", {.kind = DENEB_MARLIN_PAUSED_USER}},
    {"echo:busy: paused for input\r\n", {.kind = DENEB_MARLIN_PAUSED_INPUT}}
};

static void check(const char *data, size_t size, deneb_marlin_reply_t expected)
{
    deneb_marlin_reply_t reply = deneb_marlin_parse_reply(data, size);
    assert(reply.kind == expected.kind && reply.has_line == expected.has_line);
    assert(reply.line == expected.line);
    assert(reply.planner_free == expected.planner_free);
    assert(reply.command_free == expected.command_free);
}

int main(void)
{
    for (size_t i = 0; i < sizeof(fixtures) / sizeof(*fixtures); i++)
        check(fixtures[i].record, strlen(fixtures[i].record), fixtures[i].expected);

    const char *invalid[] = {
        "", "okay", "OK", " ok", "ok ", "ok\r", "ok T:24.1 /0", "ok N5",
        "ok P5", "ok B1", "ok N1 P1", "ok N P1 B2", "ok N+ P1 B2", "ok N--2 P1 B2",
        "ok N2-3 P1 B2", "ok N1 B2 P3", "ok P1 P2 B3", "ok P1 B2 B3",
        "ok N2147483648 P1 B2", "ok N-2147483649 P1 B2", "ok P64 B0",
        "ok P0 B256", "ok P-1 B0", "ok P1 B+2", "ok P1 B1.5", "ok P1 B0 ",
        "ok P01 B2", "ok P1 B00", "Resend: +2", "Resend: -0", "Resend: 01",
        "ok P2 B3\nok", "ok\n\n", "Resend: 5\nok\n", "Resend: 12x", "Resend: ",
        "Resend: N1", "Resend: 999999999999999999999999999", "rs N7",
        "busy: processing", "echo:busy: paused", "echo:busy: processing!",
        "Error:checksum mismatch, Last Line: 1x", "startup", "o010F93"
    };
    const deneb_marlin_reply_t unknown = {0};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++)
        check(invalid[i], strlen(invalid[i]), unknown);
    check(NULL, 1, unknown);
    check("ok", SIZE_MAX, unknown);
    check("ok\0 P1 B2", 9, unknown);
    const char raw[] = {'o', 'k', 'X'};
    check(raw, 2, (deneb_marlin_reply_t){.kind = DENEB_MARLIN_PLAIN_OK});
    check(raw, sizeof(raw), unknown);

    char padded[129];
    memset(padded, '0', sizeof(padded));
    memcpy(padded, "ok N", 4);
    memcpy(padded + 122, " P1 B2\n", 7);
    check(padded, 128, (deneb_marlin_reply_t){DENEB_MARLIN_ADVANCED_OK, true, 0, 1, 2});
    check(padded, sizeof(padded), unknown);
    return 0;
}
