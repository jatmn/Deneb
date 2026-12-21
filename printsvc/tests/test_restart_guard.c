/* SPDX-License-Identifier: MPL-2.0 */
#include "background_action.h"
#include "crc.h"
#include "ipc_zmq.h"
#include "service_context.h"
#include "status_state.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static deneb_print_service_t svc;
static int wire[2];
static deneb_pending_job_file_state_t queue;

deneb_pending_job_file_state_t __wrap_deneb_pending_job_file_state_default(void)
{
    return queue;
}

static int send_frame(const char *frame, const char *expected)
{
    char reply[256];
    int result = deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply));
    if (expected)
        assert(strstr(reply, expected));
    return result;
}

static bool ready(void)
{
    unsigned before = svc.flow.sent_count;
    int rc = send_frame("CHECK_COLD<{}", NULL);
    assert(svc.flow.sent_count == before);
    return !rc;
}

static void start_probe(void)
{
    svc.last_status_probe_ms = 0;
    assert(deneb_print_service_poll_motion(&svc) >= 0);
    assert(svc.status.material_probe_ms > 0);
}

static void reply_to_probe(const char *line, bool numbered)
{
    char packet[12] = "ok\n";
    if (numbered) {
        snprintf(packet, sizeof(packet), "o%02X20", svc.status.material_probe_sequence);
        snprintf(packet + 5, 5, "%02X\n", deneb_crc8((const uint8_t *)packet, 5));
    }
    assert(write(wire[1], line, strlen(line)) == (ssize_t)strlen(line));
    assert(write(wire[1], packet, strlen(packet)) == (ssize_t)strlen(packet));
    deneb_motion_runtime_t runtime;
    assert(!deneb_service_context_motion_runtime(&svc, &runtime));
    assert(deneb_motion_runtime_poll(&runtime) > 0);
    assert(!ready()); /* The position probe is still outstanding. */
    while (deneb_flow_inflight(&svc.flow))
        assert(deneb_flow_handle_response(&svc.flow, "ok", NULL) == 1);
}

static void sample(const char *line, bool numbered)
{
    start_probe();
    reply_to_probe(line, numbered);
}

