/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_MANUAL_FIXTURE_H
#define DENEB_TEST_MANUAL_FIXTURE_H
#include "service_fixture.h"

/* Keep the exact frame that was sent for a later replay. */
static char last_frame[160];
FIXTURE_READING(int submit_macro(deneb_print_service_t *svc, const char *payload),
    assert(deneb_command_format_raw(DENEB_COMMAND_VERB_MACRO, payload, TEXT_BUFFER(last_frame)) > 0),
    send_ipc_frame(svc, last_frame))

FIXTURE_SEQUENCE(void acknowledge_move(deneb_print_service_t *svc), svc,
    acknowledge_inflight(&svc->flow, NULL),
    CHECK_SAMPLE(svc->flow.moves_made, svc->move_check.waiting, "controller report"))

FIXTURE_ACTION(void drain_manual(deneb_print_service_t *svc, bool material), svc,
    for (int i = 0; i < 16 && svc->gcode_queue_active; ++i) {
        assert(deneb_gcode_control_poll(svc) >= 0);
        EXPECT_WHEN(material && deneb_flow_inflight(&svc->flow), svc->status.manual_state == DENEB_MANUAL_RUNNING);
        acknowledge_move(svc);
    }
    assert((!material || !svc->gcode_queue_active) && svc->status.manual_state == DENEB_MANUAL_COMPLETE))

#endif
