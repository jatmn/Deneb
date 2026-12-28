/* SPDX-License-Identifier: MPL-2.0 */
#include "../../common/tests/fixture_host.h"
#include "marlin_window.h"

/* Synthetic read-only transcripts for Marlin 2.1.2.8. Wire reference:
 * https://github.com/MarlinFirmware/Marlin/blob/1cd56c4ccd483045eb5a92c99e3ad3b5ab1bea6d/Marlin/src/gcode/queue.cpp#L473-L510 */
FIXTURE_ACTION(static void observe(deneb_marlin_window_t *w, const char *record),
               deneb_marlin_window_observe(w, record, strlen(record)))

static void expect(deneb_marlin_window_t *w, deneb_probe_t probe, const char *expected)
{
    char output[DENEB_PROBE_BYTES] = "old";
    assert(deneb_marlin_window_frame(w, probe, output, sizeof(output)) == strlen(expected));
    assert(!strcmp(output, expected));
}

FIXTURE_ACTION(static void expect_after_record(deneb_marlin_window_t *w, const char *record,
                                deneb_probe_t probe, const char *expected),
               OBSERVE_AFTER(observe(w, record), expect(w, probe, expected)))

static deneb_marlin_window_t full_window(void)
{
    deneb_marlin_window_t w = deneb_marlin_window_begin(1);
    expect(&w, DENEB_PROBE_M115, "N1 M115*39\n");
    FOR_EACH_TEXT(reply, "FIRMWARE_NAME:Marlin", "echo:busy: processing", "ok", "ok P15 B3", "ok N1 P4")
        observe(&w, reply);
    expect_after_record(&w, "ok N2 P15 B3", DENEB_PROBE_M114, "");
    expect_after_record(&w, "ok N1 P15 B3\n", DENEB_PROBE_M114, "N2 M114*37\n");
    expect(&w, DENEB_PROBE_M115, "N3 M115*37\n");
    EXPECT_AFTER(expect(&w, DENEB_PROBE_M114, ""), w.count == 2);
    return w;
}

static void backpressure(void)
{
    deneb_marlin_window_t w = full_window();
    observe(&w, "ok N3 P15 B3"); /* Out of order. */
    observe(&w, "ok N1 P15 B3"); /* Retired. */
    assert(w.count == 2);
    observe(&w, "ok N2 P15 B1"); /* One slot reserved for line 3. */
    expect_after_record(&w, "ok N2 P15 B3", DENEB_PROBE_M114, ""); /* Duplicate cannot raise the limit. */
    expect_after_record(&w, "ok N3 P1 B3", DENEB_PROBE_M114, "N4 M114*35\n");
    expect(&w, DENEB_PROBE_M115, "");
    expect_after_record(&w, "ok N4 P0 B3", DENEB_PROBE_M115, "");

    w = full_window();
    expect_after_record(&w, "ok N2 P15 B0", DENEB_PROBE_M115, "");
    expect_after_record(&w, "ok N3 P15 B2", DENEB_PROBE_M115, "N4 M115*34\n");
}

static void resend(void)
{
    deneb_marlin_window_t w = full_window();
    observe(&w, "Error:checksum mismatch, Last Line: 1");
    expect_after_record(&w, "ok", DENEB_PROBE_REPLAY, "");
    OBSERVE_AFTER(observe(&w, "Resend: 2"), expect_after_record(&w, "ok N2 P15 B3", DENEB_PROBE_REPLAY, ""));
    EXPECT_AFTER(observe(&w, "ok\r\n"), w.count == 2);
    expect(&w, DENEB_PROBE_REPLAY, "N2 M114*37\n");
    expect(&w, DENEB_PROBE_REPLAY, "");
    observe(&w, "ok N2 P15 B3");
    expect_after_record(&w, "ok N3 P15 B3", DENEB_PROBE_M115, ""); /* Not replayed yet. */
    expect(&w, DENEB_PROBE_REPLAY, "N3 M115*37\n");
    expect(&w, DENEB_PROBE_M115, "");
    expect_after_record(&w, "ok N3 P15 B2", DENEB_PROBE_M115, "N4 M115*34\n");

    w = full_window();
    observe(&w, "Resend: 3");
    expect_after_record(&w, "ok", DENEB_PROBE_REPLAY, ""); /* Resend never acknowledges line 2. */
    expect_after_record(&w, "ok N2 P15 B2", DENEB_PROBE_REPLAY, "N3 M115*37\n");
    observe(&w, "Resend: 3");
    EXPECT_AFTER(expect_after_record(&w, "ok", DENEB_PROBE_REPLAY, ""), w.phase == DENEB_TRACE_CLOSED);

    w = full_window();
    observe(&w, "Resend: 3");
    OBSERVE_AFTER(observe(&w, "ok"), expect_after_record(&w, "ok N2 P15 B0", DENEB_PROBE_REPLAY, ""));
    expect_after_record(&w, "start", DENEB_PROBE_M114, "");

    w = full_window();
    observe(&w, "Error:checksum mismatch, Last Line: 1");
    observe(&w, "Resend: 3"); /* Disagrees with Last Line. */
    assert(w.phase == DENEB_TRACE_CLOSED);
}

static void boundaries(void)
{
    FOR_EACH_TEXT(stop_reply, "start\r\n", "Error:Printer halted.", "Resend: 1",
                              "Resend: 4", "Resend: -1", "Resend: 2147483648",
                              "Error:checksum mismatch, Last Line: 2147483647") {
        deneb_marlin_window_t w = full_window();
        observe(&w, stop_reply);
        observe(&w, "ok");
        EXPECT_AFTER(observe(&w, "ok N2 P15 B3"), w.phase == DENEB_TRACE_CLOSED && !w.count);
        expect(&w, DENEB_PROBE_REPLAY, "");
        expect(&w, DENEB_PROBE_M115, "");
    }

    deneb_marlin_window_t w = deneb_marlin_window_begin(0);
    expect(&w, DENEB_PROBE_M114, "");
    w = deneb_marlin_window_begin(INT32_MAX);
    char tiny[8] = "old";
    assert(!deneb_marlin_window_frame(&w, DENEB_PROBE_M115, tiny, sizeof(tiny)) && !tiny[0]);
    expect(&w, (deneb_probe_t)105, "");
    expect(&w, DENEB_PROBE_M115, "N2147483647 M115*28\n");
    expect_after_record(&w, "ok N2147483647 P15 B3", DENEB_PROBE_M115, ""); /* No implicit wrap or line reset. */
}

int main(void)
{
    backpressure();
    resend();
    boundaries();
    return 0;
}
