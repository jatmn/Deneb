/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_UI_PRINT_CONTROLS_H
#define DENEB_UI_PRINT_CONTROLS_H

#include "backend_comm.h"

typedef enum { PRINT_PAUSE, PRINT_RESUME, PRINT_STOP, PRINT_BUTTONS } print_button_t;

typedef struct {
    bool enabled[PRINT_BUTTONS];
    const char *pending;
    char failure[128];
    bool queue_uncleared;
} print_controls_t;

/* Status and the file browser share the last request, even across navigation. */
print_controls_t print_controls_read(const printer_state_t *s);
void print_controls_request(print_button_t button);

#endif