int main(void)
{
    char dir[] = "./restart-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire));
    deneb_print_service_init(&svc);
    svc.serial.fd = wire[0];
    svc.serial_ready = 1;
    assert(!ready());
    assert(send_frame("CHECK_COLD<{\"now\":true}", "bad command"));
    const char *cold = "T0:23.5/0.0@0f65535/0 B24.5/0.0@0t1/31\n";
    sample(cold, false);
    assert(!ready());
    const char *bad[] = {
        "T0:24/0@0\n", "T0:24/0@0 B25@0\n", "T0:24/0@0 B25/0@0 B25/60@0\n",
        "T0:25/0@1 B25/0@0\n", "T0:25/0@0 B25/0@2\n", "T0:0/0@0 B25/0@0\n",
        "T0:50/0@0 B25/0@0\n", "T0:25/0@0 B50/0@0\n", "T0:25/90@0 B25/0@0\n",
        "T0:25/0@0 B25/55@0\n", "T0:25/0@0 B25/0@0\nok\n"
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        sample(bad[i], true);
        assert(!ready());
    }
    /* The same displayed readings can have different CHECK_COLD results. */
    const char *rounded[] = {
        "T0:49.96/0@0 B49.96/0@0\n",
        "T0:50.04/0@0 B49.96/0@0\n",
        "T0:49.96/0@0 B50.04/0@0\n"
    };
    for (size_t i = 0; i < sizeof(rounded) / sizeof(*rounded); i++) {
        char payload[1536];
        sample(rounded[i], true);
        assert(deneb_status_serialize_payload(&svc.status, payload, sizeof(payload)) > 0);
        assert(strstr(payload, "\"headTcur\":50.0,") && strstr(payload, "\"bedTcur\":50.0,"));
        assert(ready() == (i == 0));
    }
    sample(cold, true);
    assert(ready());
    svc.status.material_sample_ms -= DENEB_STATUS_STALE_MS;
    assert(!ready());
    sample(cold, true);
    assert(ready());
    queue = DENEB_PENDING_JOB_UNTRACKED;
    assert(!ready());
    queue = DENEB_PENDING_JOB_TRACKED;
    assert(!ready());
    queue = DENEB_PENDING_JOB_ABSENT;
    svc.status.manual_state = DENEB_MANUAL_RUNNING;
    assert(!ready());
    svc.status.manual_state = DENEB_MANUAL_CANCELLING;
    assert(!ready());
    svc.status.manual_state = DENEB_MANUAL_COMPLETE;
#define BLOCKED(field, value) do { svc.field = value; assert(!ready()); svc.field = 0; } while (0)
    BLOCKED(job_active, 1);
    BLOCKED(status.state, DENEB_PRINT_STATE_PAUSED);
    BLOCKED(status.state, DENEB_PRINT_STATE_PRINTING);
    BLOCKED(status.error.code, DENEB_ERROR_THERMAL);
    BLOCKED(status.fault, true);
    BLOCKED(heater_wait.active, 1);
    BLOCKED(gcode_queue_active, 1);
    BLOCKED(next_level_step, 1);
    BLOCKED(upload.attempt.high, 1);
    BLOCKED(abort_requested, 1);
    BLOCKED(finish_cleanup_pending, 1);
    BLOCKED(status.head_t_set, 200);
    BLOCKED(status.bed_t_set, 60);
    svc.serial_ready = 0;
    assert(!ready());
    svc.serial_ready = 1;
    /* A hangup must invalidate the sample even if the descriptor is
     * usable again by the next request. */
    assert(ready());
    close(wire[1]);
    assert(!ready());
    close(wire[0]);
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire));
    svc.serial.fd = wire[0];
    assert(!ready());
    /* A numbered reply to a probe from before a read error is too old. */
    start_probe();
    assert(write(wire[1], "\0\n", 2) == 2);
    assert(deneb_print_service_poll_motion(&svc) < 0);
    reply_to_probe(cold, true);
    assert(!ready());
    sample(cold, true);
    int lock = deneb_background_action_exclusive(DENEB_MAINTENANCE_LOCK);
    assert(lock >= 0 && ready());
    assert(send_frame("GCODE<[\"G28\"]", "maintenance active"));
    assert(send_frame("MACRO<{\"macro\":\"init.gcode\"}", "maintenance active"));
    assert(send_frame("JOB<{\"file\":\"part.gcode\"}", "maintenance active"));
    assert(send_frame("ABORT<{}", "no active print"));
    assert(!deneb_background_action_seal(lock));
    close(lock); /* Even losing the maintenance owner cannot admit new work. */
    assert(deneb_background_action_exclusive(DENEB_MAINTENANCE_LOCK) < 0);
    assert(send_frame("GCODE<[\"M104 S200\"]", "maintenance active"));
    assert(!svc.job_active && !svc.gcode_queue_active && !svc.status.head_t_set);

    /* The RPC can arrive before the normal motion tick. A blank line
     * leaves the next bytes buffered, then only a partial line remains. */
    assert(ready());
    const char fault[] = "\nError:Thermal";
    assert(write(wire[1], fault, sizeof(fault) - 1) == sizeof(fault) - 1);
    assert(!ready());
    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(!ready());
    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(!ready());
    const char rest[] = " runaway\n";
    assert(write(wire[1], rest, sizeof(rest) - 1) == sizeof(rest) - 1);
    assert(deneb_print_service_poll_motion(&svc) < 0);
    assert(svc.status.fault && !ready());
    close(wire[1]);
    deneb_print_service_close(&svc);
    assert(!unlink(DENEB_MAINTENANCE_LOCK));
    assert(!chdir("..") && !rmdir(dir));
    return 0;
}
