/* SPDX-License-Identifier: MPL-2.0 */
/* The print service starts while the controller still heats for the one
 * before it, and may still run a long move. Both end first, no other command
 * is sent, and nothing that heats or moves is accepted until the controller has
 * confirmed that the heaters are off. */
#include "command_format.h"
#include "fake_connect.h"
#include "status_state.h"

static fake_connect_t f;
static deneb_print_service_t svc;

/* No job waits, so nothing else keeps CHECK_COLD from its answer. */
deneb_pending_job_file_state_t __wrap_deneb_pending_job_file_state_default(void)
{
    return DENEB_PENDING_JOB_ABSENT;
}

/* As main() starts it, with a controller that has counted this far. */
static void start(unsigned next, double nozzle, double bed)
{
    fake_start(&f, &svc);
    f.next = next;
    f.target[FAKE_NOZZLE] = nozzle;
    f.target[FAKE_BED] = bed;
    fake_heat(&f); /* a cold one stays at room temperature */
    svc.startup_heat_off = true;
    svc.plate_directory = "."; /* an interrupted print is still on the plate */
    svc.status.plate_id = 7;
    svc.startup_status_probe_pending = svc.firmware_probe_pending = 1;
}

/* The answers that let somebody restart the printer, format the card or take
 * the next print. The Web tells "stale" from an error. */
static const char *const questions[] = {
    "CHECK_COLD<{}", "CHECK_IDLE<{}", "CHECK_IDLE<{\"format\":true}", "PLATE_CLEAR<{\"id\":\"7\"}",
};

static const char *const stops[] = {
    "ABORT<{}", "ABORT<{\"uuid\":\"11111111-2222-4333-8aaa-bbbbbbbbbbbb\"}",
};

/* Everything that could heat or move waits, and the printer is not idle: moves
 * of the last job may still run, also with cold heaters. */
static void check_refused(void)
{
    static const char *const frames[] = {
        "JOB<{\"file\":\"sample.gcode\"}", "GCODE<[\"M104 S200\"]",
        "MACRO<{\"macro\":\"preheat\"}", "RESUME<{}",
    };
    char reply[256];
    for (size_t i = 0; i < sizeof(frames) / sizeof(frames[0]); ++i) {
        assert(fake_send(&svc, frames[i], reply, sizeof(reply)) < 0);
        assert(strstr(reply, "switching off heaters after a restart, try again"));
    }
    for (size_t i = 0; i < sizeof(questions) / sizeof(questions[0]); ++i) {
        assert(fake_send(&svc, questions[i], reply, sizeof(reply)) < 0);
        assert(i == 3 || deneb_command_reply_result(reply, strlen(reply)) == DENEB_COMMAND_STALE);
    }
    /* Pause does not wait for a print that prepares: there is none. */
    assert(fake_send(&svc, "PAUSE<{}", reply, sizeof(reply)) < 0);
    assert(strstr(reply, "no active print to pause"));
    assert(deneb_command_reply_result(reply, strlen(reply)) != DENEB_COMMAND_PREPARING);
    /* Stop needs nothing more, also from a client that still shows the last
     * print. The reply says that nothing was stopped: a waiting job stays. */
    unsigned sent = svc.flow.sent_count;
    for (size_t i = 0; i < 2; ++i) {
        assert(!fake_send(&svc, stops[i], reply, sizeof(reply)) && !svc.abort_cleanup_pending);
        assert(deneb_command_reply_result(reply, strlen(reply)) == DENEB_COMMAND_NOTHING_STOPPED);
        assert(svc.flow.sent_count == sent && strstr(reply, "switching off heaters"));
    }
}

/* What a client makes of the status that the service publishes now. */
static bool looks_ready(void)
{
    deneb_backend_status_state_t s;
    char payload[1536], retained[128] = "";
    deneb_status_state_init(&s);
    deneb_print_service_refresh_diagnostics(&svc);
    assert(!svc.status.pause_unavailable);
    assert(deneb_status_serialize_payload(&svc.status, payload, sizeof(payload)) > 0);
    assert(!deneb_status_state_apply_json(&s, NULL, payload, retained, sizeof(retained), NULL, 1));
    const char *label = deneb_print_status_label_with_req(
        s.connected, s.has_error, s.is_paused, s.is_printing, s.current_req, s.native_active);
    const char *cura = deneb_print_cluster_printer_status_label(label);
    deneb_print_display_state_t panel = deneb_print_display_state_with_req(
        s.connected, s.has_error, s.is_paused, s.is_printing, 0, 0, s.time_total, s.current_req);
    /* No client may take it for a print. The plate that waits stays known,
     * and Stop stays while a target is on. */
    assert(!s.is_printing && !s.is_paused && !s.native_active && !s.has_error);
    assert(strcmp(cura, "printing") && panel != DENEB_PRINT_DISPLAY_STATE_PRINTING);
    bool hot = s.nozzle_temp_set || s.bed_temp_set;
    assert(s.native_stop_allowed == hot && (hot || s.plate_id == 7));
    s.plate_id = 0; /* it alone would hold back the next print */
    bool ready = deneb_status_state_print_start_allowed(&s);
    assert(ready == !deneb_status_state_manual_busy(&s));
    assert(ready == deneb_status_state_heater_allowed(&s));
    assert(ready == !strcmp(label, "idle") && ready == !strcmp(cura, "idle"));
    assert(ready == (panel == DENEB_PRINT_DISPLAY_STATE_IDLE));
    return ready;
}

