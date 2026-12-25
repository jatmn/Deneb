/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_MANUAL_POSITION_H
#define DENEB_PRINTSVC_MANUAL_POSITION_H

#include <stdbool.h>
#include <stddef.h>

/* The controller calls any place 0/0/0 when it starts, uses the end switches
 * only while homing, and does not report whether it is homed. This follows
 * the manual commands sent to it. All zero means that nothing is known. */
typedef struct {
    float at[3];   /* X, Y and Z in millimetres */
    bool known[3]; /* homed, and followed since then */
    bool relative; /* G91 */
    bool ready;    /* no G91 or home offset is left from before */
} deneb_manual_position_t;

#define DENEB_MANUAL_HOME_COMMANDS 2

/* Whether the line homes or moves the head or the plate. If this is not ready,
 * send G90 and DENEB_GCODE_NO_HOME_OFFSET first, then G91 if that was set. */
bool deneb_manual_position_needed(const char *line);
/* The commands that must go before this line, so that it starts from a known
 * place. They lower the plate before the head crosses it. */
size_t deneb_manual_position_home_first(const deneb_manual_position_t *p, const char *line,
                                        const char *home[DENEB_MANUAL_HOME_COMMANDS]);
/* Ends a move at the end of an axis if it would pass it. Returns 1 if it
 * changed the line. Returns -1 for a line that this cannot follow: an arc, or
 * a command that moves the zero or the ends of an axis. */
int deneb_manual_position_limit(const deneb_manual_position_t *p, char *line, size_t size);
/* Whether the plate is down and the head where DENEB_GCODE_FRONT_CENTER goes. */
bool deneb_manual_position_in_front(const deneb_manual_position_t *p);
/* Call once for each manual command sent to the controller. */
void deneb_manual_position_sent(deneb_manual_position_t *p, const char *line);

#endif
