/* SPDX-License-Identifier: MPL-2.0 */
#include "config.h"
#include "diagnostics_log.h"
#include "ipc_zmq.h"

#include <stdio.h>
#include <string.h>

#ifndef DENEB_PRINTSVC_STATUS_ONLY
#error The RAM monitor requires the status-only sender and IPC restrictions
#endif

int main(int argc, char **argv)
{
    deneb_print_service_t svc;

    if (argc != 2 || strcmp(argv[1], "--status-only") != 0)
        return 2;

    deneb_print_service_init(&svc);
    if (deneb_print_service_open_motion(&svc) != 0) {
        fprintf(stderr, "deneb-printsvc: motion serial unavailable\n");
        return 1;
    }
    deneb_diagnostics_log_open(NULL);
    return deneb_printsvc_ipc_run(&svc);
}
