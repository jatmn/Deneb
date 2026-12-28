/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FIXTURE_HOST_H
#define DENEB_TEST_FIXTURE_HOST_H

/* POSIX host fixtures use assert for setup as well as observations. */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* The mutable template belongs to the calling block, including cleanup. */
#define fixture_workdir(prefix) enter_workdir(mkdtemp((char[]){prefix "-XXXXXX"}))

static inline char *enter_workdir(char *dir)
{
    assert(dir && !chdir(dir));
    return dir;
}

static inline pid_t fixture_fork(void)
{
    pid_t pid = fork();
    assert(pid >= 0);
    return pid;
}

static inline void expect_child_exit(pid_t pid, int code)
{
    int status;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == code);
}

/* Keep the flags, permissions and choice of open function at the call site. */
static inline int checked_fd(int fd)
{
    assert(fd >= 0);
    return fd;
}

static inline FILE *fixture_stream(const char *path, const char *mode)
{
    FILE *file = fopen(path, mode);
    assert(file);
    return file;
}

#endif
