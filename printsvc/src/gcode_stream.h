/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_GCODE_STREAM_H
#define DENEB_PRINTSVC_GCODE_STREAM_H

#include "gcode_report.h"
#include "gcode_rewrite.h"

#include <stdatomic.h>
#include <stddef.h>
#include <sys/stat.h>

typedef struct {
    int fd;
    int sealed;
    char path[256];
    char read_buf[512];
    size_t read_pos;
    size_t read_len;
    int eof;
    unsigned long line_number;
    float nozzle; /* width relative to 0.4 mm */
    deneb_gcode_rewrite_t pending;
    size_t pending_index;
    int last_wait_for_bed;
    int last_wait_for_nozzle;
    float last_wait_target;
    int last_layer_zero;
    int last_time_elapsed_valid;
    float last_time_elapsed;
    struct deneb_verified_blocks *verified;
    deneb_gcode_report_t *report; /* Admission only. */
} deneb_gcode_stream_t;

int deneb_gcode_stream_open(deneb_gcode_stream_t *stream, const char *path);
int deneb_gcode_stream_lease(int fd);
/* 0 checked, 1 no executable commands, -1 failed, -2 review mismatch.
 * Close the stream on any failure. A nonzero error line identifies bad input.
 * The optional report names a refused command and counts commands that
 * admission sends but the reviewed set does not cover. */
int deneb_gcode_stream_check(deneb_gcode_stream_t *stream, int source_fd, const struct stat *original,
                              const char *review, const atomic_bool *cancel, unsigned long *error_line,
                              deneb_gcode_report_t *report);
int deneb_gcode_stream_protected(const deneb_gcode_stream_t *stream);
int deneb_gcode_stream_end_prepare(deneb_gcode_stream_t *stream);
int deneb_gcode_stream_current(const deneb_gcode_stream_t *stream);
int deneb_gcode_stream_next(deneb_gcode_stream_t *stream, char *line, size_t line_sz);
int deneb_gcode_stream_last_wait(const deneb_gcode_stream_t *stream,
                                 int *wait_for_bed,
                                 int *wait_for_nozzle,
                                 float *target);
void deneb_gcode_stream_close(deneb_gcode_stream_t *stream);

#endif
