/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FAT_FIXTURE_H
#define DENEB_TEST_FAT_FIXTURE_H

#include "../../common/tests/fixture_fd.h"

/* Change only the FAT flags between requests, leaving the selection's
 * timestamps and contents intact on the host filesystem. */
static ino_t hidden_file, hidden_folder, unreadable;
static ino_t inode(const char *path)
{
    FIXTURE_OUTPUT(struct stat st, !stat(path, &st));
    return st.st_ino;
}

static inline int fat_hidden(int fd)
{
    FIXTURE_OUTPUT(struct stat st, !fstat(fd, &st) && (fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
    FAIL_SYSCALL_WHEN(st.st_ino == unreadable, EIO);
    return st.st_ino == hidden_file || st.st_ino == hidden_folder;
}

#endif
