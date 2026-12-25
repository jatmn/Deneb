/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_PAUSE_RESUME_CONTROL_H
#define DENEB_PRINTSVC_PAUSE_RESUME_CONTROL_H

#include "service.h"

void deneb_pause_resume_arm_probe(deneb_print_service_t *svc, uint8_t sequence);
/* While a job prepares, as long as Pause would be refused. */
bool deneb_pause_resume_control_unavailable(const deneb_print_service_t *svc);
/* Once the job has set a nozzle target, its first preparation is over. */
void deneb_pause_resume_control_note_target(deneb_print_service_t *svc);
int deneb_pause_resume_control_pause(deneb_print_service_t *svc,
                                     char *reply, size_t reply_sz);
int deneb_pause_resume_control_resume(deneb_print_service_t *svc,
                                      char *reply, size_t reply_sz);
int deneb_pause_resume_control_poll(deneb_print_service_t *svc);
int deneb_pause_resume_control_busy(const deneb_print_service_t *svc);

/* A material change while a job is paused with the head parked. The part is on
 * the plate, so it starts only from the verified park position, and never homes. */
/* Why it cannot start or go on at this target, or NULL. */
const char *deneb_pause_change_refusal(const deneb_print_service_t *svc, int target);
/* Moves the head to the front. Whatever is queued then waits for that. */
void deneb_pause_change_start(deneb_print_service_t *svc);
/* Ends it in any stage: the print stays paused, with the nozzle off and the
 * extruder as Pause left it. "loaded" if a whole load has just run. "result"
 * becomes the state of the manual operation once this is confirmed. */
void deneb_pause_change_end(deneb_print_service_t *svc, deneb_manual_state_t result, bool loaded);

#endif
