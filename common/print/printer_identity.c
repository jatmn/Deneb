/* SPDX-License-Identifier: MPL-2.0 */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE /* sethostname */
#include "printer_identity.h"

#include "print_state_rules.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#ifndef DENEB_CLUSTER_UCI_CONFIG_DIR
#define DENEB_CLUSTER_UCI_CONFIG_DIR "/etc/config"
#endif
#ifndef DENEB_CLUSTER_UCI_DELTA_DIR
#define DENEB_CLUSTER_UCI_DELTA_DIR "/tmp/.uci"
#endif
#ifndef DENEB_CLUSTER_UCI_OVERRIDE_DIR
#define DENEB_CLUSTER_UCI_OVERRIDE_DIR "/var/run/uci"
#endif

/* ultimaker, system, one more, network */
#define SAVED_PACKAGES 4

typedef enum {
    UCI_READ_FOUND = 0,
    UCI_READ_MISSING,
    UCI_READ_ERROR,
} uci_read_result_t;

typedef struct {
    dev_t dev;
    ino_t ino;
    off_t size;
    struct timespec ctim;
    int error;
    int present;
} uci_file_stamp_t;

static int uci_stamps_unchanged(const char *const *paths, size_t count,
                                uci_file_stamp_t *stamps, int *any_present,
                                int *stat_complete)
{
    int unchanged = 1;
    int present = 0;
    int complete = 1;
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
        } else if (errno != ENOENT && errno != ENOTDIR) {
            observed.error = errno;
            complete = 0;
        }
        if (stamps[i].present != observed.present ||
            stamps[i].dev != observed.dev ||
            stamps[i].ino != observed.ino ||
            stamps[i].size != observed.size ||
            stamps[i].error != observed.error ||
            stamps[i].ctim.tv_sec != observed.ctim.tv_sec ||
            stamps[i].ctim.tv_nsec != observed.ctim.tv_nsec) {
            unchanged = 0;
        }
        stamps[i] = observed;
    }
    if (any_present)
        *any_present = present;
    if (stat_complete)
        *stat_complete = complete;
    return unchanged;
}

