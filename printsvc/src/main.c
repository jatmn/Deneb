/* SPDX-License-Identifier: MPL-2.0 */
#include "ipc_zmq.h"
#include "config.h"
#include "diagnostics_log.h"
#include "job_control.h"
#include "motion_firmware.h"
#include "plate.h"
#include "print_control.h"
#include "service.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static volatile sig_atomic_t stopping;

#ifdef DENEB_IMAGE_STORAGE
static void request_stop(int sig)
{
    (void)sig;
    stopping = 1;
}
#endif

static int smoke_test(void)
{
    deneb_print_service_t svc;
    char frame[1024];

    deneb_print_service_init(&svc);
    if (deneb_status_serialize_frame(&svc.status, frame, sizeof(frame)) < 0)
        return 1;
    if (strncmp(frame, "10001<", 6) != 0)
        return 1;
    return 0;
}

static void local_job_smoke_emit(const char *phase, const deneb_status_t *status)
{
    deneb_print_phase_t print_phase;

    if (!phase || !status)
        return;

    print_phase = deneb_print_control_phase_from_state(status->state);
    printf("phase=%s deneb_state=%s native_active=%s "
           "native_stop_allowed=%s source=%s rc=0\n",
           phase,
           deneb_print_control_phase_name(print_phase),
           deneb_print_control_phase_active(print_phase) ? "true" : "false",
           deneb_print_control_phase_stop_allowed(print_phase) ? "true" : "false",
           status->source[0] ? status->source : "none");
}

static int local_job_smoke(const char *path)
{
    deneb_print_service_t svc;
    char frame[640];
    char reply[128];
    int rc = 1;

    if (!path || !*path)
        return 1;
    if (strchr(path, '"') || strchr(path, '\\'))
        return 1;
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    /* The status name check below needs the whole name in the field. */
    if (strlen(name) >= sizeof(svc.status.file)) {
        fprintf(stderr, "local job name is longer than the %zu-byte status file name\n",
                sizeof(svc.status.file) - 1);
        return 1;
    }

    if (snprintf(frame, sizeof(frame),
                 "JOB<{\"file\":\"%s\",\"source\":\"USB\","
                 "\"uuid\":\"deneb-local-smoke\"}",
                 path) >= (int)sizeof(frame))
        return 1;

    deneb_print_service_init(&svc);
    int check = deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply));
    /* A pending reservation proves neither file protection nor admission.
     * Poll only the check, never preparation or the controller. */
    for (int i = 0; !check && svc.job_check && i < 3000; ++i) {
        check = deneb_job_control_poll_check(&svc);
        if (svc.job_check)
            nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
    }
    if (check) {
        if (svc.status.error.detail[0])
            fprintf(stderr, "local job rejected: %s\n", svc.status.error.detail);
        goto out;
    }
    if (svc.job_check || !svc.job_active || !deneb_gcode_stream_protected(&svc.job_stream))
        goto out;
    if (strcmp(svc.status.file, name) != 0)
        goto out;
    if (strcmp(svc.status.source, "USB") != 0)
        goto out;
    printf("job_protection=%s\n", svc.job_stream.sealed ? "sealed-copy" : "read-lease");
    local_job_smoke_emit("local-job-accepted", &svc.status);

    if (deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply,
                                        sizeof(reply)) != 0)
        goto out;
    if (svc.job_active)
        goto out;
    if (strcmp(svc.status.file, "none") != 0)
        goto out;
    local_job_smoke_emit("local-job-aborted-state", &svc.status);

    rc = 0;
out:
    deneb_print_service_close(&svc);
    return rc;
}

