/* SPDX-License-Identifier: MPL-2.0 */
#include "settings_store.h"
#include "print_profile.h"

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
#ifdef DENEB_IMAGE_BOOT
#include "background_action.h"
#ifndef DENEB_SETUP_LOCK
#define DENEB_SETUP_LOCK "/tmp/deneb-maintenance.lock"
#endif
#ifndef DENEB_SETTINGS_TMPDIR
#define DENEB_SETTINGS_TMPDIR "/tmp"
#endif
#endif

static int64_t now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts))
        return -1;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Only the UI thread saves settings. Reap a child stuck in kernel I/O on
 * the next save, and never pile more writers behind it. */
static pid_t outstanding;

static int run_uci(char *delta, char *operation, char *argument, int64_t deadline)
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
    char *const args[] = {DENEB_SETTINGS_UCI, "-q", "-t", delta, operation, argument, NULL};
    char *const legacy[] = {DENEB_SETTINGS_UCI, "-q", operation, argument, NULL};
    char *const env[] = {"PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL};
    pid_t child = fork();
    if (!child) {
        if (setsid() >= 0)
            execve(DENEB_SETTINGS_UCI, delta ? args : legacy, env);
        _exit(127);
    }
    if (child < 0)
        return -1;

    do {
        int status;
        pid_t result = waitpid(child, &status, WNOHANG);
        if (result == child)
            return WIFEXITED(status) && !WEXITSTATUS(status) ? 0 : -1;
        if (result < 0 && errno != EINTR)
            return -1;
        usleep(5000);
        now = now_ms();
    } while (now >= 0 && now < deadline);

    /* Only a commit may have published a setting before its reply was lost. */
    int timed_out = !strcmp(operation, "commit") ? DENEB_SAVE_UNCONFIRMED : -1;
    kill(-child, SIGKILL);
    kill(child, SIGKILL);
    for (int i = 0; i < 20; ++i) {
        pid_t result = waitpid(child, NULL, WNOHANG);
        if (result == child || (result < 0 && errno == ECHILD))
            return timed_out;
        usleep(5000);
    }
    outstanding = child;
    return timed_out;
}

#ifdef DENEB_IMAGE_BOOT
/* UCI -t redirects writes but still reads the default delta directory.
 * Don't adopt a pending change from another writer. */
static int shared_delta_clear(void)
{
    struct stat st;
    if (lstat(DENEB_SETTINGS_TMPDIR "/.uci/deneb", &st))
        return errno == ENOENT;
    return S_ISREG(st.st_mode) && !st.st_size;
}

int deneb_settings_save_group(char *const assignments[])
{
    int lock = deneb_background_action_share(DENEB_SETUP_LOCK);
    if (lock < 0)
        return -1;
    int result = -1;
    int64_t start = now_ms();
    char delta[] = DENEB_SETTINGS_TMPDIR "/deneb-settings-XXXXXX";
    if (start < 0 || !assignments || !assignments[0] ||
        !shared_delta_clear() || !mkdtemp(delta))
        goto done;

    int64_t deadline = start + DENEB_SETTINGS_TIMEOUT_MS;
    for (size_t i = 0; assignments[i]; ++i)
        if (run_uci(delta, "set", assignments[i], deadline))
            goto cleanup;
    if (shared_delta_clear())
        result = run_uci(delta, "commit", "deneb", deadline);

cleanup:
    /* Even a partial set, failed commit or interrupted cleanup cannot feed
     * another save. Each transaction gets a fresh, private delta directory. */
    {
        char path[sizeof(delta) + sizeof("/deneb")];
        snprintf(path, sizeof(path), "%s/deneb", delta);
        unlink(path);
        rmdir(delta);
    }
done:
    close(lock);
    return result;
}
#endif

int deneb_settings_save(char *option, char *assignment)
{
#ifdef DENEB_IMAGE_BOOT
    (void)option;
    char *const changes[] = {assignment, NULL};
    return deneb_settings_save_group(changes);
#else
    int64_t start = now_ms();
    if (start < 0 || run_uci(NULL, "set", assignment, start + DENEB_SETTINGS_TIMEOUT_MS))
        return -1;
    int result = run_uci(NULL, "commit", DENEB_PROFILE_CONFIG, start + DENEB_SETTINGS_TIMEOUT_MS);
    if (result)
        run_uci(NULL, "revert", option, now_ms() + DENEB_SETTINGS_TIMEOUT_MS);
    return result;
#endif
}
