/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_GCODE_CONTROL_H
#define DENEB_PRINTSVC_GCODE_CONTROL_H

#include "command.h"
#include "service.h"

void deneb_gcode_apply_heater_target(deneb_status_t *status, const char *line);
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
void deneb_gcode_control_refresh_manual_status(deneb_print_service_t *svc);

#endif
