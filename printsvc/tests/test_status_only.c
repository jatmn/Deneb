/* SPDX-License-Identifier: MPL-2.0 */
#include "ipc_zmq.h"
#include "status_monitor.h"
#include "status_state.h"
#include "motion_sender.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void expect_quiet(int fd)
{
    char c;
    assert(read(fd, &c, 1) < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
}

static int next_fd = -1;
static unsigned opens;

int __wrap_deneb_serial_open(deneb_serial_transport_t *serial, const char *device,
                             unsigned int baud)
{
    (void)device;
    (void)baud;
    opens++;
    memset(serial, 0, sizeof(*serial));
    serial->fd = next_fd;
    next_fd = -1;
    return serial->fd < 0 ? -1 : 0;
}

static int prepare_link(void)
{
    int wire[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire) == 0);
    next_fd = wire[0];
    return wire[1];
}

static void report(int fd, const char *line)
{
    assert(write(fd, line, strlen(line)) == (ssize_t)strlen(line));
}

static void expect_offline(deneb_print_service_t *svc)
{
    char frame[1536];
    assert(deneb_status_serialize_frame(&svc->status, frame, sizeof(frame)) > 0);
    assert(strstr(frame, "\"denebErrorKey\":\"controller_unavailable\""));
    assert(strstr(frame, "Controller unavailable"));
    assert(!svc->status.fault);

    /* The service remains connected during a controller outage. Even a
     * partial first reply must stay hidden until the monitor is live. */
    deneb_backend_status_state_t screen = {0};
    char retained[128] = "";
    assert(deneb_status_state_apply_json(&screen, NULL, frame + 6, retained,
                                         sizeof(retained), NULL, 0) == 0);
    assert(screen.connected && screen.has_error);
    assert(screen.nozzle_temp_missing && screen.bed_temp_missing);
}

static void expect_fault_snapshot(const deneb_status_t *status, bool head_missing, bool bed_missing)
{
    char json[1536], retained[256] = "";
    deneb_backend_status_state_t screen = {0};
    assert(deneb_status_serialize_payload(status, json, sizeof(json)) > 0);
    assert(deneb_status_state_apply_json(&screen, NULL, json, retained, sizeof(retained),
                                         NULL, 0) == 0);
    assert(screen.has_error && !strcmp(screen.error_key, "thermal_fault"));
    assert(screen.nozzle_temp_missing == head_missing && screen.bed_temp_missing == bed_missing);
    assert(screen.nozzle_temp_cur == status->head_t_cur && screen.bed_temp_cur == status->bed_t_cur);
}

