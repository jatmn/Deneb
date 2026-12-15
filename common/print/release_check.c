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
#define DENEB_RELEASE_CLIENT "/usr/bin/deneb-dfsvc"
#endif
#ifndef DENEB_RELEASE_TIMEOUT_MS
#define DENEB_RELEASE_TIMEOUT_MS 7000
#endif
/* The longest valid output, "999999.999999.999999\n\n200", is 25 bytes. A
 * read that fills the buffer is refused as possibly truncated. */
#define REPLY_SIZE 40

/* A release version as image/version.sh names it: the OS version grammar
 * of install_file_version_valid() in install_file_verify.c, but never
 * 0.0.0. Test builds, 0.0.0-test+COMMIT, are not release versions. */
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
    return !*s && (parts[0] || parts[1] || parts[2]);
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
        char *const args[] = {DENEB_RELEASE_CLIENT, "--check-release", NULL};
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

deneb_release_result_t deneb_release_parse(const char *reply, size_t length,
                                           const char *installed,
                                           char stable[DENEB_RELEASE_SIZE])
{
    char text[REPLY_SIZE];
    unsigned here[3], latest[3];
    stable[0] = 0;
    if (!reply || length <= 4 || length >= sizeof(text) || memchr(reply, 0, length) ||
        memcmp(reply + length - 4, "\n200", 4))
        return DENEB_RELEASE_FAILED;
    size_t n = length - 4;
    memcpy(text, reply, n);
    if (text[n - 1] == '\n')
        --n;
    text[n] = 0;
    if (!strcmp(text, "none"))
        return DENEB_RELEASE_NONE;
    if (n >= DENEB_RELEASE_SIZE || !version_parts(text, latest))
        return DENEB_RELEASE_FAILED;
    memcpy(stable, text, n + 1);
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

deneb_release_result_t deneb_check_release(const char *installed,
                                           char stable[DENEB_RELEASE_SIZE])
{
    char reply[REPLY_SIZE];
    stable[0] = 0;
    int n = fetch(reply, sizeof(reply));
    if (n < 0)
        return DENEB_RELEASE_FAILED;
    return deneb_release_parse(reply, (size_t)n, installed, stable);
}
