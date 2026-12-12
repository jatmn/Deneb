/* SPDX-License-Identifier: MPL-2.0 */
#include "web_pairing.h"

#ifdef DENEB_WEB_PAIR_PATH
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Volatile, owner-only state. The parent directory belongs to root.
 * Serialize console renewal and consumption on the same file. */
struct invitation {
    int64_t issued;
    char code[16];
};

static int lock_invitation(int create)
{
    int fd = open(DENEB_WEB_PAIR_PATH, O_RDWR | O_NOFOLLOW | O_CLOEXEC |
                  O_NONBLOCK | (create ? O_CREAT : 0), 0600);
    if (fd < 0) return -1;
    struct stat st;
    if (flock(fd, LOCK_EX | LOCK_NB) || fstat(fd, &st) ||
        !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_uid != geteuid() ||
        (st.st_mode & 077)) {
        close(fd);
        return -1;
    }
    return fd;
}

int web_pair_issue(void)
{
#ifdef DENEB_IMAGE_STORAGE
    if (!isatty(STDOUT_FILENO)) {
        fputs("deneb-api --pair requires a private terminal. Run it without redirecting output.\n",
              stderr);
        return 1;
    }
#endif
    struct timespec now;
    unsigned char bytes[8];
    if (getrandom(bytes, sizeof(bytes), 0) != sizeof(bytes) ||
        clock_gettime(CLOCK_BOOTTIME, &now)) return 1;

    struct invitation invite = { .issued = now.tv_sec };
    const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        invite.code[2*i] = hex[bytes[i] >> 4];
        invite.code[2*i+1] = hex[bytes[i] & 15];
    }
    int fd = lock_invitation(1);
    if (fd < 0) return 1;
    int ok = !ftruncate(fd, 0) && write(fd, &invite, sizeof(invite)) == sizeof(invite);
    if (close(fd) || !ok) return 1;
    return printf("%.16s\n", invite.code) < 0;
}

int web_pair_consume(const char *code)
{
    struct invitation invite;
    struct timespec now;
    if (strlen(code) != sizeof(invite.code)) return 0;
    int fd = lock_invitation(0);
    if (fd < 0) return 0;
    int valid = read(fd, &invite, sizeof(invite)) == sizeof(invite) &&
                !clock_gettime(CLOCK_BOOTTIME, &now) &&
                invite.issued >= 0 && invite.issued <= now.tv_sec &&
                now.tv_sec - invite.issued < 300;
    if (valid) {
        unsigned diff = 0;
        for (size_t i = 0; i < sizeof(invite.code); ++i)
            diff |= (unsigned char)invite.code[i] ^ (unsigned char)code[i];
        valid = !diff && !unlink(DENEB_WEB_PAIR_PATH);
    }
    close(fd);
    return valid;
}
#endif
