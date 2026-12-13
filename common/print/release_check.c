/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "release_check.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef DENEB_RELEASE_CLIENT
#define DENEB_RELEASE_CLIENT "/usr/bin/curl"
#endif
#ifndef DENEB_RELEASE_TIMEOUT_MS
#define DENEB_RELEASE_TIMEOUT_MS 7000
#endif

/* Match the OS version grammar in tools/check-image-update.sh. */
static bool version_parts(const char *s, unsigned parts[3])
{
    for (int i = 0; i < 3; ++i) {
        size_t n = strspn(s, "0123456789");
        if (!n || n > 6 || (n > 1 && *s == '0'))
            return false;
        parts[i] = 0;
        while (n--)
            parts[i] = parts[i] * 10 + (unsigned)(*s++ - '0');
        if (i < 2 && *s++ != '.')
            return false;
    }
    return !*s;
}

/* Use no shell, configuration file, inherited environment, request fields
 * or printer identifiers. No redirects. The HTTP status follows the body.
 * The reply fits in the pipe. A wedged resolver cannot hold the worker. */
static int fetch(char *reply, size_t capacity)
{
    int channel[2];
    if (pipe2(channel, O_CLOEXEC | O_NONBLOCK))
        return -1;
    pid_t pid = fork();
    if (!pid) {
        char *const args[] = {
            DENEB_RELEASE_CLIENT, "-q", "--proto", "=https", "--silent", "--fail",
            "--cacert", "/etc/ssl/certs/ca-certificates.crt",
            "--connect-timeout", "3", "--max-time", "5", "--max-filesize", "32",
            "--write-out", "\n%{http_code}", "https://deneb3d.dev/firmware/stable.txt", NULL
        };
        char *const environment[] = {NULL};
        if (dup2(channel[1], STDOUT_FILENO) < 0 ||
            fcntl(STDOUT_FILENO, F_SETFD, 0) || syscall(SYS_close_range, 3U, ~0U, 0))
            _exit(1);
        close(STDIN_FILENO);
        close(STDERR_FILENO);
        execve(args[0], args, environment);
        _exit(1);
    }
    close(channel[1]);
    int length = -1;
    if (pid > 0) {
        struct pollfd pfd = {.fd = syscall(SYS_pidfd_open, pid, 0), .events = POLLIN};
        bool finished = pfd.fd >= 0 && poll(&pfd, 1, DENEB_RELEASE_TIMEOUT_MS) == 1 &&
                        (pfd.revents & POLLIN);
        if (!finished)
            kill(pid, SIGKILL);
        if (pfd.fd >= 0)
            close(pfd.fd);
        int status;
        pid_t reaped;
        do {
            reaped = waitpid(pid, &status, 0);
        } while (reaped < 0 && errno == EINTR);
        if (finished && reaped == pid && WIFEXITED(status) && !WEXITSTATUS(status))
            length = (int)read(channel[0], reply, capacity);
    }
    close(channel[0]);
    return length;
}

deneb_release_result_t deneb_check_release(const char *installed,
                                           char stable[DENEB_RELEASE_SIZE])
{
    char reply[40];
    unsigned here[3], latest[3];
    stable[0] = 0;
    int n = fetch(reply, sizeof(reply));
    if (n <= 4 || n >= (int)sizeof(reply) || memchr(reply, 0, n) ||
        memcmp(reply + n - 4, "\n200", 4))
        return DENEB_RELEASE_FAILED;
    n -= 4;
    if (reply[n - 1] == '\n')
        --n;
    reply[n] = 0;
    if (!strcmp(reply, "none"))
        return DENEB_RELEASE_NONE;
    if (n >= DENEB_RELEASE_SIZE || !version_parts(reply, latest))
        return DENEB_RELEASE_FAILED;
    memcpy(stable, reply, n + 1);
    if (!installed || !version_parts(installed, here))
        return DENEB_RELEASE_DEVELOPMENT;
    for (int i = 0; i < 3; ++i) {
        if (latest[i] > here[i])
            return DENEB_RELEASE_NEWER;
        if (latest[i] < here[i])
            break;
    }
    return DENEB_RELEASE_CURRENT;
}
