/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "admin_settings.h"
#include "background_action.h"
#include "record_file.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef DENEB_ADMIN_ROOT
#define DENEB_ADMIN_ROOT ""
#endif
#define DROPBEAR DENEB_ADMIN_ROOT "/etc/init.d/dropbear"
#define UCI DENEB_ADMIN_ROOT "/sbin/uci"
#define BUSYBOX DENEB_ADMIN_ROOT "/bin/busybox"
#define PAGES DENEB_ADMIN_ROOT "/www/deneb"
#define VISIBLE "../usr/share/deneb/www"
#define HIDDEN "../usr/share/deneb/empty"

struct locks { int maintenance, admin; };

static bool acquire(struct locks *locks, bool exclude_jobs)
{
    const char *path = DENEB_ADMIN_ROOT "/tmp/deneb-maintenance.lock";
    locks->maintenance = exclude_jobs ? deneb_background_action_exclusive(path)
                                     : deneb_background_action_share(path);
    if (locks->maintenance < 0) return false;
    locks->admin = deneb_background_action_exclusive(
        DENEB_ADMIN_ROOT "/tmp/deneb-admin.lock");
    if (locks->admin >= 0) return true;
    close(locks->maintenance);
    return false;
}

static void release(struct locks *locks)
{
    close(locks->admin);
    close(locks->maintenance);
}

/* Fixed programs and arguments only. Fill the pipe before starting the child:
 * no terminal prompts, shell interpolation, temporary files or password argv. */
static int run(const char *path, const char *action, const char *arg, const char *password)
{
    int in[2];
    if (pipe2(in, O_CLOEXEC)) return -1;
    if (password) {
        size_t n = strlen(password);
        for (int i = 0; i < 2; ++i) {
            if (write(in[1], password, n) != (ssize_t)n || write(in[1], "\n", 1) != 1) {
                close(in[0]);
                close(in[1]);
                return -1;
            }
        }
    }
    close(in[1]);
    pid_t child = fork();
    if (child == 0) {
        char *const env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL };
        int sink = open("/dev/null", O_WRONLY);
        if (setsid() < 0 || dup2(in[0], STDIN_FILENO) < 0 ||
            dup2(sink, STDOUT_FILENO) < 0 || dup2(sink, STDERR_FILENO) < 0)
            _exit(126);
        if (arg)
            execle(path, path, action, arg, (char *)NULL, env);
        else if (action)
            execle(path, path, action, (char *)NULL, env);
        else
            execle(path, path, (char *)NULL, env);
        _exit(127);
    }
    close(in[0]);
    if (child < 0) return -1;
    for (int i = 0; i < 200; ++i) {
        int status;
        pid_t rc = waitpid(child, &status, WNOHANG);
        if (rc == child) return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (rc < 0 && errno != EINTR) return -1;
        usleep(10000);
    }
    kill(-child, SIGKILL);
    kill(child, SIGKILL);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
    return -1;
}

static int running(void)
{
    int result = run(DROPBEAR, "running", NULL, NULL);
    return result == 0 ? 1 : result == 1 ? 0 : -1;
}

int deneb_ssh_running(void)
{
    struct locks locks;
    if (!acquire(&locks, false)) return -1;
    int active = running();
    release(&locks);
    return active;
}

static bool configure(bool enabled)
{
    const char *value = enabled ? "dropbear.main.enable=1" : "dropbear.main.enable=0";
    return !run(UCI, "set", value, NULL) && !run(UCI, "commit", "dropbear", NULL);
}

static bool disable(void)
{
    /* Attempt every stop even if saving the preference fails. */
    bool saved = configure(false);
    int boot = run(DROPBEAR, "disable", NULL, NULL);
    int stopped = run(DROPBEAR, "stop", NULL, NULL);
    return saved && !boot && !stopped && running() == 0 &&
           run(DROPBEAR, "enabled", NULL, NULL) == 1;
}

