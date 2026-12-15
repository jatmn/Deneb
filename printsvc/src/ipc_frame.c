/* SPDX-License-Identifier: MPL-2.0 */
#include "ipc_zmq.h"

#include "command.h"
#include "command_reply.h"

int deneb_printsvc_ipc_handle_frame(deneb_print_service_t *svc,
                                    const char *frame,
                                    char *reply, size_t reply_sz)
{
    if (!svc || !frame || !reply || reply_sz == 0)
        return -1;

#ifdef DENEB_PRINTSVC_STATUS_ONLY
    deneb_command_reply_error(reply, reply_sz, "controller status only");
    return -1;
#else
    deneb_command_t cmd;
    int parsed = deneb_command_parse(frame, &cmd);
    /* Dismissing a notice touches no controller state. Allow only that. */
    if (svc->status.error.code == DENEB_ERROR_FIRMWARE_UNVERIFIED &&
        (parsed != 0 || cmd.type != DENEB_COMMAND_DISMISS_NOTICE)) {
        deneb_command_reply_error(reply, reply_sz, svc->status.error.detail);
        return -1;
    }
    if (parsed != 0) {
        deneb_command_reply_error(reply, reply_sz, "bad command");
        return -1;
    }

    return deneb_print_service_handle_command(svc, &cmd, reply, reply_sz);
#endif
}
