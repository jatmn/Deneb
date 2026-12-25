/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_GCODE_REWRITE_H
#define DENEB_PRINTSVC_GCODE_REWRITE_H

#include "config.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    /* Only the first count commands are initialized. */
    char commands[DENEB_PRINTSVC_MAX_COMMANDS][DENEB_PRINTSVC_MAX_GCODE_LINE];
    size_t count;
    int wait_for_bed;
    int wait_for_nozzle;
    float wait_target;
} deneb_gcode_rewrite_t;

typedef enum {
    DENEB_GCODE_JOB,
    DENEB_GCODE_MANUAL
} deneb_gcode_source_t;

/* The number at text as Connect reads it after M, T or S: in decimal, also with
 * an exponent. The one after G is a plain integer for it. */
float deneb_gcode_number(const char *text);
/* The same number as an M command or a tool, which Connect cuts to 16 bits. */
unsigned deneb_gcode_integer(const char *text);

/* The next two read a line as Connect does. It runs the first G in it, or else
 * the first M, and looks for the first of every other letter. It reads capital
 * letters only, knows no line numbers, and would also read a comment, so cut
 * comments off before. A line without a command has the letter 0. */
typedef struct {
    char letter;
    unsigned code;
} deneb_gcode_opcode_t;
deneb_gcode_opcode_t deneb_gcode_opcode(const char *line);
/* Whether the letter is there, and its number, or 0 if that is missing. */
bool deneb_gcode_word(const char *line, char letter, float *value);

/* Check the complete command before any rewrite can consume its arguments. */
int deneb_gcode_line_allowed(const char *line, deneb_gcode_source_t source);

/* Returns 0 for an unchanged line, 1 for a handled line, or -1 for invalid input.
 * A handled line with count zero is suppressed. The prime follows the nozzle
 * width, given relative to 0.4 mm. */
int deneb_gcode_rewrite_special(const char *line, float nozzle, deneb_gcode_rewrite_t *rewrite);
int deneb_gcode_rewrite_line(const char *line, deneb_gcode_rewrite_t *rewrite);

#endif
