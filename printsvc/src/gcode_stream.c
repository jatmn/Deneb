/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "config.h"
#include "gcode_stream.h"
#include "print_job_review.h"
#include "sha256.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* At most 2 MiB of SHA-256 digests for a full-size FAT32 file. Read
 * checked bytes directly into the buffer the parser consumes. */
#define BLOCK_SIZE (64U * 1024U)
struct deneb_verified_blocks {
    struct stat original;
    off_t offset;
    const atomic_bool *cancel;
    deneb_sha256_t *review;
    int io_error;
    uint8_t block[BLOCK_SIZE];
    uint8_t hashes[][32];
};

int deneb_gcode_stream_lease(int fd)
{
    /* Poll the lease without installing a process-wide SIGIO handler. */
    if (fcntl(fd, F_SETSIG, SIGURG))
        return -1;
    return fcntl(fd, F_SETLEASE, F_RDLCK);
}

int deneb_gcode_stream_protected(const deneb_gcode_stream_t *stream)
{
    /* Seals cannot be removed for the lifetime of the snapshot. */
    return !stream->verified || stream->sealed || fcntl(stream->fd, F_GETLEASE) == F_RDLCK;
}

int deneb_gcode_stream_end_prepare(deneb_gcode_stream_t *stream)
{
    return !stream->verified || stream->sealed || !fcntl(stream->fd, F_SETLEASE, F_UNLCK);
}

int deneb_gcode_stream_current(const deneb_gcode_stream_t *stream)
{
    if (stream->verified && stream->sealed) {
        /* Even a refused write can update timestamps on a sealed memfd. */
        const struct stat *saved = &stream->verified->original;
        struct stat now;
        return !fstat(stream->fd, &now) && now.st_dev == saved->st_dev &&
               now.st_ino == saved->st_ino && now.st_size == saved->st_size;
    }
    return !stream->verified ||
           deneb_print_job_identity_current(stream->fd, &stream->verified->original);
}

static ssize_t verified_read(deneb_gcode_stream_t *stream)
{
    struct deneb_verified_blocks *v = stream->verified;
    off_t remaining = v->original.st_size - v->offset;
    if (!remaining)
        return deneb_gcode_stream_current(stream) ? 0 : -1;
    size_t want = remaining > (off_t)BLOCK_SIZE ? BLOCK_SIZE : (size_t)remaining;
    for (size_t got = 0; got < want;) {
        if (v->cancel && atomic_load(v->cancel))
            return -1;
        /* Only the admission worker can be cancelled. Its stream owns
         * the allocation before entering this cancellation point. */
        if (v->cancel)
            pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
        ssize_t n = pread(stream->fd, v->block + got, want - got, v->offset + (off_t)got);
        if (v->cancel)
            pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        got += (size_t)n;
    }
    if (v->review && v->offset < DENEB_REVIEW_BYTES) {
        size_t left = DENEB_REVIEW_BYTES - (size_t)v->offset;
        deneb_sha256_update(v->review, v->block, want < left ? want : left);
    }
    deneb_sha256_t sha;
    uint8_t digest[32];
    deneb_sha256_init(&sha);
    deneb_sha256_update(&sha, v->block, want);
    deneb_sha256_final(&sha, digest);
    uint8_t *expected = v->hashes[v->offset / BLOCK_SIZE];
    if (v->cancel)
        memcpy(expected, digest, sizeof(digest));
    else if (memcmp(expected, digest, sizeof(digest)))
        return -1;
    v->offset += (off_t)want;
    return (ssize_t)want;
}

static int stream_read_char(deneb_gcode_stream_t *stream, char *ch)
{
    if (!stream || stream->fd < 0 || !ch)
        return -1;

    while (stream->read_pos >= stream->read_len) {
        ssize_t n;
        if (stream->eof)
            return 0;
        if (stream->verified) {
            n = verified_read(stream);
            if (n < 0)
                stream->verified->io_error = 1;
        } else {
            do {
                n = read(stream->fd, stream->read_buf, sizeof(stream->read_buf));
            } while (n < 0 && errno == EINTR);
        }
        if (n < 0)
            return -1;
        if (n == 0) {
            stream->eof = 1;
            return 0;
        }
        stream->read_pos = 0;
        stream->read_len = (size_t)n;
    }

    const char *buf = stream->verified ? (const char *)stream->verified->block :
                                        stream->read_buf;
    *ch = buf[stream->read_pos++];
    return 1;
}

typedef struct {
    size_t len;
    int comment, cr;
} deneb_line_state_t;