bool deneb_ssh_set(bool enabled)
{
    struct locks locks;
    if (!acquire(&locks, false)) return false;
    bool ok;
    if (enabled) {
        ok = configure(true) && !run(DROPBEAR, "start", NULL, NULL) &&
             running() == 1 && !run(DROPBEAR, "enable", NULL, NULL) &&
             !run(DROPBEAR, "enabled", NULL, NULL);
        if (!ok) disable();
    } else {
        ok = disable();
    }
    release(&locks);
    return ok;
}

bool deneb_ssh_password_valid(const char *password)
{
    size_t n = strlen(password);
    if (n < 8 || n > 63) return false;
    bool visible = false;
    for (size_t i = 0; i < n; ++i) {
        if (password[i] < ' ' || password[i] > '~') return false;
        visible |= password[i] != ' ';
    }
    return visible;
}

bool deneb_ssh_password_set(const char *password)
{
    struct locks locks;
    if (!deneb_ssh_password_valid(password) || !acquire(&locks, false)) return false;
    bool ok = !run(BUSYBOX, "passwd", "root", password);
    release(&locks);
    return ok;
}

bool deneb_clock_is_set(void)
{
    return time(NULL) >= DENEB_CLOCK_FLOOR;
}

#ifdef DENEB_RAM_PREVIEW
/* In RAM the switch owns the whole read-only HTTPS listener. It never
 * enables a boot service or edits any interface configuration. */
#define PREVIEW_WEB DENEB_ADMIN_ROOT "/etc/init.d/deneb-web"
int deneb_web_pages_enabled(void)
{
    int rc = run(PREVIEW_WEB, "running", NULL, NULL);
    return rc == 0 ? 1 : rc == 1 ? 0 : -1;
}

bool deneb_web_pages_set(bool enabled)
{
    struct locks locks;
    if (!acquire(&locks, false)) return false;
    int rc = run(PREVIEW_WEB, enabled ? "start" : "stop", NULL, NULL);
    release(&locks);
    return rc == 0 && deneb_web_pages_enabled() == (int)enabled;
}
#else
/* Swap only the static document root. API and Cura keep their proxy routes
 * and the API serves its locales from the immutable directory directly. */
static int pages_target(const char *path)
{
    char target[64];
    ssize_t n = readlink(path, target, sizeof(target) - 1);
    if (n < 0) return -1;
    target[n] = '\0';
    if (!strcmp(target, VISIBLE)) return 1;
    if (!strcmp(target, HIDDEN)) return 0;
    return -1;
}

int deneb_web_pages_enabled(void)
{
    return pages_target(PAGES);
}

bool deneb_web_pages_set(bool enabled)
{
    struct locks locks;
    if (!acquire(&locks, false)) return false;
    bool ok = false;
    /* A crash can leave a prepared link behind. Under the admin lock,
     * recover only one of our two known targets. Preserve foreign files. */
    if (pages_target(PAGES ".next") >= 0 && unlink(PAGES ".next")) {
        release(&locks);
        return false;
    }
    if (deneb_web_pages_enabled() >= 0 &&
        !symlink(enabled ? VISIBLE : HIDDEN, PAGES ".next")) {
        ok = !rename(PAGES ".next", PAGES);
        if (!ok) unlink(PAGES ".next");
    }
    release(&locks);
    return ok;
}

#endif

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
#define TOUCH_SOUND "touch-sound"
#define STARTUP_SOUND "startup-sound"
#define REJECT_JOB_WARNINGS "reject-job-warnings"

/* A damaged record can be replaced. Never follow or replace foreign links
 * or special files. The installed image provides the settings directory. */
static int preference_dir(const char *name)
{
    int dir = open(DENEB_ADMIN_ROOT "/etc/deneb", O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0) return -1;
    struct stat st;
    if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW)) {
        if (errno == ENOENT) return dir;
    } else if (S_ISREG(st.st_mode) && st.st_uid == geteuid() && st.st_nlink == 1) {
        return dir;
    }
    close(dir);
    return -1;
}

static int read_preference(const char *name)
{
    /* Atomic replacement lets either UI read without a lock or cache. */
    int dir = preference_dir(name);
    if (dir < 0) return -1;
    char value[4];
    int n = deneb_record_file_read(dir, name, value, sizeof(value));
    if (close(dir)) return -1;
    if (n == DENEB_RECORD_FILE_ABSENT) return 0;
    if (n != 2 || value[1] != '\n' || (value[0] != '0' && value[0] != '1')) return -1;
    return value[0] - '0';
}

