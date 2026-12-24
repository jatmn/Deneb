/* SPDX-License-Identifier: MPL-2.0 */
#include "web_pairing.h"

#ifdef DENEB_WEB_PAIR_PATH
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Volatile, owner-only state. The parent directory belongs to root.
 * Serialize renewal and consumption on the same file. */
struct invitation {
    int64_t issued;
    char code[DENEB_WEB_PAIR_DIGITS];
};

static int open_invitation(int flags, int lock)
{
    int fd = open(DENEB_WEB_PAIR_PATH, flags | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    if (fd < 0) return -1;
    struct stat st;
    /* Lock first. A code consumed meanwhile has no link left. */
    if ((lock && flock(fd, LOCK_EX | LOCK_NB)) || fstat(fd, &st) ||
        !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_uid != geteuid() ||
        (st.st_mode & 077)) {
        close(fd);
        return -1;
    }
    return fd;
}

static int remaining(int fd, const char *code)
{
    struct invitation invite;
    struct timespec now;
    if (strlen(code) != sizeof(invite.code) ||
        read(fd, &invite, sizeof(invite)) != sizeof(invite) ||
        clock_gettime(CLOCK_BOOTTIME, &now) ||
        invite.issued < 0 || invite.issued > now.tv_sec ||
        now.tv_sec - invite.issued >= DENEB_WEB_PAIR_SECONDS) return 0;
    unsigned diff = 0;
    for (size_t i = 0; i < sizeof(invite.code); ++i)
        diff |= (unsigned char)invite.code[i] ^ (unsigned char)code[i];
    return diff ? 0 : (int)(DENEB_WEB_PAIR_SECONDS - (now.tv_sec - invite.issued));
}

int web_pair_create(char code[DENEB_WEB_PAIR_DIGITS + 1])
{
    struct timespec now;
    unsigned char bytes[DENEB_WEB_PAIR_DIGITS / 2];
    code[0] = '\0';
    if (getrandom(bytes, sizeof(bytes), 0) != sizeof(bytes) ||
        clock_gettime(CLOCK_BOOTTIME, &now)) return -1;

    struct invitation invite = { .issued = now.tv_sec };
    const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        invite.code[2*i] = hex[bytes[i] >> 4];
        invite.code[2*i+1] = hex[bytes[i] & 15];
    }
    int fd = open_invitation(O_RDWR | O_CREAT, 1);
    if (fd < 0) return -1;
    int ok = !ftruncate(fd, 0) && write(fd, &invite, sizeof(invite)) == sizeof(invite);
    if (close(fd) || !ok) return -1;
    memcpy(code, invite.code, sizeof(invite.code));
    code[sizeof(invite.code)] = '\0';
    return 0;
}

int web_pair_remaining(const char *code)
{
    /* Take no lock. It would make a simultaneous Web setup fail. A partial
     * read can only happen while another code replaces this one. */
    int fd = open_invitation(O_RDONLY, 0);
    if (fd < 0) return 0;
    int seconds = remaining(fd, code);
    close(fd);
    return seconds;
}

int web_pair_consume(const char *code)
{
    int fd = open_invitation(O_RDWR, 1);
    if (fd < 0) return 0;
    int valid = remaining(fd, code) > 0 && !unlink(DENEB_WEB_PAIR_PATH);
    close(fd);
    return valid;
}
#endif
