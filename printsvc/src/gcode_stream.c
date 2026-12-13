/* SPDX-License-Identifier: MPL-2.0 */
#include "config.h"
#include "gcode_stream.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int stream_read_char(deneb_gcode_stream_t *stream, char *ch)
{
    if (!stream || stream->fd < 0 || !ch)
        return -1;

    while (stream->read_pos >= stream->read_len) {
        ssize_t n;
        if (stream->eof)
            return 0;
        do {
            n = read(stream->fd, stream->read_buf,
                     sizeof(stream->read_buf));
        } while (n < 0 && errno == EINTR);
        if (n < 0)
            return -1;
        if (n == 0) {
            stream->eof = 1;
            return 0;
        }
        stream->read_pos = 0;
        stream->read_len = (size_t)n;
    }

    *ch = stream->read_buf[stream->read_pos++];
    return 1;
}

static int stream_read_line(deneb_gcode_stream_t *stream, char *line,
                            size_t line_sz)
{
    size_t len = 0;

    if (!stream || stream->fd < 0 || !line || line_sz == 0)
        return -1;

    line[0] = '\0';

    int comment = 0;
    for (;;) {
        char ch;
        int rc = stream_read_char(stream, &ch);
        if (rc < 0)
            return -1;
        if (rc > 0 && ch == '\r') {
            if (stream_read_char(stream, &ch) != 1 || ch != '\n')
                return -1;
        }
        if (!rc || ch == '\n') {
            line[len] = '\0';
            return rc || len > 0;
        }
        if (!ch)
            return -1;
        if (ch == ';')
            comment = 1;
        if (len + 1 < line_sz)
            line[len++] = ch;
        else if (!comment)
            return -1;
    }
}

/* The Connect firmware removed both retract commands. Include compact,
 * line-numbered and zero-padded spellings before any rewrite. */
static int removed_retract(const char *p)
{
    if (*p == 'N' || *p == 'n') {
        ++p;
        while (isdigit((unsigned char)*p)) ++p;
        while (isspace((unsigned char)*p)) ++p;
    }
    if (*p != 'G' && *p != 'g')
        return 0;
    do { ++p; } while (isspace((unsigned char)*p));
    while (*p == '0') ++p;
    return p[0] == '1' && (p[1] == '0' || p[1] == '1') && !isdigit((unsigned char)p[2]);
}

int deneb_gcode_stream_open(deneb_gcode_stream_t *stream, const char *path)
{
    if (!stream || !path || !*path)
        return -1;

    memset(stream, 0, sizeof(*stream));
    stream->fd = -1;
    stream->fd = open(path, O_RDONLY);
    if (stream->fd < 0)
        return -1;

    strncpy(stream->path, path, sizeof(stream->path) - 1);
    return 0;
}

static int stream_take_pending(deneb_gcode_stream_t *stream, char *line, size_t line_sz)
{
    const char *command = stream->pending.commands[stream->pending_index];
    size_t capacity = sizeof(stream->pending.commands[0]);
    const char *end = memchr(command, '\0', line_sz < capacity ? line_sz : capacity);
    if (!end)
        return -1;
    memcpy(line, command, (size_t)(end - command) + 1);
    stream->pending_index++;
    if (stream->pending_index == stream->pending.count) {
        stream->pending.count = 0;
        stream->pending_index = 0;
    }
    return 1;
}

int deneb_gcode_stream_next(deneb_gcode_stream_t *stream, char *line, size_t line_sz)
{
    char *p;
    size_t len;

    if (!stream || stream->fd < 0 || !line || line_sz == 0)
        return -1;

    stream->last_wait_for_bed = 0;
    stream->last_wait_for_nozzle = 0;
    stream->last_wait_target = 0.0f;
    stream->last_layer_zero = 0;
    stream->last_time_elapsed_valid = 0;
    stream->last_time_elapsed = 0.0f;

    if (stream->pending_index < stream->pending.count) {
        return stream_take_pending(stream, line, line_sz);
    }

    int read_rc;
    while ((read_rc = stream_read_line(stream, line, line_sz)) > 0) {
        stream->line_number++;

        p = line;
        while (*p && isspace((unsigned char)*p))
            p++;
        if (strncmp(p, ";LAYER:0", 8) == 0) {
            stream->last_layer_zero = 1;
            continue;
        }
        if (strncmp(p, ";TIME_ELAPSED:", 14) == 0) {
            char *endptr = NULL;
            double elapsed = strtod(p + 14, &endptr);
            if (endptr != p + 14 && elapsed >= 0.0) {
                stream->last_time_elapsed_valid = 1;
                stream->last_time_elapsed = (float)elapsed;
            }
            continue;
        }
        if (*p == ';' || *p == '\0')
            continue;

        char *comment = strchr(p, ';');
        if (comment)
            *comment = '\0';

        len = strlen(p);
        while (len > 0 && isspace((unsigned char)p[len - 1]))
            p[--len] = '\0';
        if (len == 0)
            continue;

        if (len >= DENEB_PRINTSVC_MAX_GCODE_LINE || removed_retract(p))
            return -1;
        if (p != line)
            memmove(line, p, len + 1);
        int rc = deneb_gcode_rewrite_special(line, &stream->pending);
        if (rc < 0)
            return -1;
        if (rc == 0)
            return 1;
        if (stream->pending.count == 0)
            continue;
        stream->last_wait_for_bed = stream->pending.wait_for_bed;
        stream->last_wait_for_nozzle = stream->pending.wait_for_nozzle;
        stream->last_wait_target = stream->pending.wait_target;
        return stream_take_pending(stream, line, line_sz);
    }

    return read_rc;
}

int deneb_gcode_stream_last_wait(const deneb_gcode_stream_t *stream,
                                 int *wait_for_bed,
                                 int *wait_for_nozzle,
                                 float *target)
{
    if (!stream || !wait_for_bed || !wait_for_nozzle || !target)
        return -1;
    *wait_for_bed = stream->last_wait_for_bed;
    *wait_for_nozzle = stream->last_wait_for_nozzle;
    *target = stream->last_wait_target;
    return *wait_for_bed || *wait_for_nozzle;
}

void deneb_gcode_stream_close(deneb_gcode_stream_t *stream)
{
    int fd;
    unsigned long line_number;

    if (!stream)
        return;
    fd = stream->fd;
    if (fd >= 0)
        close(fd);
    line_number = stream->line_number;
    memset(stream, 0, sizeof(*stream));
    stream->fd = -1;
    stream->line_number = line_number;
}
