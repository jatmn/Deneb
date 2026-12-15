/* SPDX-License-Identifier: MPL-2.0 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int __real_fsync(int fd);

int __wrap_fsync(int fd)
{
    const char *fault = getenv("DENEB_TEST_FAIL_DIR_FSYNC");
    if (fault) {
        struct stat st;
        if (fstat(fd, &st) == 0 && ((S_ISDIR(st.st_mode) && !strcmp(fault, "1")) ||
                                   (S_ISREG(st.st_mode) && !strcmp(fault, "file")))) {
            errno = EIO;
            return -1;
        }
    }
    return __real_fsync(fd);
}
