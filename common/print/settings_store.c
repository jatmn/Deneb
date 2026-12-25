/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "settings_store.h"
#include "print_state_rules.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef DENEB_SETTINGS_UCI
#define DENEB_SETTINGS_UCI "/sbin/uci"
#endif
#ifndef DENEB_SETTINGS_TIMEOUT_MS
#define DENEB_SETTINGS_TIMEOUT_MS 1500
#endif
/* The installed image, from its touchscreen or from its Web service */
#if defined(DENEB_IMAGE_BOOT) || (defined(DENEB_IMAGE_STORAGE) && defined(DENEB_IMAGE_ADMIN))
#define SETTINGS_IMAGE
#endif
#ifdef SETTINGS_IMAGE
#include "background_action.h"
#define DENEB_SETTINGS_PACKAGE "deneb"
#ifndef DENEB_SETUP_LOCK
#define DENEB_SETUP_LOCK "/tmp/deneb-maintenance.lock"
#endif
#else
#define DENEB_SETTINGS_PACKAGE DENEB_PROFILE_CONFIG
#endif
#ifndef DENEB_SETTINGS_TMPDIR
#define DENEB_SETTINGS_TMPDIR "/tmp"
#endif

static int64_t now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts))
        return -1;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Only one thread of each client saves settings. Reap a child stuck in kernel I/O on
 * the next save, and never pile more writers behind it. */
static pid_t outstanding;

struct commit_locks {
    int writer, maintenance, shared_delta;
};

/* A read has no delta directory, but an `output` to answer to. */
static int run_uci(char *delta, char *operation, char *argument, int64_t deadline,
                   const struct commit_locks *locks, int output)
{
    if (outstanding) {
        pid_t reaped = waitpid(outstanding, NULL, WNOHANG);
        if (!reaped || (reaped < 0 && errno != ECHILD))
            return -1;
        outstanding = 0;
    }
    int64_t now = now_ms();
    if (now < 0 || now >= deadline)
        return -1;
#ifdef SETTINGS_IMAGE
    char *mode = "-t";
#else
    /* OpenWrt 18.06 has no -t. -P writes private deltas but disables
     * commit, so import those deltas with -p on the commit invocation. */
    char *mode = !strcmp(operation, "set") ? "-P" : "-p";
#endif
    char *const save[] = {DENEB_SETTINGS_UCI, "-q", mode, delta, operation, argument, NULL};
    char *const query[] = {DENEB_SETTINGS_UCI, "-q", operation, argument, NULL};
    char *const env[] = {"PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL};
    pid_t child = fork();
    if (!child) {
        /* Only a commit can publish. Its locks must survive a timeout or
         * UI restart until this process exits, even during kernel I/O. */
        if (locks && (fcntl(locks->writer, F_SETFD, 0) ||
                      fcntl(locks->maintenance, F_SETFD, 0) ||
                      fcntl(locks->shared_delta, F_SETFD, 0)))
            _exit(127);
        if (output >= 0 && (dup2(output, STDOUT_FILENO) < 0 || fcntl(STDOUT_FILENO, F_SETFD, 0)))
            _exit(127);
        if (setsid() >= 0)
            execvpe(DENEB_SETTINGS_UCI, delta ? save : query, env);
        _exit(127);
    }
    if (child < 0)
        return -1;

    int uncertain = !strcmp(operation, "commit") ? DENEB_SAVE_UNCONFIRMED : -1;
    do {
        int status;
        pid_t result = waitpid(child, &status, WNOHANG);
        if (result == child)
            return WIFEXITED(status) && !WEXITSTATUS(status) ? 0 : -1;
        if (result < 0 && errno != EINTR) {
            /* Another reaper may have consumed the exit status. The PID
             * is no longer ours to signal, even if publication succeeded. */
            if (errno == ECHILD)
                return uncertain;
            break;
        }
        usleep(5000);
        now = now_ms();
    } while (now >= 0 && now < deadline);

    /* Only a commit may have published a setting before its reply was lost. */
    kill(-child, SIGKILL);
    kill(child, SIGKILL);
    for (int i = 0; i < 20; ++i) {
        pid_t result = waitpid(child, NULL, WNOHANG);
        if (result == child || (result < 0 && errno == ECHILD))
            return uncertain;
        usleep(5000);
    }
    outstanding = child;
    return uncertain;
}

/* The reader starts after UCI has finished. An answer that does not fit in the
 * pipe keeps UCI waiting until the time limit, so it is never read in part. */
static int read_materials(int64_t deadline, deneb_print_profile_materials_t *out)
{
    int channel[2];
    if (pipe2(channel, O_CLOEXEC))
        return deneb_print_profile_parse_materials(NULL, out);
    int rc = run_uci(NULL, "show", DENEB_PROFILE_SHOW, deadline, NULL, channel[1]);
    close(channel[1]);
    FILE *shown = fdopen(channel[0], "r");
    if (deneb_print_profile_parse_materials(rc ? NULL : shown, out))
        rc = -1;
    if (shown)
        fclose(shown);
    else
        close(channel[0]);
    return rc;
}

int deneb_settings_read_materials(deneb_print_profile_materials_t *out)
{
    return read_materials(now_ms() + DENEB_SETTINGS_TIMEOUT_MS, out);
}

#ifdef SETTINGS_IMAGE
/* UCI -t redirects writes but still reads the default delta. Hold libuci's
 * shared read lock until the commit exits. The private delta is the only
 * one that the commit needs to lock exclusively. */
static int guard_shared_delta(void)
{
    const char *path = DENEB_SETTINGS_TMPDIR "/.uci";
    if (mkdir(path, 0700) && errno != EEXIST)
        return -1;
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0)
        return -1;
    struct stat st;
    int fd = -1;
    if (!fstat(dir, &st) && st.st_uid == geteuid() && !(st.st_mode & 022))
        fd = openat(dir, "deneb", O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CREAT | O_CLOEXEC, 0600);
    close(dir);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_SH | LOCK_NB) || fstat(fd, &st) || !S_ISREG(st.st_mode) ||
        st.st_size || st.st_nlink != 1 || st.st_uid != geteuid() || (st.st_mode & 022)) {
        close(fd);
        return -1;
    }
    return fd;
}
#endif

