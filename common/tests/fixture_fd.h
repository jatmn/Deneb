/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FIXTURE_FD_H
#define DENEB_TEST_FIXTURE_FD_H

#include "fixture_host.h"
#include <dirent.h>

/* Blocking controller streams can split a frame. Retry only interrupted
 * calls. EOF or a write that makes no progress is a failed exchange. */
static inline void read_exact(int fd, void *data, size_t len)
{
    unsigned char *bytes = data;
    for (size_t pos = 0; pos < len;) {
        ssize_t n = read(fd, bytes + pos, len - pos);
        if (n < 0 && errno == EINTR)
            continue;
        CHECK_THEN(n > 0, pos += (size_t)n);
    }
}

static inline void write_exact(int fd, const void *data, size_t len)
{
    const unsigned char *bytes = data;
    for (size_t pos = 0; pos < len;) {
        ssize_t n = write(fd, bytes + pos, len - pos);
        if (n < 0 && errno == EINTR)
            continue;
        CHECK_THEN(n > 0, pos += (size_t)n);
    }
}

/* The scan itself holds a descriptor. Only the absolute resource report
 * subtracts it. Leak checks compare samples taken in the same way. */
static inline unsigned count_fd_entries(bool include_dot_entries)
{
    FIXTURE_RESULT(DIR *dir, opendir("/proc/self/fd"), dir);
    unsigned count = 0;
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(dir))) {
        ADVANCE_WHEN(include_dot_entries || entry->d_name[0] != '.', count, 1);
    }
    assert(!errno);
    return FIXTURE_REPLY(!closedir(dir), count);
}

FIXTURE_ACTION(inline void put_at(int dir, const char *name, const char *text),
    (dir == AT_FDCWD || dir >= 0) && name && text,
    fixture_write_fd(openat(dir, name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600), text, strlen(text)))

/* Compare descriptor counts before and after releasing a volume or job. */
FIXTURE_PROBE(inline unsigned open_fds(void), count_fd_entries(true))

#endif