static void test_reconnect(void)
{
    deneb_print_service_t svc;
    deneb_status_monitor_t monitor = {0};
    deneb_print_service_init(&svc);
    assert(deneb_status_monitor_poll(&monitor, &svc, 0, false));
    expect_offline(&svc);
    const int deadlines[] = {1000, 3000, 7000, 15000, 23000};
    for (unsigned i = 0; i < sizeof(deadlines) / sizeof(deadlines[0]); i++) {
        assert(!deneb_status_monitor_poll(&monitor, &svc, deadlines[i] - 1, false));
        assert(opens == i + 1);
        if (i + 1 == sizeof(deadlines) / sizeof(deadlines[0]))
            break;
        assert(!deneb_status_monitor_poll(&monitor, &svc, deadlines[i], false));
        assert(!svc.serial_ready);
    }

    int peer = prepare_link();
    assert(!deneb_status_monitor_poll(&monitor, &svc, 23000, false));
    /* Only one request until the first answer: the number may be wrong. */
    assert(svc.serial_ready && deneb_flow_inflight(&svc.flow) == 1);
    report(peer, "ok\nT0:23.5\n");
    assert(!deneb_status_monitor_poll(&monitor, &svc, 23100, false));
    assert(deneb_flow_inflight(&svc.flow) == 3);
    assert(svc.status.head_report_count == 1 && isnan(svc.status.head_report_target));
    expect_offline(&svc);
    report(peer, "B21.0/0.0@0\n");
    assert(deneb_status_monitor_poll(&monitor, &svc, 23200, false));
    assert(svc.status.error.code == DENEB_ERROR_NONE && svc.status.bed_t_cur == 21);

    /* A real failing read, independently of the poll error path. */
    int sink = open("/dev/null", O_WRONLY);
    assert(sink >= 0 && dup2(sink, svc.serial.fd) == svc.serial.fd);
    close(sink);
    close(peer);
    assert(deneb_status_monitor_poll(&monitor, &svc, 23300, false));
    expect_offline(&svc);
    assert(!svc.serial_ready && svc.serial.fd == -1);
    assert(deneb_flow_inflight(&svc.flow) == 0 && svc.status.head_t_cur == 0);
    peer = prepare_link();
    assert(!deneb_status_monitor_poll(&monitor, &svc, 24299, false));
    assert(!svc.serial_ready);
    assert(!deneb_status_monitor_poll(&monitor, &svc, 24300, false));
    assert(svc.serial_ready);
    expect_offline(&svc);
    report(peer, "ok\nB:20 /0\n");
    assert(!deneb_status_monitor_poll(&monitor, &svc, 24400, false));
    expect_offline(&svc);
    report(peer, "T:22 /0\n");
    assert(deneb_status_monitor_poll(&monitor, &svc, 24500, false));
    assert(svc.status.head_report_count == 1 && svc.status.head_report_target == 0);
    assert(svc.status.error.code == DENEB_ERROR_NONE && svc.status.head_t_cur == 22);

    /* Head-only updates cannot keep a stale bed reading alive. */
    report(peer, "T:24 /0\n");
    assert(deneb_status_monitor_poll(&monitor, &svc, 29400, false));
    assert(!svc.serial_ready);
    expect_offline(&svc);
    close(peer);
    peer = prepare_link();
    assert(!deneb_status_monitor_poll(&monitor, &svc, 30400, false));
    assert(svc.serial_ready);
    assert(!deneb_status_monitor_poll(&monitor, &svc, 30500, true));
    assert(!svc.serial_ready);
    expect_offline(&svc);
    close(peer);

    peer = prepare_link();
    report(peer, "Error:Thermal runaway\n");
    assert(deneb_status_monitor_poll(&monitor, &svc, 32500, false));
    assert(!svc.serial_ready && svc.status.fault);
    expect_fault_snapshot(&svc.status, true, true);
    unsigned before = opens;
    assert(!deneb_status_monitor_poll(&monitor, &svc, 60000, false));
    assert(opens == before && svc.status.error.code == DENEB_ERROR_THERMAL);
    close(peer);
}

static void test_controller_identity(void)
{
    deneb_print_service_t svc;
    deneb_print_service_init(&svc);
    int peer = prepare_link();
    assert(deneb_print_service_open_motion(&svc) == 0);
    assert(deneb_print_service_poll_motion(&svc) == 0);
    unsigned char startup[30];
    assert(recv(peer, startup, 10, MSG_WAITALL) == 10 && !memcmp(startup + 4, "M105", 4));
    expect_quiet(peer);
    report(peer, "ok\n");
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(recv(peer, startup, sizeof(startup), MSG_WAITALL) == sizeof(startup));
    report(peer, "FIRMWARE_NAME:Marlin\nok\nok\nok\n");
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(!strcmp(svc.status.firmware, "Marlin") && !svc.status.pcb_id_valid);
    assert(svc.firmware_probe_pending);
    svc.firmware_probe_ticks = 19;
    svc.gcode_queue_active = 1;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    expect_quiet(peer);
    svc.gcode_queue_active = 0;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    unsigned char request[10];
    assert(recv(peer, request, sizeof(request), MSG_WAITALL) == sizeof(request));
    assert(memcmp(request + 4, "M115", 4) == 0);
    report(peer, " MACHINE_TYPE:E2 PCB_ID:4 BUILD:\"Jan  1");
    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(!svc.status.pcb_id_valid && svc.status.pcb_id == 0 && svc.firmware_probe_pending);
    report(peer, " 2000 00:00:00\"\r\nok\n");
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(!svc.firmware_probe_pending);
    char json[1536], retained[256] = "";
    deneb_backend_status_state_t screen = {0};
    assert(deneb_status_serialize_payload(&svc.status, json, sizeof(json)) > 0);
    assert(deneb_status_state_apply_json(&screen, NULL, json, retained, sizeof(retained),
                                         NULL, 0) == 0);
    assert(screen.pcb_id_valid && screen.pcb_id == 4);
    assert(!strcmp(screen.machine_type, "E2"));
    assert(!strcmp(screen.firmware, "Jan  1 2000 00:00:00"));
    deneb_print_service_close(&svc);
    close(peer);
    peer = prepare_link();
    assert(deneb_print_service_open_motion(&svc) == 0);
    assert(!svc.status.pcb_id_valid && svc.status.pcb_id == 0);
    assert(!svc.status.machine_type[0] && !svc.status.firmware[0]);
    deneb_print_service_close(&svc);
    close(peer);
}

