/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_GCODE_CONTROL_H
#define DENEB_PRINTSVC_GCODE_CONTROL_H

#include "command.h"
#include "service.h"

void deneb_gcode_note_sent(deneb_status_t *status, const char *line);
int deneb_gcode_control_heater_targets_active(const deneb_print_service_t *svc);
int deneb_gcode_control_manual_expired(const deneb_print_service_t *svc);

int deneb_gcode_control_material(deneb_print_service_t *svc, const deneb_command_t *cmd,
                                 uint64_t request, char *reply, size_t reply_sz);
int deneb_gcode_control_run(deneb_print_service_t *svc,
                            const deneb_command_t *cmd,
                            char *reply, size_t reply_sz);
int deneb_gcode_control_run_file_scoped(deneb_print_service_t *svc, const char *path,
                                         uint64_t request, char *reply, size_t reply_sz);
int deneb_gcode_control_run_file(deneb_print_service_t *svc, const char *path,
                                  char *reply, size_t reply_sz);
int deneb_gcode_control_poll(deneb_print_service_t *svc);
/* Drops the rest of the queue and ends a material change during a pause. */
void deneb_gcode_control_end_change(deneb_print_service_t *svc, deneb_manual_state_t result,
                                    bool loaded);
/* Call when the head or the plate can have moved without a manual command.
 * The next manual move then homes first. */
void deneb_gcode_control_position_lost(deneb_print_service_t *svc);
/* Call it when no command is open, on every turn until it returns 1: a position report
 * that was asked for after that shows that the controller has made the moves, or it cannot
 * tell. Until then it returns 0 and repeats a request without a usable answer. -1: there
 * was none, which is a fault now. */
int deneb_gcode_control_check_moves(deneb_print_service_t *svc);
void deneb_gcode_control_refresh_manual_status(deneb_print_service_t *svc);
/* Turns both heaters off. Call it on every turn, without a job or a manual
 * queue, until it returns 1: the controller reports that both targets are 0.
 * Until then it returns 0 and repeats what got lost. -1: no confirmation. */
int deneb_gcode_control_heat_off(deneb_print_service_t *svc);
/* Turns off manual heaters that nobody has used for the time limit. */
void deneb_gcode_control_poll_idle_heat(deneb_print_service_t *svc);

#endif
