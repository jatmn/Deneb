/* SPDX-License-Identifier: MPL-2.0 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int __real_fsync(int fd);

int __wrap_fsync(int fd)
{
    const char *fail_dir = getenv("DENEB_TEST_FAIL_DIR_FSYNC");
    if (fail_dir && strcmp(fail_dir, "1") == 0) {
        struct stat st;
        if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
            errno = EIO;
            return -1;
        }
    }
    return __real_fsync(fd);
}