/* The touchscreen hides the Web pages under the admin lock. A Web save
 * checks them under that lock too: a hide lands before the check or after
 * the write, never between them. */
static int write_preference(const char *name, bool enabled, bool web)
{
    struct locks locks;
    /* Busy: nothing is written. Pages already hidden still refuse. */
    if (!acquire(&locks, false))
        return web && deneb_web_pages_enabled() != 1 ? 1 : -1;
    int result = -1;
    if (web && deneb_web_pages_enabled() != 1) {
        result = 1;
    } else {
        int dir = preference_dir(name);
        if (dir >= 0) {
            result = deneb_record_file_write(dir, name, enabled ? "1\n" : "0\n", 2) ? -1 : 0;
            if (close(dir)) result = -1;
        }
    }
    release(&locks);
    return result;
}

int deneb_touch_sound_enabled(void)
{
    return read_preference(TOUCH_SOUND);
}

bool deneb_touch_sound_set(bool enabled)
{
    return !write_preference(TOUCH_SOUND, enabled, false);
}

int deneb_web_touch_sound_set(bool enabled)
{
    return write_preference(TOUCH_SOUND, enabled, true);
}

int deneb_startup_sound_enabled(void)
{
    return read_preference(STARTUP_SOUND);
}

bool deneb_startup_sound_set(bool enabled)
{
    return !write_preference(STARTUP_SOUND, enabled, false);
}

int deneb_reject_job_warnings(void)
{
    return read_preference(REJECT_JOB_WARNINGS);
}

bool deneb_set_reject_job_warnings(bool enabled)
{
    return !write_preference(REJECT_JOB_WARNINGS, enabled, false);
}

int deneb_web_set_reject_job_warnings(bool enabled)
{
    return write_preference(REJECT_JOB_WARNINGS, enabled, true);
}
#endif

bool deneb_wifi_valid(const char *ssid, const char *password)
{
    size_t n = strlen(ssid);
    if (!n || n > 32 || strspn(ssid, " ") == n) return false;
    for (size_t i = 0; i < n; ++i)
        if ((unsigned char)ssid[i] < 32 || ssid[i] == 127) return false;
    return deneb_ssh_password_valid(password);
}

#ifdef DENEB_WIFI_PROFILE
#include <uci.h>

/* Operate on one in-memory UCI package. An SSID or key is always an option
 * value, never an argument, a batch command or part of an option name. */
static bool set_option(struct uci_context *ctx, struct uci_section *section,
                       const char *option, const char *value)
{
    struct uci_ptr ptr = { .p = section->package, .s = section,
        .package = "wireless", .section = section->e.name,
        .option = option, .value = value };
    return uci_set(ctx, &ptr) == UCI_OK;
}

static bool station_option(struct uci_context *ctx, struct uci_section *station,
                           const char *option, const char *expected)
{
    const char *value = uci_lookup_option_string(ctx, station, option);
    return value && !strcmp(value, expected);
}