/* Admission and streaming must agree on CRLF, NUL and comment truncation. */
static int line_char(deneb_line_state_t *s, char *line, size_t size, char ch)
{
    if (!ch || (s->cr && ch != '\n'))
        return -1;
    if (ch == '\r') {
        s->cr = 1;
        return 0;
    }
    if (ch == '\n') {
        line[s->len] = '\0';
        return 1;
    }
    if (ch == ';')
        s->comment = 1;
    if (s->len + 1 < size)
        line[s->len++] = ch;
    else if (!s->comment)
        return -1;
    return 0;
}

static int stream_read_line(deneb_gcode_stream_t *stream, char *line,
                            size_t line_sz)
{
    deneb_line_state_t state = {0};
    for (;;) {
        char ch;
        int rc = stream_read_char(stream, &ch);
        if (rc < 0)
            return -1;
        if (!rc) {
            line[state.len] = '\0';
            return state.cr ? -1 : state.len > 0;
        }
        rc = line_char(&state, line, line_sz, ch);
        if (rc)
            return rc;
    }
}

int deneb_gcode_stream_check(deneb_gcode_stream_t *stream, int source_fd, const struct stat *original,
                              const char *review, const atomic_bool *cancel, unsigned long *error_line,
                              deneb_gcode_report_t *report)
{
    *error_line = 0;
    if (original->st_size < 0 || (uintmax_t)original->st_size > UINT32_MAX)
        return -1;
    size_t blocks = original->st_size / BLOCK_SIZE + !!(original->st_size % BLOCK_SIZE);
    struct deneb_verified_blocks *v = calloc(1, sizeof(*v) + blocks * sizeof(v->hashes[0]));
    if (!v)
        return -1;
    stream->verified = v;
    v->original = *original;
    /* A reviewed snapshot still uses the source identity for its token.
     * Only the sealed file supplies bytes for admission and execution. */
    if (stream->sealed && (fstat(stream->fd, &v->original) ||
                           v->original.st_size != original->st_size))
        return -1;
    v->cancel = cancel;
    deneb_sha256_t review_hash;
    if (*review) {
        if (deneb_print_job_review_init(&review_hash, original))
            return -2;
        v->review = &review_hash;
    }
    /* Use the actual parser, including whitespace, special rewrites and
     * their pending commands, without advancing the live stream. */
    deneb_gcode_stream_t trial = {.fd = stream->fd, .verified = v, .report = report,
                                  .nozzle = stream->nozzle};
    char line[DENEB_PRINTSVC_MAX_GCODE_LINE];
    int rc = deneb_gcode_stream_next(&trial, line, sizeof(line));
    if (!rc) {
        v->review = NULL;
        return 1;
    }
    while (rc > 0)
        rc = deneb_gcode_stream_next(&trial, line, sizeof(line));
    v->review = NULL;
    if (rc < 0) {
        if (!v->io_error)
            *error_line = trial.line_number;
        return -1;
    }
    if (*review) {
        uint8_t digest[32];
        char actual[65];
        deneb_sha256_final(&review_hash, digest);
        deneb_sha256_hex(digest, actual);
        if (strcmp(actual, review))
            return -2;
    }
    v->offset = 0;
    v->cancel = NULL;
    if (stream->sealed) {
        /* Without a lease, an edit during copying can escape coarse file
         * timestamps. Check the source again against every parsed block. */
        trial.fd = source_fd;
        pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
        while (v->offset < original->st_size && verified_read(&trial) > 0)
            ;
        pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
        if (v->offset != original->st_size || !deneb_print_job_identity_current(source_fd, original))
            return -1;
        v->offset = 0;
    }
    return 0;
}

int deneb_gcode_stream_open(deneb_gcode_stream_t *stream, const char *path)
{
    if (!stream || !path || !*path)
        return -1;

    memset(stream, 0, sizeof(*stream));
    stream->nozzle = 1;
    stream->fd = -1;
    stream->fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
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
        /* The streamer starts its clock only at the first layer marker. */
        if (strncmp(p, ";LAYER:0", 8) == 0 || !strcmp(p, ";LAYER_CHANGE")) {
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

        if (len >= DENEB_PRINTSVC_MAX_GCODE_LINE ||
            !deneb_gcode_line_allowed(p, DENEB_GCODE_JOB)) {
            if (stream->report)
                deneb_gcode_report_refused(stream->report, p);
            return -1;
        }
        if (stream->report)
            deneb_gcode_report_line(stream->report, stream->line_number, p);
        if (p != line)
            memmove(line, p, len + 1);
        int rc = deneb_gcode_rewrite_special(line, stream->nozzle, &stream->pending);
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

    if (read_rc < 0)
        stream->line_number++;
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
    free(stream->verified);
    line_number = stream->line_number;
    memset(stream, 0, sizeof(*stream));
    stream->fd = -1;
    stream->line_number = line_number;
}
