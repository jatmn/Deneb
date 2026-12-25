/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "plate.h"
#include "gcode_control.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

/* Occupancy belongs to the printer, never a removable card or a job UUID.
 * Persist only the existence of an empty file. A restarted service issues a
 * fresh acknowledgement token, even for a reprint of the same file. */
#define MARKER "plate-occupied"

static int settings(const deneb_print_service_t *svc)
{
    return open(svc->plate_directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

static bool new_token(uint64_t *token)
{
    return getrandom(token, sizeof(*token), GRND_NONBLOCK) == sizeof(*token) && *token;
}

bool deneb_plate_restore(deneb_print_service_t *svc, const char *directory)
{
    svc->plate_directory = directory;
    svc->plate_restore_failed = true;
    svc->status.plate_id = 0;
    int dir = settings(svc);
    if (dir < 0)
        return false;
    struct stat st;
    uint64_t token = 0;
    bool ok = fstatat(dir, MARKER, &st, AT_SYMLINK_NOFOLLOW) ?
              errno == ENOENT : S_ISREG(st.st_mode) && new_token(&token);
    svc->plate_restore_failed = !ok;
    close(dir);
    if (ok) {
        svc->status.plate_id = token;
        svc->status.plate_job_uuid[0] = '\0';
    }
    return ok;
}

bool deneb_plate_claim(deneb_print_service_t *svc)
{
    if (svc->plate_restore_failed)
        return false;
    if (!svc->plate_directory)
        return true;
    uint64_t token;
    if (svc->status.plate_id || !new_token(&token))
        return false;
    int dir = settings(svc);
    if (dir < 0)
        return false;
    int fd = openat(dir, MARKER, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        close(dir);
        return false;
    }
    /* Until both syncs succeed, refuse the job. Even an uncertain write
     * requires local inspection before another attempt. */
    svc->status.plate_id = token;
    bool ok = !fsync(fd);
    ok = !close(fd) && ok && !fsync(dir);
    close(dir);
    return ok;
}

bool deneb_plate_clear(deneb_print_service_t *svc, uint64_t token)
{
    if (!token || !svc->plate_directory || token != svc->status.plate_id ||
        svc->status.fault || svc->startup_heat_off || deneb_print_service_has_active_work(svc) ||
        deneb_gcode_control_heater_targets_active(svc) ||
        (svc->status.state != DENEB_PRINT_STATE_IDLE &&
         svc->status.state != DENEB_PRINT_STATE_COMPLETE))
        return false;
    int dir = settings(svc);
    if (dir < 0)
        return false;
    /* A previous unlink can have succeeded with an uncertain sync. */
    bool ok = (!unlinkat(dir, MARKER, 0) || errno == ENOENT) && !fsync(dir);
    close(dir);
    if (ok) {
        svc->status.plate_id = 0;
        svc->status.plate_job_uuid[0] = '\0';
        /* Until here, say why the service ended the job. */
        if (svc->status.error.code == DENEB_ERROR_BED_TIMEOUT ||
            svc->status.error.code == DENEB_ERROR_NOZZLE_TIMEOUT ||
            svc->status.error.code == DENEB_ERROR_JOB_UNREADABLE)
            deneb_error_clear(&svc->status.error);
    }
    return ok;
}
