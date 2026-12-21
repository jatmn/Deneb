/* SPDX-License-Identifier: MPL-2.0 */
/* Excerpts from Deneb's own eight-lobed coupler (2 mm tall, 8.5 mm bore),
 * sliced with the Deneb profiles and Generic PLA. Keep the first exterior
 * wall move at its physical line and the normal estimate at its byte offset.
 * The 0.8 mm Prusa export puts it inside the header scan, the others beyond. */
#include "gcode_stream.h"
#include "print_job_review.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char pla[] = "506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9";

static const struct sample {
    const char *nozzle, *wall;
    unsigned wall_line;
    long estimate_offset, bytes;
    const char *duration;
    int seconds;
} samples[] = {
    /* PrusaSlicer 2.9.2 */
    {"0.25", "G1 X115.192 Y111.164 E6.73807", 162, 296237, 308219, "7m 47s", 467},
    {"0.4",  "G1 X115.268 Y111.191 E7.20232", 162, 186571, 198548, "4m 1s",  241},
    {"0.6",  "G1 X115.268 Y111.191 E7.20165", 162, 235145, 247124, "4m 19s", 259},
    {"0.8",  "G1 X115.268 Y111.191 E7.20099", 162, 123725, 135704, "2m 45s", 165},
    /* OrcaSlicer 2.5.4 */
    {"0.25", "G1 X108.222 Y117.019 E7.00951", 157, 192036, 192145, "4m 20s", 260},
    {"0.4",  "G1 X108.222 Y116.934 E7.34789", 157, 177900, 178008, "4m 4s",  244},
    {"0.6",  "G1 X108.222 Y116.822 E7.77029", 173, 187148, 187256, "4m 3s",  243},
    {"0.8",  "G1 X108.223 Y116.709 E8.16",    214, 138972, 139080, "4m 6s",  246},
};

/* Replace omitted geometry and settings with comments, including records
 * longer than the command buffer. Never store a complete printer program. */
static void pad_to(FILE *f, long offset)
{
    long gap = offset - ftell(f);
    while (gap > 0) {
        int n = gap > 1200 ? 1000 : (int)gap;
        assert(n >= 2 && fprintf(f, ";%*s\n", n - 2, "") == n);
        gap -= n;
    }
    assert(ftell(f) == offset);
}

static void replay(const struct sample *sample, bool refuse)
{
    FILE *f = tmpfile();
    assert(f);
    fprintf(f, ";EXTRUDER_TRAIN.0.NOZZLE.DIAMETER:%s\n;EXTRUDER_TRAIN.0.MATERIAL.GUID:%s\n"
            "M190 S60\nM109 S210\n;LAYER_CHANGE\nG1 E-6.5 F2700\nG92 E0\n", sample->nozzle, pla);
    for (unsigned n = 8; n < sample->wall_line; ++n)
        fputs(";\n", f);
    fprintf(f, "%s\n", refuse ? "M302 S0" : sample->wall);
    pad_to(f, sample->estimate_offset);
    fprintf(f, "; estimated printing time (normal mode) = %s\n", sample->duration);
    pad_to(f, sample->bytes);
    assert(!fflush(f));

    int fd = fileno(f);
    char token[65];
    deneb_print_job_file_metadata_t meta;
    assert(!deneb_print_job_review(fd, &meta, token));
    assert(strlen(token) == 64);
    assert(!strcmp(meta.material_guid, pla) && !strcmp(meta.nozzle_size, sample->nozzle));
    deneb_print_job_file_metadata_init(&meta);
    assert(!deneb_print_job_file_metadata_fd(fd, &meta));
    assert(!strcmp(meta.material_guid, pla) && !strcmp(meta.nozzle_size, sample->nozzle));
    assert(meta.print_time_seconds == sample->seconds);

    struct stat original;
    assert(!fstat(fd, &original) && original.st_size == sample->bytes);
    deneb_gcode_stream_t stream = {.fd = dup(fd)};
    assert(stream.fd >= 0);
    deneb_gcode_report_t report = {0};
    atomic_bool cancel = false;
    unsigned long line;
    int rc = deneb_gcode_stream_check(&stream, fd, &original, token, &cancel, &line, &report);
    if (refuse) {
        assert(rc == -1 && line == sample->wall_line && !strcmp(report.refused_code, "M302"));
    } else {
        assert(!rc && !line && !report.warnings);
        const char *commands[] = {"M140 S60", "M104 S210", "G1 E-6.5 F2700", "G92 E0", sample->wall};
        char command[DENEB_PRINTSVC_MAX_GCODE_LINE];
        for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); ++i) {
            assert(deneb_gcode_stream_next(&stream, command, sizeof(command)) == 1);
            assert(!strcmp(command, commands[i]));
            assert(stream.last_wait_for_bed == (i == 0));
            assert(stream.last_wait_for_nozzle == (i == 1));
            assert(stream.last_wait_target == (i == 0 ? 60 : i == 1 ? 210 : 0));
            assert(stream.last_layer_zero == (i == 2));
        }
        assert(stream.line_number == sample->wall_line);
        assert(!deneb_gcode_stream_next(&stream, command, sizeof(command)));
    }
    deneb_gcode_stream_close(&stream);
    assert(!fclose(f));
}

int main(void)
{
    for (size_t i = 0; i < sizeof(samples) / sizeof(*samples); ++i)
        replay(&samples[i], false);
    replay(&samples[0], true);
    return 0;
}
