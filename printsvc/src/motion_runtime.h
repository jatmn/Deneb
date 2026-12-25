/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_MOTION_RUNTIME_H
#define DENEB_PRINTSVC_MOTION_RUNTIME_H

#include "flow_control.h"
#include "heater_wait.h"
#include "manual_position.h"
#include "serial_transport.h"
#include "status.h"

typedef struct {
    uint8_t sequence;
    bool pending;
    bool has_head;
    bool has_bed;
    bool confirmed;
    bool previous_hot;
    bool cold; /* the nozzle, at the last confirmed reading */
    uint8_t position_sequence;
    bool position_expected;
    bool position_seen;
    bool position_confirmed;
} deneb_resume_probe_t;

typedef struct {
    deneb_status_t *status;
    deneb_resume_probe_t *resume_probe;
    deneb_heater_wait_t *heater_wait;
    bool turning_heat_off; /* lost packets are sent again, not a fault */
    deneb_flow_control_t *flow;
    deneb_serial_transport_t *serial;
    int *serial_ready;
    int position_lost; /* set by a poll that saw the controller start again */
    int hold_position;
    bool filament_may_move; /* a held position leaves E free */
    int expect_position; /* a drained command list ends with M114 */
    /* Where the head and the plate stand once all commands are done, or NULL before */
    const deneb_manual_position_t *end;
} deneb_motion_runtime_t;

int deneb_motion_runtime_open(deneb_motion_runtime_t *runtime);
int deneb_motion_runtime_poll(deneb_motion_runtime_t *runtime);
void deneb_motion_runtime_close(deneb_motion_runtime_t *runtime);

#endif
