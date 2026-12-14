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

/* End a long comment just before a chunk boundary, then split a command
 * across it. The job must stay interruptible without starting preparation. */
static void long_fixture(const char *tail)
{
    FILE *f = fopen("sample.gcode", "w");
    assert(f && fputs("G1 X1\n;", f) >= 0);
    for (int i = 7; i < 65533; ++i)
        assert(fputc('x', f) != EOF);
    assert(fputc('\n', f) != EOF && fputs(tail, f) >= 0);
    assert(!fclose(f));
}

static void check_admission(void)
{
    const char *job = "JOB<{\"file\":\"sample.gcode\",\"uuid\":\"check\","
                      "\"bedTset\":40,\"headTset\":175}";
    char reply[256], frame[512], token[65], line[256];
    deneb_print_job_file_metadata_t meta;
    const char *bad[] = {"G10", "g011", "N3G10*4", "G1 X1G11", "M302 S0"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        FILE *f = fopen("sample.gcode", "w");
        assert(f && fprintf(f, "; test\r\nG1 X1\r\n%s", bad[i]) > 0 && !fclose(f));
        int fd = open("sample.gcode", O_RDONLY);
        assert(fd >= 0 && deneb_print_job_review(fd, &meta, token) >= 0 && !close(fd));
        assert(deneb_command_format_reviewed_job("sample.gcode", token, frame, sizeof(frame)) > 0);
        refuse(frame);
        refuse(job);
        assert(strstr(svc.status.error.detail, "line 3"));
        assert(!svc.heater_wait.active && !svc.job_prepare_stage && !svc.flow.sent_count);
    }

    long_fixture("G11");
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(svc.job_active && !svc.flow.sent_count);
    assert(!svc.heater_wait.active && !svc.status.bed_t_set && !svc.status.head_t_set);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "PAUSE<{}", reply, sizeof(reply)) < 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M104 S100\"]", reply, sizeof(reply)) < 0);
    for (int i = 0; i < 32 && svc.job_active; ++i)
        deneb_print_service_poll_job(&svc);
    assert(!svc.job_active && svc.job_stream.fd < 0 && !svc.flow.sent_count);
    assert(!svc.status.fault && svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(!svc.heater_wait.active && !svc.job_prepare_stage);
    assert(strstr(svc.status.error.detail, "line 3"));

    long_fixture("G1 X3\r\n");
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(!deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply, sizeof(reply)));
    assert(!svc.job_active && !svc.abort_cleanup_pending && !svc.flow.sent_count);
    assert(svc.job_stream.fd < 0 && svc.status.state == DENEB_PRINT_STATE_IDLE);

    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    assert(!truncate("sample.gcode", 15));
    assert(deneb_print_service_poll_job(&svc) < 0);
    assert(!svc.job_active && !svc.flow.sent_count && svc.job_stream.fd < 0);

    long_fixture("G100\r\nM117 G11\n;G10\nG280\n");
    assert(!deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)));
    for (int i = 0; i < 32 && !svc.flow.sent_count; ++i)
        assert(deneb_print_service_poll_job(&svc) >= 0);
    assert(svc.job_active && svc.flow.sent_count && svc.job_stream.line_number == 0);
    assert(svc.heater_wait.active && svc.status.bed_t_set == 40 && svc.status.head_t_set == 175);
    assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) == 1);
    assert(!strcmp(line, "G1 X1"));
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
}

int main(void)
{
    char directory[] = "/tmp/deneb-reviewed-job-XXXXXX";
    assert(mkdtemp(directory) && !chdir(directory));
    deneb_print_service_init(&svc);
    check_admission();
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
