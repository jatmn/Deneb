/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FAT_FIXTURE_H
#define DENEB_TEST_FAT_FIXTURE_H

#include <assert.h>
#include "../../common/tests/fixture_fd.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>

/* Change only the FAT flags between requests, leaving the selection's
 * timestamps and contents intact on the host filesystem. */
static ino_t hidden_file, hidden_folder, unreadable;
static ino_t inode(const char *path)
{
    struct stat st;
    assert(!stat(path, &st));
    return st.st_ino;
}

static inline int fat_hidden(int fd)
{
    struct stat st;
    assert(!fstat(fd, &st) && (fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
    if (st.st_ino == unreadable)
        return fail_syscall(EIO);
    return st.st_ino == hidden_file || st.st_ino == hidden_folder;
}

/* Compare descriptor counts before and after releasing a volume or job. */
static inline unsigned open_fds(void)
{
    return count_fd_entries(true);
}

#endif