/* UCI may replace the file on commit. Check the new inode before reload. */
static bool private_station_file(void)
{
    int fd = open(DENEB_ADMIN_ROOT "/etc/config/wireless",
                  O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
              st.st_uid == geteuid() &&
              ((st.st_mode & 07777) == 0600 || !fchmod(fd, 0600)) &&
              !fstat(fd, &st) && (st.st_mode & 07777) == 0600;
    close(fd);
    return ok;
}

static bool save_station(struct uci_context *ctx, const char *ssid,
                         const char *password, bool sae)
{
    struct uci_package *package;
    if (uci_load(ctx, "wireless", &package) != UCI_OK) return false;
    struct uci_section *radio = uci_lookup_section(ctx, package, "radio0");
    struct uci_section *station = uci_lookup_section(ctx, package, "sta");
    if (!radio || !station || strcmp(radio->type, "wifi-device") ||
        strcmp(station->type, "wifi-iface") ||
        !station_option(ctx, station, "mode", "sta") ||
        !station_option(ctx, station, "device", "radio0") ||
        !station_option(ctx, station, "network", "wwan")) return false;

    /* Enabling the physical radio must not bring up a second interface. */
    struct uci_element *e;
    uci_foreach_element(&package->sections, e) {
        struct uci_section *s = uci_to_section(e);
        if (s != station && !strcmp(s->type, "wifi-iface")) return false;
    }
    /* Only the local forget action passes NULL. Compare under both locks,
     * then remove the station options and disable the radio in one commit.
     * libuci treats an empty option value as a deletion (also if absent). */
    if (!password)
        return station_option(ctx, station, "ssid", ssid) &&
               set_option(ctx, station, "ssid", "") &&
               set_option(ctx, station, "key", "") &&
               set_option(ctx, station, "encryption", "") &&
               set_option(ctx, station, "disabled", "1") &&
               set_option(ctx, radio, "disabled", "1") &&
               uci_commit(ctx, &package, false) == UCI_OK;
    return set_option(ctx, station, "ssid", ssid) &&
           set_option(ctx, station, "key", password) &&
           set_option(ctx, station, "encryption", sae ? "sae" : "psk2") &&
           set_option(ctx, station, "disabled", "0") &&
           set_option(ctx, radio, "disabled", "0") &&
           uci_commit(ctx, &package, false) == UCI_OK;
}
#endif

static int update_station(const char *ssid, const char *password, bool sae)
{
#ifdef DENEB_WIFI_PROFILE
    struct locks locks;
    /* Print admission and uploads take shared SD leases. The router's
     * cached idle check alone cannot protect this asynchronous worker. */
    if (!acquire(&locks, true)) return -1;
    struct uci_context *ctx = uci_alloc_context();
    bool saved = ctx && save_station(ctx, ssid, password, sae);
    if (ctx) uci_free_context(ctx);
    int result = -1;
    if (saved)
        result = private_station_file() ?
            (run(DENEB_ADMIN_ROOT "/sbin/wifi", "reload", NULL, NULL) != 0) : -2;
    release(&locks);
    return result;
#else
    (void)ssid;
    (void)password;
    (void)sae;
    return -1;
#endif
}

int deneb_wifi_enabled(void)
{
    int enabled = -1;
#ifdef DENEB_WIFI_PROFILE
    struct uci_context *ctx = uci_alloc_context();
    struct uci_package *package;
    if (ctx && uci_load(ctx, "wireless", &package) == UCI_OK) {
        struct uci_section *radio = uci_lookup_section(ctx, package, "radio0");
        struct uci_section *station = uci_lookup_section(ctx, package, "sta");
        const char *ssid = station ? uci_lookup_option_string(ctx, station, "ssid") : NULL;
        enabled = radio && ssid && *ssid &&
                  deneb_wifi_switch_on(uci_lookup_option_string(ctx, radio, "disabled"),
                                       uci_lookup_option_string(ctx, station, "disabled"));
    }
    if (ctx) uci_free_context(ctx);
#endif
    return enabled;
}

int deneb_wifi_client(const char *ssid, const char *password, bool sae)
{
    if (!ssid || !password || !deneb_wifi_valid(ssid, password)) return -1;
    return update_station(ssid, password, sae);
}

int deneb_wifi_forget(const char *expected_ssid)
{
    if (!expected_ssid || !*expected_ssid) return -1;
    return update_station(expected_ssid, NULL, false);
}

/* Factory reset only. The caller already holds the exclusive maintenance
 * lock for the whole reset, so this takes only the admin lock. */
bool deneb_reset_ssh_off(void)
{
    int admin = deneb_background_action_exclusive(DENEB_ADMIN_ROOT "/tmp/deneb-admin.lock");
    if (admin < 0) return false;
    bool ok = disable();
    close(admin);
    return ok;
}

/* Busybox reboot signals procd and syncs first. Flush here, without the
 * two-second bound of run(), so the slow part never hits that limit. */
bool deneb_reset_restart(void)
{
    sync();
    return !run(DENEB_ADMIN_ROOT "/sbin/reboot", NULL, NULL, NULL);
}
