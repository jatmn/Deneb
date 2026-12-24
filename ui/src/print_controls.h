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
/* Stop asks first while a job runs. During a fault, for manual heating and
 * after a Stop that was not carried out it goes out at once. */
void print_controls_request(print_button_t button);

/* The question before Stop. It stays open while the printer is silent. */
typedef enum { STOP_QUESTION_WAIT, STOP_QUESTION_ASK, STOP_QUESTION_OVER } stop_question_t;
stop_question_t print_controls_stop_question(void);
/* False if the printer is silent. A job that is over is not an error. */
bool print_controls_stop_confirmed(void);
bool stop_screen_close_if_over(void);

#endif