int main(void)
{
    test_reconnect();
    test_controller_identity();
    deneb_print_service_t svc;
    char reply[128];
    int wire[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire) == 0);
    deneb_print_service_init(&svc);
    svc.serial.fd = wire[0];
    svc.serial_ready = 1;

    const char *frames[] = {"JOB<{}", "ABORT<{}", "ACK_FILE_REJECT<123", "GCODE<{\"gcode\":[\"G28\"]}"};
    for (size_t i = 0; i < sizeof(frames) / sizeof(frames[0]); i++) {
        assert(deneb_printsvc_ipc_handle_frame(&svc, frames[i], reply, sizeof(reply)) < 0);
        assert(strstr(reply, "controller status only"));
    }
    assert(!deneb_print_service_has_active_work(&svc));
    expect_quiet(wire[1]);

    svc.startup_status_probe_pending = 1;
    svc.firmware_probe_pending = 1;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    const char *probes[] = {"M115", "M105", "M114"};
    for (unsigned i = 0; i < 3; ++i) {
        unsigned char packet[10];
        assert(recv(wire[1], packet, sizeof(packet), MSG_WAITALL) == sizeof(packet));
        assert(packet[0] == 0xff && packet[1] == 0xff);
        assert(packet[2] == i && packet[3] == 4);
        assert(memcmp(packet + 4, probes[i], 4) == 0);
    }
    expect_quiet(wire[1]);

    const char report[] = "T:23.5 /0.0 B:21.0 /0.0\n";
    assert(write(wire[1], report, sizeof(report) - 1) == sizeof(report) - 1);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(svc.status.head_t_cur == 23.5f && svc.status.bed_t_cur == 21.0f);

    deneb_flow_clear_inflight(&svc.flow);
    unsigned next = svc.flow.next_sequence;
    const char *unsafe[] = {"G28", "M104 S210", "M140 S0", "M105\nG1 X1", "M114 S1"};
    for (size_t i = 0; i < sizeof(unsafe) / sizeof(unsafe[0]); i++)
        assert(deneb_motion_sender_send_gcode(&svc.flow, &svc.serial, 1, unsafe[i]) < 0);
    assert(svc.flow.next_sequence == next);
    assert(deneb_flow_inflight(&svc.flow) == 0);
    expect_quiet(wire[1]);

    const char fault[] = "Error:Thermal runaway\nResend: 0\n";
    assert(write(wire[1], fault, sizeof(fault) - 1) == sizeof(fault) - 1);
    assert(deneb_print_service_poll_motion(&svc) < 0);
    assert(svc.status.fault && svc.status.state == DENEB_PRINT_STATE_ERROR);
    expect_fault_snapshot(&svc.status, false, false);
    deneb_status_t partial = svc.status;
    partial.head_report_count = 0;
    partial.head_t_cur = partial.bed_t_cur = 0;
    expect_fault_snapshot(&partial, true, false);
    expect_quiet(wire[1]);
    deneb_print_service_close(&svc);
    close(wire[1]);
    return 0;
}
