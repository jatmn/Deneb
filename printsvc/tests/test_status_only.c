/* SPDX-License-Identifier: MPL-2.0 */
#include "ipc_zmq.h"
#include "motion_sender.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void expect_quiet(int fd)
{
    char c;
    assert(read(fd, &c, 1) < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
}

int main(void)
{
    deneb_print_service_t svc;
    char reply[128];
    int wire[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire) == 0);
    deneb_print_service_init(&svc);
    svc.serial.fd = wire[0];
    svc.serial_ready = 1;

    const char *frames[] = {"JOB<{}", "ABORT<{}", "GCODE<{\"gcode\":[\"G28\"]}"};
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
    expect_quiet(wire[1]);
    deneb_print_service_close(&svc);
    close(wire[1]);
    return 0;
}
