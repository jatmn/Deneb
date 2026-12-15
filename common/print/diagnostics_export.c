/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "diagnostics_export.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

/* Keep formatting independent of the process locale and reject unavailable
 * or implausible sensor values before any floating point to int conversion. */
static const char *temperature(char value[16], float c, bool missing)
{
    if (missing || !isfinite(c) || c < -100 || c > 500)
        return "null";
    snprintf(value, 16, "%d", (int)(c * 10 + (c < 0 ? -0.5f : 0.5f)));
    return value;
}

int deneb_diagnostics_summary(const deneb_backend_status_state_t *s,
                              char *out, size_t out_sz)
{
    if (!out || !out_sz)
        return -1;
    out[0] = 0;
    if (!s)
        return -1;

    int n;
    if (!s->connected) {
        n = snprintf(out, out_sz, "{\"schema\":1,\"connected\":0}\n");
    } else {
        char nozzle[16], bed[16], air[16];
        n = snprintf(out, out_sz,
            "{\"schema\":1,\"connected\":1,\"printing\":%d,\"paused\":%d,\"fault\":%d,"
            "\"air_manager\":%d,\"nozzle_deci_c\":%s,\"bed_deci_c\":%s,\"volume_deci_c\":%s,"
            "\"sent\":%d,\"ack\":%d,\"resend\":%d,\"reject\":%d}\n",
            s->is_printing, s->is_paused, s->has_error, s->topcap_present,
            temperature(nozzle, s->nozzle_temp_cur, s->nozzle_temp_missing),
            temperature(bed, s->bed_temp_cur, s->bed_temp_missing),
            temperature(air, s->topcap_temp_cur, !s->topcap_present),
            s->flow_sent, s->flow_ack, s->flow_resend, s->flow_reject);
    }
    if (n < 0 || (size_t)n >= out_sz) {
        out[0] = 0;
        return -1;
    }
    return n;
}

deneb_export_result_t deneb_diagnostics_export_at(
    int dir, const deneb_backend_status_state_t *state)
{
    char json[DENEB_DIAGNOSTICS_SUMMARY_SIZE];
    int count = deneb_diagnostics_summary(state, json, sizeof(json));
    return count < 0 ? DENEB_EXPORT_FAILED : deneb_diagnostics_write_at(dir, json, count);
}

deneb_export_result_t deneb_diagnostics_write_at(int dir, const char *json, int count)
{
    if (!json || count <= 0 || dir < 0)
        return DENEB_EXPORT_FAILED;
    int fd = openat(dir, DENEB_DIAGNOSTICS_FILENAME,
                    O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return errno == EEXIST ? DENEB_EXPORT_EXISTS : DENEB_EXPORT_FAILED;

    int offset = 0;
    while (offset < count) {
        ssize_t n = write(fd, json + offset, (size_t)(count - offset));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        offset += (int)n;
    }
    struct stat written, visible;
    bool ok = offset == count && !fsync(fd) && !fstat(fd, &written) &&
              written.st_size == count;
    if (close(fd))
        ok = false;
    /* Never unlink on failure. The name could have been replaced while
     * writing. Tell the user to check the drive for an incomplete file. */
    if (!ok || fsync(dir) ||
        fstatat(dir, DENEB_DIAGNOSTICS_FILENAME, &visible, AT_SYMLINK_NOFOLLOW) ||
        !S_ISREG(visible.st_mode) || visible.st_dev != written.st_dev ||
        visible.st_ino != written.st_ino || visible.st_size != count)
        return DENEB_EXPORT_FAILED;
    return DENEB_EXPORT_SAVED;
}

/* A directory left behind by an absent drive must never receive an export.
 * Verify the mounted device's kernel ancestry without reading USB strings. */
static bool usb_device(dev_t dev)
{
    char path[64], target[512];
    snprintf(path, sizeof(path), "/sys/dev/block/%u:%u", major(dev), minor(dev));
    ssize_t n = readlink(path, target, sizeof(target));
    if (n <= 0 || (size_t)n >= sizeof(target))
        return false;
    target[n] = 0;
    const char *bus = strstr(target, "/usb");
    if (!bus)
        return false;
    bus += 4;
    size_t digits = strspn(bus, "0123456789");
    return digits && bus[digits] == '/' && strstr(bus + digits, "/block/sd");
}

deneb_export_result_t deneb_diagnostics_export_usb(
    const deneb_backend_status_state_t *state)
{
    static const struct { const char *base, *name; } mounts[] = {
        {"/mnt", "sda1"}, {"/mnt", "usb"}, {"/media", "usb"}
    };
    const int flags = O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW;
    for (size_t i = 0; i < sizeof(mounts) / sizeof(mounts[0]); i++) {
        int parent = open(mounts[i].base, flags);
        if (parent < 0)
            continue;
        int dir = openat(parent, mounts[i].name, flags);
        struct stat base, root, current;
        struct statvfs fs;
        if (dir >= 0 && !fstat(parent, &base) && !fstat(dir, &root) &&
            root.st_dev != base.st_dev && usb_device(root.st_dev) &&
            !fstatvfs(dir, &fs) && !(fs.f_flag & ST_RDONLY)) {
            deneb_export_result_t result = deneb_diagnostics_export_at(dir, state);
            if (fstatat(parent, mounts[i].name, &current, AT_SYMLINK_NOFOLLOW) ||
                current.st_dev != root.st_dev || current.st_ino != root.st_ino ||
                !usb_device(root.st_dev))
                result = DENEB_EXPORT_FAILED;
            close(dir);
            close(parent);
            return result;
        }
        if (dir >= 0)
            close(dir);
        close(parent);
    }
    return DENEB_EXPORT_NO_USB;
}
