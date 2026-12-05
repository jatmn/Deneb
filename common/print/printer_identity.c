/* SPDX-License-Identifier: MPL-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "printer_identity.h"

#include "print_state_rules.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

typedef struct {
    dev_t dev;
    ino_t ino;
    off_t size;
    struct timespec ctim;
    int present;
} uci_file_stamp_t;

static int uci_stamps_unchanged(const char *const *paths, size_t count,
                                uci_file_stamp_t *stamps, int *any_present)
{
    int unchanged = 1;
    int present = 0;
    for (size_t i = 0; i < count; i++) {
        struct stat st;
        uci_file_stamp_t observed = {0};
        if (stat(paths[i], &st) == 0) {
            observed.dev = st.st_dev;
            observed.ino = st.st_ino;
            observed.size = st.st_size;
            observed.ctim = st.st_ctim;
            observed.present = 1;
            present = 1;
        }
        if (stamps[i].present != observed.present ||
            stamps[i].dev != observed.dev ||
            stamps[i].ino != observed.ino ||
            stamps[i].size != observed.size ||
            stamps[i].ctim.tv_sec != observed.ctim.tv_sec ||
            stamps[i].ctim.tv_nsec != observed.ctim.tv_nsec) {
            unchanged = 0;
        }
        stamps[i] = observed;
    }
    if (any_present)
        *any_present = present;
    return unchanged;
}

void deneb_printer_identity_copy_line_or_default(const char *value,
                                                 const char *fallback,
                                                 char *out,
                                                 size_t out_sz)
{
    size_t len;

    if (!out || out_sz == 0)
        return;

    snprintf(out, out_sz, "%s",
             value && *value ? value : (fallback ? fallback : ""));
    len = strlen(out);
    while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r' ||
                       out[len - 1] == ' ' || out[len - 1] == '\t')) {
        out[--len] = '\0';
    }
    if (out[0] == '\0')
        snprintf(out, out_sz, "%s", fallback ? fallback : "");
}

void deneb_printer_identity_hostname(char *out, size_t out_sz)
{
    FILE *f;
    char line[128] = "";

    if (!out || out_sz == 0)
        return;

    f = fopen("/proc/sys/kernel/hostname", "r");
    if (f) {
        (void)fgets(line, sizeof(line), f);
        fclose(f);
    }
    deneb_printer_identity_copy_line_or_default(line,
                                                DENEB_PRINTER_DEFAULT_HOSTNAME,
                                                out, out_sz);
}

void deneb_printer_identity_friendly_name(char *out, size_t out_sz)
{
    FILE *f;
    char line[128] = "";
    char hostname[128];

    if (!out || out_sz == 0)
        return;

    deneb_printer_identity_hostname(hostname, sizeof(hostname));
    f = popen("uci -q get ultimaker.option.printer_name 2>/dev/null", "r");
    if (f) {
        (void)fgets(line, sizeof(line), f);
        pclose(f);
    }
    deneb_printer_identity_copy_line_or_default(line, hostname, out, out_sz);
}

void deneb_printer_identity_normalize_guid(const char *value,
                                            char *out, size_t out_sz)
{
    if (!out || out_sz == 0)
        return;

    deneb_printer_identity_copy_line_or_default(value,
                                                DENEB_PRINTER_DEFAULT_GUID,
                                                out, out_sz);
    for (size_t i = 0; out[i]; i++)
        out[i] = (char)tolower((unsigned char)out[i]);
    if (!deneb_print_is_cluster_guid(out))
        snprintf(out, out_sz, "%s", DENEB_PRINTER_DEFAULT_GUID);
}

void deneb_printer_identity_guid(char *out, size_t out_sz)
{
    static const char *const uci_paths[] = {
        "/etc/config/ultimaker",
        "/etc/config/deneb",
        "/tmp/.uci/ultimaker",
        "/tmp/.uci/deneb",
        "/var/run/uci/ultimaker",
        "/var/run/uci/deneb",
    };
    static uci_file_stamp_t cached_stamps[6];
    static struct timespec cached_at;
    static char cached_guid[48];
    static int cache_valid = 0;
    struct timespec now;
    int clock_ok;
    int unchanged;
    int any_present = 0;
    FILE *f;
    char line[96] = "";

    if (!out || out_sz == 0)
        return;

    clock_ok = clock_gettime(CLOCK_MONOTONIC, &now) == 0;
    unchanged = uci_stamps_unchanged(
        uci_paths, sizeof(uci_paths) / sizeof(uci_paths[0]), cached_stamps,
        &any_present);
    if (cache_valid && any_present && unchanged && clock_ok) {
        time_t elapsed = now.tv_sec - cached_at.tv_sec;
        if (now.tv_nsec < cached_at.tv_nsec)
            elapsed--;
        if (elapsed >= 0 && elapsed < 5) {
            snprintf(out, out_sz, "%s", cached_guid);
            return;
        }
    }

    f = popen("uci -q get ultimaker.option.host_guid 2>/dev/null || "
              "uci -q get deneb.system.guid 2>/dev/null", "r");
    if (f) {
        (void)fgets(line, sizeof(line), f);
        pclose(f);
    }
    deneb_printer_identity_normalize_guid(line, cached_guid, sizeof(cached_guid));
    if (clock_gettime(CLOCK_MONOTONIC, &cached_at) == 0)
        cache_valid = 1;
    snprintf(out, out_sz, "%s", cached_guid);
}

void deneb_printer_identity_display_id(char *out, size_t out_sz)
{
    FILE *f;
    char line[128] = "";

    if (!out || out_sz == 0)
        return;

    f = popen("uci -q get ultimaker.option.host_guid 2>/dev/null || "
              "cat /sys/class/net/eth0/address 2>/dev/null || "
              "cat /sys/class/net/apcli0/address 2>/dev/null", "r");
    if (f) {
        (void)fgets(line, sizeof(line), f);
        pclose(f);
    }

    deneb_printer_identity_copy_line_or_default(
        line, DENEB_PRINTER_UNAVAILABLE_ID, out, out_sz);
}
