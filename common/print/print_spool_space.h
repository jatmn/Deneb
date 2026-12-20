/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINT_SPOOL_SPACE_H
#define DENEB_PRINT_SPOOL_SPACE_H

#include <stddef.h>
#include <sys/statvfs.h>

/* Available allocation units after reserving 1 MiB for metadata. */
static inline int deneb_print_spool_room(int volume_fd, long long *units, unsigned long *unit)
{
    struct statvfs fs;
    if (fstatvfs(volume_fd, &fs) < 0 || !fs.f_frsize)
        return -1;
    long long reserve = 1 + (1024LL * 1024 - 1) / (long long)fs.f_frsize;
    *unit = fs.f_frsize;
    *units = (long long)fs.f_bavail - reserve;
    return 0;
}

/* Use allocation units to avoid overflowing a byte counter on the 32-bit target. */
static inline int deneb_print_spool_space(int volume_fd, size_t bytes)
{
    long long units;
    unsigned long unit;
    if (deneb_print_spool_room(volume_fd, &units, &unit))
        return -1;
    return units >= 0 && (unsigned long long)units >= bytes / unit + (bytes % unit != 0);
}

#endif
