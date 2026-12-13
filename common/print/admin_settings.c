/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "admin_settings.h"
#include "background_action.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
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

static bool acquire(struct locks *locks)
{
    locks->maintenance = deneb_background_action_share(
        DENEB_ADMIN_ROOT "/tmp/deneb-maintenance.lock");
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
        else
            execle(path, path, action, (char *)NULL, env);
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
    if (!acquire(&locks)) return -1;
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
    if (!acquire(&locks)) return false;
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
    if (!deneb_ssh_password_valid(password) || !acquire(&locks)) return false;
    bool ok = !run(BUSYBOX, "passwd", "root", password);
    release(&locks);
    return ok;
}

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
    if (!acquire(&locks)) return false;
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