int main(int argc, char **argv)
{
    deneb_print_service_t svc;
#ifndef DENEB_IMAGE_STORAGE
    int allow_programming = 0;
#endif
    int dry_run = 0;

    if (argc > 1 && strcmp(argv[1], "--smoke-test") == 0)
        return smoke_test();
    if (argc > 2 && strcmp(argv[1], "--local-job-smoke") == 0)
        return local_job_smoke(argv[2]);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dry-run") == 0)
            dry_run = 1;
#ifndef DENEB_IMAGE_STORAGE
        else if (strcmp(argv[i], "--program-motion-firmware") == 0)
            allow_programming = 1;
#endif
        else {
            fprintf(stderr, "deneb-printsvc: unknown option: %s\n", argv[i]);
            return 2;
        }
    }

#ifdef DENEB_IMAGE_STORAGE
    /* Only set a flag in signal context. Drain the queue on the main thread. */
    struct sigaction action = {.sa_handler = request_stop};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) || sigaction(SIGINT, &action, NULL)) {
        perror("deneb-printsvc: shutdown handler");
        return 1;
    }
#endif
    int rc = 0;
    deneb_print_service_init(&svc);
#ifdef DENEB_IMAGE_STORAGE
    svc.job_policy_dir = "/etc/deneb";
#endif
    if (deneb_diagnostics_log_open(NULL))
        fputs("deneb-printsvc: diagnostics unavailable at startup\n", stderr);
    if (stopping)
        goto out;
#ifdef DENEB_IMAGE_STORAGE
#ifndef DENEB_PRINTSVC_STATUS_ONLY
    if (!dry_run && !deneb_plate_restore(&svc, "/etc/deneb")) {
        fputs("deneb-printsvc: build plate record unavailable\n", stderr);
        rc = 1;
        goto out;
    }
#endif
    /* The receipt and bundled file must both match the installed verifier's
     * pin. Physical readback belongs to the separate maintenance tool. */
    char digest[65];
    deneb_motion_fw_result_t fw = deneb_motion_firmware_check_cache(
        DENEB_MOTION_FW_HEX, DENEB_MOTION_FW_CACHE, digest);
    if (fw != DENEB_MOTION_FW_CACHE_MATCH || strcmp(digest, DENEB_MOTION_FW_SHA256) != 0) {
        /* Stay available to report the fault. Never open the UART or
         * accept commands while the installed receipt is unconfirmed. */
        const char *detail = "Controller firmware verification unavailable";
        if (fw == DENEB_MOTION_FW_CACHE_MATCH)
            detail = "Controller firmware differs from the pinned image";
        else if (fw == DENEB_MOTION_FW_PROGRAM_REQUIRED)
            detail = "No matching controller firmware receipt";
        fprintf(stderr, "deneb-printsvc: %s. Motion disabled.\n", detail);
        svc.status.fault = true;
        svc.status.state = DENEB_PRINT_STATE_ERROR;
        svc.status.error = deneb_error_make(DENEB_ERROR_FIRMWARE_UNVERIFIED, detail);
        if (!stopping)
            rc = deneb_printsvc_ipc_run(&svc, &stopping);
        goto out;
    }
#else
    deneb_motion_fw_result_t fw = deneb_motion_firmware_ensure(
        DENEB_MOTION_FW_HEX, DENEB_MOTION_FW_CACHE, DENEB_MOTION_FW_PROGRAMMER,
        allow_programming);
    if (fw == DENEB_MOTION_FW_ERROR) {
        fprintf(stderr, "deneb-printsvc: motion firmware verification unavailable\n");
    } else if (fw == DENEB_MOTION_FW_PROGRAM_REQUIRED) {
        fprintf(stderr, "deneb-printsvc: motion firmware programming required but not enabled\n");
    }
#endif
    if (stopping)
        goto out;
    if (!dry_run && deneb_print_service_open_motion(&svc) != 0) {
        fprintf(stderr, "deneb-printsvc: motion serial unavailable\n");
        rc = 1;
        goto out;
    }
    svc.startup_heat_off = !dry_run;
    if (dry_run) {
        fprintf(stderr, "deneb-printsvc: dry-run mode; motion serial disabled\n");
    }

    rc = deneb_printsvc_ipc_run(&svc, &stopping);
out:
    deneb_print_service_close(&svc);
    deneb_diagnostics_log_close();
    return rc;
}
