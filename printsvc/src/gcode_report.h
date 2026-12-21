/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_GCODE_REPORT_H
#define DENEB_PRINTSVC_GCODE_REPORT_H

#include <stddef.h>

/* One command table for slicer output, shared by the offline preflight
 * and job admission. It grants nothing: deneb_gcode_line_allowed still
 * decides what admission refuses, and gcode_rewrite owns every rewrite. */
typedef enum {
    DENEB_GCODE_PASS,
    DENEB_GCODE_REWRITE,
    DENEB_GCODE_HOST,
    DENEB_GCODE_PRIVATE,
    DENEB_GCODE_UNSUPPORTED,
    DENEB_GCODE_CONFLICT,
    DENEB_GCODE_KINDS
} deneb_gcode_kind_t;

typedef struct {
    const char *code;   /* NULL for an opcode admission refuses. */
    deneb_gcode_kind_t kind;
    const char *fields; /* Offline field letters; NULL means offline rejects. */
    const char *reason; /* Fixed explanation, never input text. */
    int warn;           /* Admission reports the command. */
} deneb_gcode_rule_t;

/* A letter and at most five digits, such as "G21" or "M12030". */
#define DENEB_GCODE_CODE_SIZE 8

typedef struct {
    unsigned long warnings;
    unsigned long first_line;
    char first_code[DENEB_GCODE_CODE_SIZE];
    const char *first_reason;
    char refused_code[DENEB_GCODE_CODE_SIZE];
} deneb_gcode_report_t;

const char *deneb_gcode_kind_name(deneb_gcode_kind_t kind);

/* NULL unless this M-code conflicts with modern slicer output. */
const deneb_gcode_rule_t *deneb_gcode_job_collision(unsigned m_code);

/* Find the rule for a comment-free line. Padded, lowercase and numbered
 * forms are recognized. code receives the canonical opcode, or "" when
 * the line has none or it is too long; nothing else is ever copied. */
const deneb_gcode_rule_t *deneb_gcode_rule_find(const char *line,
                                                char code[DENEB_GCODE_CODE_SIZE]);

/* Admission: count a line the service will send, or name a refused one. */
void deneb_gcode_report_line(deneb_gcode_report_t *report, unsigned long line,
                             const char *command);
void deneb_gcode_report_refused(deneb_gcode_report_t *report, const char *command);
int deneb_gcode_report_refusal(const deneb_gcode_report_t *report, unsigned long line,
                               char *out, size_t out_sz);
int deneb_gcode_report_warning(const deneb_gcode_report_t *report, char *out, size_t out_sz);

#endif
