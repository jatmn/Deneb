/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int __real_fsync(int fd);

#ifdef DENEB_CONTROLLER_REPAIR
/* The power goes at one step of the receipt's publication. */
static void cut_power(const char *step)
{
    const char *fault = getenv("DENEB_TEST_FAIL_DIR_FSYNC");
    if (fault && !strcmp(fault, step))
        (void)raise(SIGKILL);
}

ssize_t __real_write(int fd, const void *data, size_t size);

ssize_t __wrap_write(int fd, const void *data, size_t size)
{
    struct stat st;
    /* The staging file is the only regular file the verifier writes to. */
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        cut_power("cut-created");
        const char *fault = getenv("DENEB_TEST_FAIL_DIR_FSYNC");
        if (fault && !strcmp(fault, "cut-partial"))
            size /= 2;
        ssize_t written = __real_write(fd, data, size);
        cut_power("cut-partial");
        cut_power("cut-written");
        return written;
    }
    return __real_write(fd, data, size);
}

int __real_renameat2(int from, const char *old, int to, const char *name, unsigned int flags);

int __wrap_renameat2(int from, const char *old, int to, const char *name, unsigned int flags)
{
    cut_power("cut-before-rename");
    int rc = __real_renameat2(from, old, to, name, flags);
    cut_power("cut-renamed");
    return rc;
}
#endif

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
#ifdef DENEB_CONTROLLER_REPAIR
        /* Only a write attempt's mark is an empty file. */
        if (S_ISREG(st.st_mode) && st.st_size == 0 && !strcmp(fault, "slow-mark"))
            (void)usleep(300000);
        if (S_ISREG(st.st_mode) && st.st_size != 0 && !strcmp(fault, "cut-synced")) {
            (void)__real_fsync(fd);
            cut_power("cut-synced");
        }
#endif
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
