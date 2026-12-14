/* SPDX-License-Identifier: MPL-2.0 */
#include <asm/ioctls.h>
#include <asm/termbits.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>

int __real_ioctl(int fd, unsigned long request, ...);

/* Only the simulated RAM programmer links this wrapper. */
int __wrap_ioctl(int fd, unsigned long request, ...)
{
    va_list args;
    va_start(args, request);
    int result;
    if (request == TCFLSH) {
        result = __real_ioctl(fd, request, va_arg(args, int));
    } else if (request == TCGETS2 || request == TCSETS2) {
        struct termios2 *settings = va_arg(args, struct termios2 *);
        if (request == TCSETS2 && settings->c_ospeed == 19200 &&
            getenv("DENEB_TEST_FAIL_UART_RESTORE")) {
            errno = EIO;
            result = -1;
        } else {
            result = __real_ioctl(fd, request, settings);
        }
    } else {
        errno = EINVAL;
        result = -1;
    }
    va_end(args);
    return result;
}
