/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_GCODE_STREAM_H
#define DENEB_PRINTSVC_GCODE_STREAM_H

#include "gcode_rewrite.h"

#include <stddef.h>
#include <sys/stat.h>

typedef struct {
    size_t len;
    int comment, cr;
} deneb_line_state_t;

typedef struct {
    struct stat original;
    off_t offset;
    unsigned long number;
    deneb_line_state_t state;
    char line[DENEB_PRINTSVC_MAX_GCODE_LINE];
    int pending;
} deneb_job_check_t;

typedef struct {
    int fd;
    char path[256];
    char read_buf[512];
    size_t read_pos;
    size_t read_len;
    int eof;
    unsigned long line_number;
    deneb_gcode_rewrite_t pending;
    size_t pending_index;
    int last_wait_for_bed;
    int last_wait_for_nozzle;
    float last_wait_target;
    int last_layer_zero;
    int last_time_elapsed_valid;
    float last_time_elapsed;
    deneb_job_check_t check;
} deneb_gcode_stream_t;

int deneb_gcode_stream_open(deneb_gcode_stream_t *stream, const char *path);
/* One bounded slice. 1 pending, 0 checked, -1 unreadable/changed, -2 invalid. */
int deneb_gcode_stream_check(deneb_gcode_stream_t *stream);
int deneb_gcode_stream_next(deneb_gcode_stream_t *stream, char *line, size_t line_sz);
int deneb_gcode_stream_last_wait(const deneb_gcode_stream_t *stream,
                                 int *wait_for_bed,
                                 int *wait_for_nozzle,
                                 float *target);
void deneb_gcode_stream_close(deneb_gcode_stream_t *stream);

#endif
