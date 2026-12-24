/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "diagnostics_export.h"
#include "controller_fault.h"
#ifdef DENEB_IMAGE_STORAGE
#include "sd_card.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <time.h>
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

typedef struct {
    char *text;
    size_t size, used;
    bool full;
} output_t;

static void put(output_t *out, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(out->text + out->used, out->size - out->used, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= out->size - out->used)
        out->full = true;
    else
        out->used += (size_t)n;
}

/* The current fault, or the newest one in the log. The status names no
 * time, so take it from the log when both describe the same fault. */
static void put_fault(output_t *out, const deneb_backend_status_state_t *s,
                      const deneb_log_extract_t *log)
{
    const char *key = log ? log->fault_key : "", *detail = log ? log->fault_detail : "";
    const char *time = key[0] && log->fault_time[0] ? log->fault_time : NULL;
    if (s->connected && s->error_key[0] && strcmp(s->error_key, "none")) {
        if (strcmp(key, s->error_key) || strcmp(detail, s->error_detail))
            time = NULL;
        key = s->error_key;
        detail = s->error_detail;
    }
    if (!key[0]) {
        put(out, ",\n\"last_fault\":null");
        return;
    }
    char word[sizeof(s->error_key)], text[sizeof(s->error_detail)];
    deneb_log_plain_text(word, sizeof(word), key);
    deneb_log_plain_text(text, sizeof(text), detail);
    const deneb_controller_fault_t *known = deneb_controller_fault(key, detail);
    put(out, ",\n\"last_fault\":{");
    put(out, time ? "\"time\":\"%s\"" : "\"time\":null", time);
    put(out, ",\"key\":\"%s\"", word);
    put(out, known ? ",\"code\":\"%s\"" : ",\"code\":null", known ? known->code : "");
    put(out, ",\"text\":\"%s\"}", text);
}

int deneb_diagnostics_summary(const deneb_backend_status_state_t *s,
                              const deneb_diagnostics_facts_t *facts,
                              char *out, size_t out_sz)
{
    if (!out || !out_sz)
        return -1;
    out[0] = 0;
    if (!s || !facts)
        return -1;

    output_t json = {.text = out, .size = out_sz};
    char version[64], machine[sizeof(s->machine_type)], firmware[sizeof(s->firmware)];
    deneb_log_plain_text(version, sizeof(version), facts->version);
    put(&json, "{\"schema\":2,\"deneb\":\"%s\",\"time\":\"%s\",\"uptime_s\":%ld,\"connected\":%d",
        version, facts->time, facts->uptime_s, s->connected);
    if (s->connected) {
        char nozzle[16], bed[16], air[16];
        deneb_log_plain_text(machine, sizeof(machine), s->machine_type);
        deneb_log_plain_text(firmware, sizeof(firmware), s->firmware);
        put(&json, ",\n\"controller\":\"%s\",\"machine\":\"%s\",\"pcb\":%d", firmware, machine,
            s->pcb_id_valid ? s->pcb_id : -1);
        put(&json,
            ",\n\"printing\":%d,\"paused\":%d,\"fault\":%d,"
            "\"air_manager\":%d,\"nozzle_deci_c\":%s,\"bed_deci_c\":%s,\"volume_deci_c\":%s,"
            "\"sent\":%d,\"ack\":%d,\"resend\":%d,\"reject\":%d",
            s->is_printing, s->is_paused, s->has_error, s->topcap_present,
            temperature(nozzle, s->nozzle_temp_cur, s->nozzle_temp_missing),
            temperature(bed, s->bed_temp_cur, s->bed_temp_missing),
            temperature(air, s->topcap_temp_cur, !s->topcap_present),
            s->flow_sent, s->flow_ack, s->flow_resend, s->flow_reject);
    }
    put_fault(&json, s, facts->log);
    if (!facts->log) {
        put(&json, ",\n\"log\":null}\n");
    } else {
        put(&json, ",\n\"log\":[");
        for (unsigned i = 0; i < facts->log->count; ++i)
            put(&json, "%s\n\"%s\"", i ? "," : "", deneb_log_extract_line(facts->log, i));
        put(&json, "\n]}\n");
    }
    if (json.full) {
        out[0] = 0;
        return -1;
    }
    return (int)json.used;
}

static bool read_log(deneb_log_extract_t *log)
{
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    /* Somebody asked for this file. Allow the card check its time. */
    if (deneb_sd_acquire_action(&lease, false))
        return false;
    int dir = openat(lease.volume, DENEB_SD_LOG_DIR,
                     O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    bool ok = dir >= 0 && deneb_log_extract(dir, log);
    if (dir >= 0)
        close(dir);
    deneb_sd_release(&lease);
    return ok;
#else
    (void)log;
    return false;
#endif
}

char *deneb_diagnostics_report(const deneb_backend_status_state_t *state,
                               const char *version, int *count)
{
    char *json = malloc(DENEB_DIAGNOSTICS_SUMMARY_SIZE);
    deneb_log_extract_t *log = malloc(sizeof(*log));
    deneb_diagnostics_facts_t facts = {.version = version, .uptime_s = -1};
    struct timespec up;
    struct tm tm;
    time_t now = time(NULL);
    if (!clock_gettime(CLOCK_BOOTTIME, &up))
        facts.uptime_s = (long)up.tv_sec;
    if (localtime_r(&now, &tm))
        strftime(facts.time, sizeof(facts.time), "%Y-%m-%dT%H:%M:%S%z", &tm);
    if (log && read_log(log))
        facts.log = log;
    *count = json ? deneb_diagnostics_summary(state, &facts, json, DENEB_DIAGNOSTICS_SUMMARY_SIZE) : -1;
    free(log);
    if (*count < 0) {
        free(json);
        return NULL;
    }
    return json;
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

deneb_export_result_t deneb_diagnostics_export_usb(const char *json, int count)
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
            deneb_export_result_t result = deneb_diagnostics_write_at(dir, json, count);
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
