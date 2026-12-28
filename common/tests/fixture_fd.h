/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FIXTURE_FD_H
#define DENEB_TEST_FIXTURE_FD_H

#include "fixture_host.h"
#include <dirent.h>

/* The scan itself holds a descriptor. Only the absolute resource report
 * subtracts it. Leak checks compare samples taken in the same way. */
static inline unsigned count_fd_entries(bool include_dot_entries)
{
    FIXTURE_RESULT(DIR *dir, opendir("/proc/self/fd"), dir);
    unsigned count = 0;
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(dir))) {
        if (include_dot_entries || entry->d_name[0] != '.')
            ++count;
    }
    assert(!errno);
    return CHECKED_VALUE(!closedir(dir), count);
}

#endif
