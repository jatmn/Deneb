/* SPDX-License-Identifier: MPL-2.0 */
#include "settings_store.h"
#include "print_profile.h"

#include <errno.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef DENEB_SETTINGS_UCI
#define DENEB_SETTINGS_UCI "/sbin/uci"
#endif
#ifdef DENEB_IMAGE_BOOT
#include "background_action.h"
#ifndef DENEB_SETUP_LOCK
#define DENEB_SETUP_LOCK "/tmp/deneb-maintenance.lock"
#endif
#endif

/* Pass the assignment as one argument, without a shell or PATH lookup. */
static int run_uci(char *operation, char *argument)
{
    char *const args[] = {DENEB_SETTINGS_UCI, "-q", operation, argument, NULL};
    char *const env[] = {"PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL};
    pid_t child;
    if (posix_spawn(&child, DENEB_SETTINGS_UCI, NULL, NULL, args, env))
        return -1;
    int status;
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR)
            return -1;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

int deneb_settings_save(char *option, char *assignment)
{
#ifdef DENEB_IMAGE_BOOT
    int lock = deneb_background_action_share(DENEB_SETUP_LOCK);
    if (lock < 0)
        return -1;
#endif
    int result = run_uci("set", assignment);
    if (!result) {
        result = run_uci("commit", DENEB_PROFILE_CONFIG);
        if (result)
            run_uci("revert", option);
    }
#ifdef DENEB_IMAGE_BOOT
    close(lock);
#endif
    return result;
}
