/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_DF_TEST_OPEN_DESCRIPTORS_H
#define DENEB_DF_TEST_OPEN_DESCRIPTORS_H
#include <assert.h>
#include <dirent.h>
#include <errno.h>

/* The directory's own descriptor is counted equally in every sample. */
static unsigned open_descriptors(void)
{
    DIR *dir = opendir("/proc/self/fd");
    assert(dir);
    unsigned count = 0;
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(dir))) {
        if (entry->d_name[0] != '.')
            ++count;
    }
    assert(!errno);
    assert(!closedir(dir));
    return count;
}
#endif