/* The heaters are off, and the service has said so, within this time. The
 * filament of a load would no longer melt, so the move has ended too. */
static void wait_off(long long limit)
{
    long long began = fake_now_ms;
    while (svc.startup_heat_off) {
        check_refused();
        assert(!svc.status.fault && svc.status.state != DENEB_PRINT_STATE_ERROR);
        assert(fake_now_ms - began < limit);
        fake_turn(&f, &svc, 10);
        assert(looks_ready() == !svc.startup_heat_off);
    }
    assert(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]);
    assert(!svc.status.head_t_set && !svc.status.bed_t_set && !svc.status.heat_off_id);
    for (size_t i = 0; i < f.count; ++i)
        assert(!strcmp(f.log[i], "M104 S0") || !strcmp(f.log[i], "M140 S0") ||
               !strcmp(f.log[i], "M401"));
    assert(fake_find(&f, 0, "M401") < f.count);
}

/* From here on the service works as usual: a new target stays. */
static void check_ready(void)
{
    char reply[256];
    size_t from = f.count;
    f.current[FAKE_NOZZLE] = f.current[FAKE_BED] = 24;
    for (int i = 0; i < 150; ++i)
        fake_turn(&f, &svc, 10);
    for (size_t i = 0; i < sizeof(questions) / sizeof(questions[0]); ++i)
        assert(!fake_send(&svc, questions[i], reply, sizeof(reply)));
    assert(f.count == from && svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(!svc.startup_status_probe_pending);
    assert(!fake_send(&svc, "GCODE<[\"M104 S180\"]", reply, sizeof(reply)));
    for (int i = 0; i < 1000; ++i)
        fake_turn(&f, &svc, 10);
    assert(f.target[FAKE_NOZZLE] == 180 && fake_find(&f, from, "M104 S0") == f.count);
    assert(svc.status.state == DENEB_PRINT_STATE_MANUAL_HEATING && !svc.status.fault);
    /* Stop ends the heating, but not in place of another print. */
    assert(fake_send(&svc, stops[1], reply, sizeof(reply)) < 0);
    assert(deneb_command_reply_result(reply, strlen(reply)) == DENEB_COMMAND_STALE);
    assert(!fake_send(&svc, stops[0], reply, sizeof(reply)) && svc.abort_cleanup_pending);
    assert(!deneb_command_reply_result(reply, strlen(reply)));
}

static void test_start(void)
{
    /* After a job, after a preheat, and cold. The count can stand anywhere,
     * also at a number that the first packets use. */
    static const unsigned next[] = {0, 1, 2, 3, 37, 254};
    static const double heat[][2] = {{210, 60}, {180, 0}, {0, 60}, {0, 0}};
    for (size_t i = 0; i < sizeof(next) / sizeof(next[0]); ++i) {
        for (size_t h = 0; h < sizeof(heat) / sizeof(heat[0]); ++h) {
            start(next[i], heat[h][0], heat[h][1]);
            wait_off(5000);
            check_ready();
            fake_stop(&f, &svc);
        }
    }
}

/* A print was cut short, and its last moves still run. */
static void start_full(unsigned next, unsigned places)
{
    start(next, 210, 60);
    f.moves = 15;
    for (int turn = 0; turn < 1000; ++turn)
        fake_turn(&f, &svc, 10);
    if (f.moves) {
        f.moves = 15 - (places ? places : 15);
        fake_answer(&f, "", 'q', 0); /* it reports the first free places */
    }
}

static void test_full_planner(void)
{
    /* From 3 on it takes none of the first commands. Below, M401 can be right by
     * chance and drops the moves at once. */
    static const unsigned next[] = {0, 1, 2, 3, 37, 254};
    for (size_t i = 0; i < 4 * sizeof(next) / sizeof(next[0]); ++i) {
        start_full(next[i / 4], i % 4);
        assert(!f.count == (next[i / 4] > 2));
        wait_off(10000);
        check_ready();
        fake_stop(&f, &svc);
    }
}

/* The report that names the expected number is unreadable at first. Then only
 * the request to resend arrives, which also confirms what came before. */
static void test_garbled_number(void)
{
    for (unsigned i = 0; i < 6 * 8; ++i) {
        start(i / 8, i % 2 ? 210 : 0, i % 2 ? 60 : 0);
        f.garbled = 1 + i % 8 / 2;
        wait_off(20000);
        check_ready();
        fake_stop(&f, &svc);
    }
}

/* The commands go out one or two at a time, and one of them or its answer gets
 * lost. None is left out then, and no other goes again without a need. */
static void test_full_planner_and_loss(void)
{
    static const char *const bad[] = {"M104 S0", "M140 S0", "M401", "M105"};
    for (unsigned i = 0; i < 4 * 2 * 2; ++i) {
        start_full(37, 1 + i / 8);
        assert(f.moves && !f.count); /* so far it has taken none of them */
        f.bad = bad[i % 4];
        *(i / 4 % 2 ? &f.unheard : &f.lost) = 1;
        wait_off(15000);
        size_t stop = fake_find(&f, 0, "M401");
        assert(fake_find(&f, 0, "M104 S0") < stop && fake_find(&f, 0, "M140 S0") < stop);
        check_ready();
        fake_stop(&f, &svc);
    }
}

/* Whatever gets lost, all three commands are sent until they arrive. */
static void test_trouble(void)
{
    static const char *const bad[] = {NULL, "M104 S0", "M140 S0", "M401", "M105", "M115"};
    for (size_t i = 0; i < 4 * sizeof(bad) / sizeof(bad[0]); ++i) {
        unsigned times = i % 4 < 2 ? 1 : 3;
        start(37, 210, 60);
        f.bad = bad[i / 4];
        *(i % 2 ? &f.unheard : &f.lost) = times;
        wait_off(30000);
        check_ready();
        fake_stop(&f, &svc);
    }
}

/* The tries reach their limit and begin again. A status request that gets lost
 * just then is no fault of manual heating, which would leave the heaters on. */
static void test_loss_at_the_limit(void)
{
    static const char *const bad[] = {"M105", "M114"};
    for (int i = 0; i < 2 * 2; ++i) {
        start(37, 210, 60);
        f.bad = "M104 S0";
        f.lost = 1000;
        while (svc.heat_off.tries < DENEB_FLOW_RESEND_ATTEMPT_LIMIT ||
               fake_now_ms + 10 - svc.heat_off.tried_ms < 3000)
            fake_turn(&f, &svc, 10);
        svc.last_status_probe_ms = 0; /* the next request is due now */
        f.bad = bad[i / 2];
        f.lost = i % 2 ? 0 : 1;
        f.unheard = i % 2;
        fake_turn(&f, &svc, 10);
        assert(!svc.heat_off.tries && f.target[FAKE_NOZZLE] == 210);
        wait_off(20000);
        check_ready();
        fake_stop(&f, &svc);
    }
}

/* The controller is silent for longer than unused heaters may stay on. That is
 * no error, and the heaters go off as soon as it listens again. */
static void test_silent_controller(void)
{
    start(37, 210, 60);
    f.lost = 100000;
    for (int i = 0; i < 2400; ++i) {
        fake_turn(&f, &svc, 1000);
        assert(svc.startup_heat_off && svc.status.state == DENEB_PRINT_STATE_IDLE);
        check_refused();
    }
    f.lost = 0;
    wait_off(10000);
    check_ready();
    fake_stop(&f, &svc);

    /* Without a link nothing is sent and nothing is accepted. */
    start(37, 210, 60);
    svc.serial_ready = 0;
    for (int i = 0; i < 100; ++i)
        fake_turn(&f, &svc, 250);
    check_refused();
    assert(!svc.flow.sent_count && svc.startup_heat_off);
    svc.serial_ready = 1;
    wait_off(5000);
    fake_stop(&f, &svc);
}

/* A controller fault keeps its own shutdown. The start is not confirmed. */
static void test_fault(void)
{
    static const char fault[] = "Error:Thermal runaway\n";
    char reply[256];
    start(0, 210, 60);
    assert(write(f.fd, fault, sizeof(fault) - 1) == sizeof(fault) - 1);
    for (int i = 0; i < 100; ++i)
        fake_turn(&f, &svc, 10);
    assert(svc.status.fault && svc.startup_heat_off);
    assert(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]);
    assert(fake_send(&svc, "GCODE<[\"M104 S200\"]", reply, sizeof(reply)) < 0);
    assert(!fake_send(&svc, "ABORT<{}", reply, sizeof(reply)));
    assert(strstr(reply, "controller recovery required"));
    fake_stop(&f, &svc);
}

int main(void)
{
    test_start();
    test_full_planner();
    test_garbled_number();
    test_full_planner_and_loss();
    test_trouble();
    test_loss_at_the_limit();
    test_silent_controller();
    test_fault();
    return 0;
}
