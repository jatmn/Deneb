/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FIXTURE_FD_H
#define DENEB_TEST_FIXTURE_FD_H

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdbool.h>

/* The scan itself holds a descriptor. Only the absolute resource report
 * subtracts it. Leak checks compare samples taken in the same way. */
static inline unsigned count_fd_entries(bool include_dot_entries)
{
    DIR *dir = opendir("/proc/self/fd");
    assert(dir);
    unsigned count = 0;
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(dir))) {
        if (include_dot_entries || entry->d_name[0] != '.')
            ++count;
    }
    assert(!errno);
    assert(!closedir(dir));
    return count;
}

/* System call doubles return -1 and expose the injected error to the caller. */
static inline int fail_syscall(int error)
{
    errno = error;
    return -1;
}

#endif
