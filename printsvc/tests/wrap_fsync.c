/* SPDX-License-Identifier: MPL-2.0 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int __real_fsync(int fd);

int __wrap_fsync(int fd)
{
    const char *fault = getenv("DENEB_TEST_FAIL_DIR_FSYNC");
    if (fault) {
        struct stat st;
        if (fstat(fd, &st) != 0)
            return -1;
#ifdef DENEB_AVR_VERIFY_INSTALLED
        if (!strcmp(fault, "interrupt")) {
            /* Interrupt both the file sync and the directory sync once. */
            static int interrupted_file, interrupted_dir;
            int *interrupted = S_ISDIR(st.st_mode) ? &interrupted_dir : &interrupted_file;
            if (!*interrupted) {
                *interrupted = 1;
                errno = EINTR;
                return -1;
            }
        }
        if (S_ISREG(st.st_mode) && !strcmp(fault, "stop-after-sync"))
            _exit(__real_fsync(fd) == 0 ? 99 : 98);
        const char *stage = DENEB_MOTION_FW_DIR "/.motion-controller-firmware.sha256.new";
        if (S_ISREG(st.st_mode) && !strcmp(fault, "link-stage") &&
            link(stage, DENEB_MOTION_FW_DIR "/saved") != 0)
            _exit(98);
        if (S_ISREG(st.st_mode) && (!strcmp(fault, "replace-stage") ||
                                   !strcmp(fault, "replace-and-fail"))) {
            if (rename(stage, DENEB_MOTION_FW_DIR "/saved") != 0 || symlink("saved", stage) != 0)
                _exit(98);
            if (!strcmp(fault, "replace-and-fail")) {
                errno = EIO;
                return -1;
            }
        }
#endif
        if ((S_ISDIR(st.st_mode) && !strcmp(fault, "1")) ||
            (S_ISREG(st.st_mode) && !strcmp(fault, "file")) ||
            !strcmp(fault, "all")) {
            errno = EIO;
            return -1;
        }
    }
    return __real_fsync(fd);
}