int deneb_settings_save_planned(deneb_settings_plan_t plan, void *context,
                                char *const assignments[])
{
    const struct commit_locks *locks = NULL;
#ifdef SETTINGS_IMAGE
    /* An imported material already owns a shared maintenance lease. Use
     * a separate exclusive lock to serialize settings across the clients. */
    int lock = deneb_background_action_share(DENEB_SETUP_LOCK);
    if (lock < 0)
        return -1;
    int writer = deneb_background_action_exclusive(DENEB_SETTINGS_TMPDIR "/deneb-settings.lock");
    int shared = writer >= 0 ? guard_shared_delta() : -1;
    if (shared < 0) {
        if (writer >= 0)
            close(writer);
        close(lock);
        return -1;
    }
    const struct commit_locks held = {writer, lock, shared};
    locks = &held;
#endif
    char delta[] = DENEB_SETTINGS_TMPDIR "/deneb-settings-XXXXXX";
    int result = -1;
    int64_t start = now_ms(), deadline = start + DENEB_SETTINGS_TIMEOUT_MS;
    if (start < 0)
        goto done;
    if (plan) {
        deneb_print_profile_materials_t now;
        result = read_materials(deadline, &now) ? -1 : plan(&now, context);
        if (result <= 0)
            goto done;
        result = -1;
    }
    if (!assignments || !assignments[0] || !mkdtemp(delta))
        goto done;

    for (size_t i = 0; assignments[i]; ++i)
        if (run_uci(delta, "set", assignments[i], deadline, NULL, -1))
            goto cleanup;
    result = run_uci(delta, "commit", DENEB_SETTINGS_PACKAGE, deadline, locks, -1);

cleanup:
    /* Even a partial set, failed commit or interrupted cleanup cannot feed
     * another save. Each transaction gets a fresh, private delta directory. */
    {
        char path[sizeof(delta) + sizeof("/" DENEB_SETTINGS_PACKAGE)];
        snprintf(path, sizeof(path), "%s/" DENEB_SETTINGS_PACKAGE, delta);
        unlink(path);
        rmdir(delta);
    }
done:
#ifdef SETTINGS_IMAGE
    close(shared);
    close(writer);
    close(lock);
#endif
    return result;
}

int deneb_settings_save_group(char *const assignments[])
{
    return deneb_settings_save_planned(NULL, NULL, assignments);
}

int deneb_settings_save(char *option, char *assignment)
{
    if (!option || !assignment || strncmp(assignment, option, strlen(option)) ||
        assignment[strlen(option)] != '=')
        return -1;
    char *const changes[] = {assignment, NULL};
    return deneb_settings_save_group(changes);
}

static int plan_confirmation(const deneb_print_profile_materials_t *now, void *guid)
{
    return now->older[0] && (!guid || deneb_print_profile_same_material(now->selected, guid));
}

static int clear_material_record(char *guid)
{
    char empty[] = DENEB_PROFILE_NOZZLE_MATERIAL_KEY "=";
    char *const changes[] = {empty, NULL};
    return deneb_settings_save_planned(plan_confirmation, guid, changes);
}

int deneb_settings_confirm_load(void)
{
    return clear_material_record(NULL);
}

typedef char material_record_t[sizeof(DENEB_PROFILE_NOZZLE_MATERIAL_KEY "=") + 36];

static int plan_record(const deneb_print_profile_materials_t *now, void *record)
{
    if (now->older[0])
        return 0;
    snprintf(record, sizeof(material_record_t), DENEB_PROFILE_NOZZLE_MATERIAL_KEY "=%.36s",
             deneb_print_is_cluster_guid(now->selected) ? now->selected :
             DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    return 1;
}

int deneb_settings_unconfirm_material(void)
{
    material_record_t record = "";
    char *const changes[] = {record, NULL};
    return deneb_settings_save_planned(plan_record, record, changes);
}

void deneb_settings_confirm_material(const char *guid)
{
    char loaded[64];
    if (!deneb_print_is_cluster_guid(guid))
        return;
    snprintf(loaded, sizeof(loaded), "%s", guid);
    /* Without this save the next print only asks again. */
    if (clear_material_record(loaded))
        fprintf(stderr, "settings: the loaded material was not saved\n");
}
