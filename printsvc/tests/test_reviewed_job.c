/* SPDX-License-Identifier: MPL-2.0 */
#include "command_format.h"
#include "ipc_zmq.h"
#include "print_job_review.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Simulate a filesystem whose timestamp granularity misses an edit. */
static struct stat original;
static int mask_times;
int __real_fstat(int fd, struct stat *s);
int __wrap_fstat(int fd, struct stat *s)
{
    int rc = __real_fstat(fd, s);
    if (!rc && mask_times) {
        s->st_mtim = original.st_mtim;
        s->st_ctim = original.st_ctim;
    }
    return rc;
}

static void fixture(int value)
{
    FILE *f = fopen("sample.gcode", "w");
    assert(f);
    assert(fprintf(f, ";TIME:42\nM105 ;%d\n", value) > 0);
    assert(!fclose(f));
}

static deneb_print_service_t svc;
static void refuse(const char *frame)
{
    char reply[256];
    assert(deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)) < 0);
    assert(!svc.job_active && svc.job_stream.fd < 0);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
}

int main(void)
{
    char directory[] = "/tmp/deneb-reviewed-job-XXXXXX";
    assert(mkdtemp(directory) && !chdir(directory));
    deneb_print_service_init(&svc);
    fixture(1);
    int fd = open("sample.gcode", O_RDONLY);
    assert(fd >= 0 && !fstat(fd, &original));
    char frame[512], token[65], reply[256], line[64];
    deneb_print_job_file_metadata_t meta;
    assert(!deneb_print_job_review(fd, &meta, token) && meta.print_time_seconds == 42);
    assert(deneb_command_format_reviewed_job("sample.gcode", token, frame, sizeof(frame)) > 0);
    refuse("REVIEWED_JOB<{\"file\":\"sample.gcode\"}");
    refuse("REVIEWED_JOB<{\"file\":\"sample.gcode\",\"review\":\"invalid\"}");
    mask_times = 1;
    fixture(2);
    refuse(frame); /* Same inode, size and timestamps. */
    assert(!rename("sample.gcode", "old.gcode"));
    fixture(1);
    refuse(frame); /* New regular file with identical bytes. */
    assert(!unlink("sample.gcode") && !symlink("old.gcode", "sample.gcode"));
    refuse(frame);
    assert(!unlink("sample.gcode") && !mkfifo("sample.gcode", 0600));
    refuse(frame);
    assert(!unlink("sample.gcode") && !close(fd));

    mask_times = 0;
    fixture(3);
    fd = open("sample.gcode", O_RDONLY);
    assert(fd >= 0 && !deneb_print_job_review(fd, &meta, token));
    assert(deneb_command_format_reviewed_job("sample.gcode", token, frame, sizeof(frame)) > 0);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)));
    assert(svc.job_active && svc.status.time_total == 42);
    assert(!strcmp(svc.status.source, "USB"));
    assert(!unlink("sample.gcode") && !close(fd));
    assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) == 1);
    assert(!strcmp(line, "M105"));
    deneb_gcode_stream_close(&svc.job_stream);
    assert(!unlink("old.gcode") && !chdir("/") && !rmdir(directory));
    return 0;
}
