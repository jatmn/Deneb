/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_IMAGE_PLATFORM_H
#define DENEB_IMAGE_PLATFORM_H

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#ifndef DENEB_OS_RELEASE
#define DENEB_OS_RELEASE "/etc/openwrt_release"
#endif

/* The caller reserves one extra byte to detect growth after fstat. */
static inline int deneb_read_release(int fd, char *data, size_t length)
{
    size_t used = 0;
    while (used <= length) {
        ssize_t n = read(fd, data + used, length + 1 - used);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return n == 0 && used == length;
        used += (size_t)n;
    }
    return 0;
}

/* Show only the distribution release and kernel version. Do not execute
 * release files or include hostnames, build users or kernel build strings. */
static inline void deneb_image_platform(char *out, size_t size)
{
    char release[32] = "";
    int fd = open(DENEB_OS_RELEASE, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd >= 0) {
        struct stat st;
        char data[1024];
        if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 &&
            st.st_size < (off_t)sizeof(data) && deneb_read_release(fd, data, st.st_size) &&
            !memchr(data, 0, st.st_size)) {
            data[st.st_size] = 0;
            const char prefix[] = "DISTRIB_RELEASE='";
            char *save;
            for (char *line = strtok_r(data, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
                if (strncmp(line, prefix, sizeof(prefix) - 1))
                    continue;
                const char *v = line + sizeof(prefix) - 1;
                size_t n = strspn(v, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.-_");
                if (n && n < sizeof(release) && !strcmp(v+n, "'"))
                    snprintf(release, sizeof(release), "%.*s", (int)n, v);
                break;
            }
        }
        close(fd);
    }
    struct utsname os;
    size_t n = !uname(&os) ? strspn(os.release, "0123456789.") : 0;
    if (n > 24)
        n = 0;
    snprintf(out, size, "OpenWrt%s%s  /  Linux%s%.*s", *release ? " " : "", release,
             n ? " " : "", (int)n, n ? os.release : "");
}
#endif
