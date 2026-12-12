/* SPDX-License-Identifier: MPL-2.0 */
#include "status_monitor.h"

#ifndef DENEB_PRINTSVC_STATUS_ONLY
#error Only the read-only RAM monitor may reconnect automatically
#endif

#define REPORT_TIMEOUT_MS 5000
#define MAX_RETRY_MS 8000

/* The UI treats the error key as unavailable. Keep probing without putting
 * the service into a latched controller fault state. */
static void mark_unavailable(deneb_status_t *status)
{
    status->error = deneb_error_make(DENEB_ERROR_SERIAL, "Controller unavailable");
    status->error.key = "controller_unavailable";
}

static void retry_later(deneb_status_monitor_t *monitor,
                        deneb_print_service_t *svc, long long now_ms)
{
    deneb_print_service_close(svc);
    deneb_flow_clear_inflight(&svc->flow);
    svc->flow.handling_resend = 0;
    deneb_status_init(&svc->status);
    if (monitor->retry_delay_ms == 0)
        monitor->retry_delay_ms = 1000;
    else if (monitor->retry_delay_ms < MAX_RETRY_MS)
        monitor->retry_delay_ms *= 2;
    monitor->retry_at_ms = now_ms + monitor->retry_delay_ms;
}

bool deneb_status_monitor_poll(deneb_status_monitor_t *monitor,
                               deneb_print_service_t *svc,
                               long long now_ms, bool poll_error)
{
    deneb_status_t *status = &svc->status;
    bool was_live = status->error.code == DENEB_ERROR_NONE;

    /* A controller fault stays latched. Never clear it as a link failure. */
    if (status->fault)
        return false;
    if (!svc->serial_ready) {
        if (now_ms < monitor->retry_at_ms)
            return false;
        if (deneb_print_service_open_motion(svc) != 0)
            goto lost;
        monitor->head_deadline_ms = monitor->bed_deadline_ms = now_ms + REPORT_TIMEOUT_MS;
    }

    unsigned head = status->head_report_count;
    unsigned bed = status->bed_report_count;
    int rc = poll_error ? -1 : deneb_print_service_poll_motion(svc);
    if (status->fault) {
        deneb_print_service_close(svc);
        return true;
    }
    if (rc < 0)
        goto lost;

    /* Acknowledgements and firmware replies cannot refresh temperatures. */
    if (head != status->head_report_count)
        monitor->head_deadline_ms = now_ms + REPORT_TIMEOUT_MS;
    if (bed != status->bed_report_count)
        monitor->bed_deadline_ms = now_ms + REPORT_TIMEOUT_MS;
    if (now_ms >= monitor->head_deadline_ms || now_ms >= monitor->bed_deadline_ms)
        goto lost;
    if (status->head_report_count && status->bed_report_count) {
        monitor->retry_delay_ms = 0;
        deneb_error_clear(&status->error);
        return !was_live;
    }
    if (!was_live)
        return false;
    mark_unavailable(status);
    return true;

lost:
    retry_later(monitor, svc, now_ms);
    mark_unavailable(status);
    return was_live;
}