static uci_read_result_t uci_read_option(const char *option,
                                         char *dst, size_t dst_sz)
{
    char cmd[128];
    char line[128];
    FILE *fp;
    int got_line;
    int extra_output = 0;
    int terminated;
    int read_error;
    int status;
    size_t len;

    if (!option || !dst || dst_sz == 0)
        return UCI_READ_ERROR;
    dst[0] = '\0';

    if (snprintf(cmd, sizeof(cmd), "LC_ALL=C exec uci get %s 2>&1",
                 option) >= (int)sizeof(cmd))
        return UCI_READ_ERROR;

    fp = popen(cmd, "r");
    if (!fp)
        return UCI_READ_ERROR;

    got_line = fgets(line, sizeof(line), fp) != NULL;
    terminated = got_line && strchr(line, '\n') != NULL;
    for (int ch; (ch = fgetc(fp)) != EOF;) {
        extra_output = 1;
        if (ch == '\n')
            terminated = 1;
    }
    read_error = ferror(fp) != 0;
    status = pclose(fp);
    if (read_error || !got_line || status == -1 || !WIFEXITED(status))
        return UCI_READ_ERROR;

    /* OpenWrt's CLI returns 1 for both missing entries and read/parse errors. */
    if (WEXITSTATUS(status) == 1 && !extra_output &&
        strcmp(line, "uci: Entry not found\n") == 0)
        return UCI_READ_MISSING;
    if (WEXITSTATUS(status) != 0 || !terminated)
        return UCI_READ_ERROR;

    len = strcspn(line, "\n");
    if (len >= dst_sz)
        len = dst_sz - 1;
    memcpy(dst, line, len);
    dst[len] = '\0';
    return UCI_READ_FOUND;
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

/* input, if it is not negative, becomes the standard input of uci. */
static bool uci_run(const char *operation, const char *argument, int input)
{
    char *argv[] = {"uci", "-q", (char *)operation, (char *)argument, NULL};
    posix_spawn_file_actions_t actions;
    pid_t pid, done;
    int status;

    if (posix_spawn_file_actions_init(&actions) != 0)
        return false;
    bool started = (input < 0 || posix_spawn_file_actions_adddup2(
                        &actions, input, STDIN_FILENO) == 0) &&
                   posix_spawnp(&pid, argv[0], &actions, NULL, argv, environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    if (!started)
        return false;
    do {
        done = waitpid(pid, &status, 0);
    } while (done < 0 && errno == EINTR);
    return done == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool stage_name(const char *option, const char *name)
{
    char argument[128];
    int n = snprintf(argument, sizeof(argument), "%s=%s", option, name);

    return n > 0 && (size_t)n < sizeof(argument) && uci_run("set", argument, -1);
}

/* Save all packages or none, and leave nothing staged: uci get would return
 * a staged setting as if it were saved. */
static bool save_packages(const char *const packages[], size_t count, bool staged)
{
    int before[SAVED_PACKAGES];
    char path[128];
    size_t done = 0;
    bool saved = staged;

    /* uci replaces a file, so an open one still has the previous settings. */
    for (size_t i = 0; i < count; i++) {
        snprintf(path, sizeof(path), DENEB_CLUSTER_UCI_CONFIG_DIR "/%s", packages[i]);
        before[i] = open(path, O_RDONLY | O_CLOEXEC);
        saved = saved && before[i] >= 0;
    }
    /* One package at a time, so that the ones already saved can go back. */
    while (saved && done < count) {
        saved = uci_run("commit", packages[done], -1);
        if (saved)
            done++;
    }
    for (size_t i = 0; i < count; i++) {
        if (!saved) {
            (void)uci_run("revert", packages[i], -1);
            if (i < done)
                (void)uci_run("import", packages[i], before[i]);
        }
        if (before[i] >= 0)
            close(before[i]);
    }
    return saved;
}

int deneb_printer_identity_save(const char *name, const char *dhcp_option,
                                const char *other_package)
{
    const char *packages[SAVED_PACKAGES];
    char previous[65] = "";
    size_t count = 0;
    bool named = name[0] != '\0', renamed, staged;

    if (named)
        packages[count++] = "ultimaker";
    packages[count++] = "system";
    if (other_package)
        packages[count++] = other_package;
    packages[count++] = "network";

    /* The running name first: if it cannot change, nothing is saved. */
    renamed = named && gethostname(previous, sizeof(previous) - 1) == 0 &&
              sethostname(name, strlen(name)) == 0;
    staged = !named || (renamed &&
                        stage_name("ultimaker.option.printer_name", name) &&
                        stage_name("system.@system[0].hostname", name) &&
                        stage_name(dhcp_option, name));
    if (save_packages(packages, count, staged))
        return 0;
    if (renamed)
        (void)sethostname(previous, strlen(previous));
    return -1;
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
        DENEB_CLUSTER_UCI_CONFIG_DIR "/ultimaker",
        DENEB_CLUSTER_UCI_CONFIG_DIR "/deneb",
        DENEB_CLUSTER_UCI_DELTA_DIR "/ultimaker",
        DENEB_CLUSTER_UCI_DELTA_DIR "/deneb",
        DENEB_CLUSTER_UCI_OVERRIDE_DIR "/ultimaker",
        DENEB_CLUSTER_UCI_OVERRIDE_DIR "/deneb",
    };
    static uci_file_stamp_t cached_stamps[6];
    static struct timespec cached_at;
    static char cached_guid[48];
    static int cache_valid = 0;
    static int has_valid_guid = 0;
    struct timespec now;
    int clock_ok;
    int unchanged;
    int any_present = 0;
    int stat_complete = 0;
    uci_read_result_t res;
    char line[96] = "";

    if (!out || out_sz == 0)
        return;

    clock_ok = clock_gettime(CLOCK_MONOTONIC, &now) == 0;
    unchanged = uci_stamps_unchanged(
        uci_paths, sizeof(uci_paths) / sizeof(uci_paths[0]), cached_stamps,
        &any_present, &stat_complete);
    if (cache_valid && stat_complete && any_present && unchanged && clock_ok) {
        time_t elapsed = now.tv_sec - cached_at.tv_sec;
        if (now.tv_nsec < cached_at.tv_nsec)
            elapsed--;
        if (elapsed >= 0 && elapsed < 5) {
            snprintf(out, out_sz, "%s", cached_guid);
            return;
        }
    }

    res = uci_read_option("ultimaker.option.host_guid", line, sizeof(line));
    if (res == UCI_READ_MISSING)
        res = uci_read_option("deneb.system.guid", line, sizeof(line));

    if (res == UCI_READ_ERROR) {
        cache_valid = 0;
        snprintf(out, out_sz, "%s",
                 has_valid_guid ? cached_guid : DENEB_PRINTER_DEFAULT_GUID);
        return;
    }

    deneb_printer_identity_normalize_guid(line, cached_guid, sizeof(cached_guid));
    has_valid_guid = 1;
    cache_valid = stat_complete && any_present &&
                  clock_gettime(CLOCK_MONOTONIC, &cached_at) == 0;
    snprintf(out, out_sz, "%s", cached_guid);
}

void deneb_printer_identity_display_id(char *out, size_t out_sz)
{
    FILE *f;
    char line[128] = "";

    if (!out || out_sz == 0)
        return;

    /* Match the published host UUID, including a Deneb-only configuration.
     * Keep the address as a readable fallback without inventing a UUID. */
    deneb_printer_identity_guid(line, sizeof(line));
    if (strcmp(line, DENEB_PRINTER_DEFAULT_GUID)) {
        snprintf(out, out_sz, "%s", line);
        return;
    }
    line[0] = '\0';
    f = popen("cat /sys/class/net/eth0/address 2>/dev/null || "
              "cat /sys/class/net/apcli0/address 2>/dev/null", "r");
    if (f) {
        (void)fgets(line, sizeof(line), f);
        pclose(f);
    }

    deneb_printer_identity_copy_line_or_default(
        line, DENEB_PRINTER_UNAVAILABLE_ID, out, out_sz);
}
