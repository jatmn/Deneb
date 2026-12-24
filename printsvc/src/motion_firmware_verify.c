/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "config.h"
#if defined(DENEB_AVR_PROGRAM_STOCK) || defined(DENEB_AVR_VERIFY_INSTALLED)
#define DENEB_AVR_PINNED
#include "sha256.h"
#endif

#include <asm/ioctls.h>
#include <asm/termbits.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum {
    IMAGE_FD = 3,
    RESET_FD = 4,
    CACHE_FD = 5,
    WRITE_ATTEMPTS = 3,
    STOP_PAGE_WRITES = 3,
    /* ATmega2560 flash minus the largest possible bootloader section. */
    APPLICATION_BYTES = 0x3e000,
    HEX_RECORD_BYTES = 5 + UINT8_MAX,
    FLASH_PAGE_BYTES = 256,
    FRAME_HEADER_BYTES = 5,
    PROGRAM_HEADER_BYTES = 10,
    REQUEST_BYTES = PROGRAM_HEADER_BYTES + FLASH_PAGE_BYTES,
    RESPONSE_BYTES = FLASH_PAGE_BYTES + 3,
    SIGN_ON_MAX_SIG_BYTES = 32,
    SIGN_ON_NOISE_LIMIT = 256,
    COMMAND_TIMEOUT_MS = 1000,
    SIGN_ON_TTY_TIMEOUT_MS = 250,
    SIGN_ON_TTY_ATTEMPTS = 5,
    FLASH_IO_TIMEOUT_MS = 5000,
    RESET_HOLD_MS = 20,
    RESET_SETTLE_MS = 150,
    RESET_WRITE_TIMEOUT_MS = 100,
    RESET_RELEASE_ATTEMPTS = 3,
    RESET_RELEASE_RETRY_MS = 5,
    DEFAULT_BAUD = 115200,
    MIN_BAUD = 9600,
    MAX_BAUD = 2000000,
    STK_START = 0x1b,
    STK_TOKEN = 0x0e,
    STK_OK = 0,
    STK_SIGN_ON = 0x01,
    STK_LOAD_ADDRESS = 0x06,
    STK_ENTER_PROGMODE = 0x10,
    STK_LEAVE_PROGMODE = 0x11,
    STK_PROGRAM_FLASH = 0x13,
    STK_READ_FLASH = 0x14,
    STK_READ_SIGNATURE = 0x1b
};

typedef struct {
    uint8_t bytes[APPLICATION_BYTES];
    uint8_t present[APPLICATION_BYTES / 8];
} firmware_image_t;

typedef struct {
    bool inspect;
    bool session;
    bool write_flash;
    bool recover;
    bool reset;
    bool cache_fd;
    bool baud_set;
    unsigned int baud;
    int receipt_dir;
} verify_options_t;

typedef struct {
    int fd;
    bool is_tty;
    bool posix_locked;
    bool locked;
    struct termios2 saved_tio;
    bool tio_saved;
    int saved_flags;
    bool flags_saved;
} peer_t;

typedef enum {
    VERIFY_MATCH = 0,
    VERIFY_USAGE = 2,
    VERIFY_IMAGE,
    VERIFY_PEER,
    VERIFY_IDENTITY,
    VERIFY_TIMEOUT,
    VERIFY_DISCONNECT,
    VERIFY_TRUNCATED,
    VERIFY_PROTOCOL,
    VERIFY_MISMATCH,
    VERIFY_BUSY,
    VERIFY_RESET,
    VERIFY_PROGRAM,
    VERIFY_CACHE,
    VERIFY_RESTORE,
    VERIFY_UNCONFIRMED,
    VERIFY_RECEIPT_EXISTS,
    VERIFY_STAGE_UNCONFIRMED,
    VERIFY_UNSTABLE,
    VERIFY_ATTEMPTS,
    VERIFY_MARK,
    VERIFY_STOP_PAGE,
    VERIFY_NOT_NEEDED
} verify_result_t;

#if defined(DENEB_AVR_PROBE_ONLY) + defined(DENEB_AVR_INSPECT_ONLY) + \
    defined(DENEB_AVR_PROGRAM_STOCK) + defined(DENEB_AVR_VERIFY_INSTALLED) > 1
#error "Choose exactly one restricted AVR mode"
#endif

/* DENEB_CONTROLLER_REPAIR adds --repair-installed to the installed
 * verifier. Only an image built with --controller-repair defines it. */
#if defined(DENEB_CONTROLLER_REPAIR) && !defined(DENEB_AVR_VERIFY_INSTALLED)
#error "The controller repair belongs to the installed verifier"
#endif

#ifdef DENEB_AVR_VERIFY_INSTALLED
#ifndef DENEB_AVR_IMAGE_PATH
#define DENEB_AVR_IMAGE_PATH DENEB_MOTION_FW_HEX
#endif
#endif

#if defined(DENEB_AVR_PROBE_ONLY) || defined(DENEB_AVR_PINNED)
#define DENEB_AVR_FIXED_SESSION
#endif
#if defined(DENEB_AVR_PROGRAM_STOCK) || defined(DENEB_CONTROLLER_REPAIR) || \
    (!defined(DENEB_AVR_FIXED_SESSION) && !defined(DENEB_AVR_INSPECT_ONLY))
#define DENEB_AVR_CAN_PROGRAM
#endif

#if !defined(DENEB_AVR_INSPECT_ONLY) && !defined(DENEB_AVR_FIXED_SESSION)
static void print_usage(const char *program)
{
    fprintf(stderr,
            "Usage: %s --inspect 3<IMAGE.hex (offline)\n"
            "       %s [--session] [--write-flash] [--reset] [--cache-fd] [--baud RATE] "
            "3<IMAGE.hex (connected local stream socket or RW TTY on stdin; "
            "optional writable reset GPIO on fd 4; optional writable cache receipt on fd 5)\n",
            program, program);
}

static bool parse_baud(const char *arg, unsigned int *out_baud)
{
    if (!arg || arg[0] < '0' || arg[0] > '9')
        return false;
    errno = 0;
    char *end = NULL;
    unsigned long value = strtoul(arg, &end, 10);
    if (errno != 0 || !end || *end != '\0' || value < MIN_BAUD || value > MAX_BAUD)
        return false;
    *out_baud = (unsigned int)value;
    return true;
}

static bool parse_options(int argc, char **argv, verify_options_t *opts)
{
    opts->inspect = argc == 2 && strcmp(argv[1], "--inspect") == 0;
    if (opts->inspect)
        return true;
    opts->session = false;
    opts->write_flash = false;
    opts->reset = false;
    opts->cache_fd = false;
    opts->baud_set = false;
    opts->baud = DEFAULT_BAUD;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--session") == 0) {
            opts->session = true;
        } else if (strcmp(argv[i], "--write-flash") == 0) {
            opts->write_flash = true;
        } else if (strcmp(argv[i], "--reset") == 0) {
            opts->reset = true;
        } else if (strcmp(argv[i], "--cache-fd") == 0) {
            opts->cache_fd = true;
        } else if (strcmp(argv[i], "--baud") == 0) {
            if (i + 1 >= argc || !parse_baud(argv[i + 1], &opts->baud))
                return false;
            opts->baud_set = true;
            ++i;
        } else {
            return false;
        }
    }
    if (opts->cache_fd && !opts->write_flash)
        return false;
    return true;
}
#endif

static int nibble(int ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

static bool decode_record(const char *line, size_t len, uint8_t *record)
{
    if (len < 11 || len % 2 == 0 || line[0] != ':')
        return false;

    unsigned sum = 0;
    for (size_t i = 0; i < len / 2; ++i) {
        int hi = nibble(line[1 + 2 * i]);
        int lo = nibble(line[2 + 2 * i]);
        if (hi < 0 || lo < 0)
            return false;
        record[i] = (uint8_t)((hi << 4) | lo);
        sum += record[i];
    }
    return len == 1 + 2 * (5 + (size_t)record[0]) && (sum & 0xff) == 0;
}

static bool image_has_byte(const firmware_image_t *image, uint32_t address)
{
    return (image->present[address / 8] & (1u << (address % 8))) != 0;
}

static bool read_image(FILE *file, firmware_image_t *image)
{
    char line[1 + 2 * HEX_RECORD_BYTES + 1];  /* Optional CR before LF. */
    uint8_t record[HEX_RECORD_BYTES];
    uint32_t base = 0;
    bool have_data = false;
    bool have_eof = false;
#ifdef DENEB_AVR_VERIFY_INSTALLED
    deneb_sha256_t raw;
    deneb_sha256_init(&raw);
#endif

    for (;;) {
        size_t len = 0;
        int ch;
        while ((ch = fgetc(file)) != EOF && ch != '\n') {
            if (len == sizeof(line))
                return false;
            line[len++] = (char)ch;
        }
        if (ch == EOF && len == 0) {
#ifdef DENEB_AVR_VERIFY_INSTALLED
            uint8_t digest[32];
            char hex[65];
            deneb_sha256_final(&raw, digest);
            deneb_sha256_hex(digest, hex);
            if (strcmp(hex, DENEB_MOTION_FW_SHA256) != 0)
                return false;
#endif
            return !ferror(file) && have_eof && have_data;
        }
#ifdef DENEB_AVR_VERIFY_INSTALLED
        /* Bind the service's file digest to exactly the records we parse. */
        deneb_sha256_update(&raw, (const uint8_t *)line, len);
        if (ch == '\n')
            deneb_sha256_update(&raw, (const uint8_t *)"\n", 1);
#endif
        if (ch == '\n' && len > 0 && line[len - 1] == '\r')
            --len;
        if (have_eof || len > 1 + 2 * HEX_RECORD_BYTES ||
            !decode_record(line, len, record))
            return false;

        uint32_t count = record[0];
        uint32_t offset = ((uint32_t)record[1] << 8) | record[2];
        switch (record[3]) {
        case 0x00: {
            uint32_t address = base + offset;
            if (count == 0 || count > 0x10000u - offset ||
                address >= APPLICATION_BYTES || count > APPLICATION_BYTES - address)
                return false;
            for (uint32_t i = 0; i < count; ++i, ++address) {
                if (image_has_byte(image, address))
                    return false;
                image->bytes[address] = record[4 + i];
                image->present[address / 8] |= (uint8_t)(1u << (address % 8));
            }
            have_data = true;
            break;
        }
        case 0x01:
            if (count != 0 || offset != 0)
                return false;
            have_eof = true;
            break;
        case 0x02:
        case 0x04:
            if (count != 2 || offset != 0)
                return false;
            base = ((uint32_t)record[4] << 8) | record[5];
            base <<= record[3] == 0x02 ? 4 : 16;
            if (base >= APPLICATION_BYTES)
                return false;
            break;
        default:
            return false;
        }
    }
}

/* read_image requires at least one byte, all below APPLICATION_BYTES. */
static uint32_t last_page(const firmware_image_t *image)
{
    for (uint32_t end = APPLICATION_BYTES; end > 0; --end)
        if (image_has_byte(image, end - 1))
            return (end - 1) / FLASH_PAGE_BYTES * FLASH_PAGE_BYTES;
    return 0;
}

#ifdef DENEB_AVR_PINNED
/* Pin the actual bytes to be sent, after parsing and before opening the
 * transport. Neither a second file read nor a caller-supplied digest is used. */
static bool carried_application(const firmware_image_t *image)
{
    const uint32_t size = 71816;
    for (uint32_t a = 0; a < APPLICATION_BYTES; ++a)
        if (image_has_byte(image, a) != (a < size))
            return false;
    deneb_sha256_t ctx;
    uint8_t digest[32];
    char hex[65];
    deneb_sha256_init(&ctx);
    deneb_sha256_update(&ctx, image->bytes, size);
    deneb_sha256_final(&ctx, digest);
    deneb_sha256_hex(digest, hex);
    return strcmp(hex, "76f7ae033620434e99989a02cf73962fa08104a31404522115e60c1131aa6e82") == 0;
}

/* The supervisor supplies already-open descriptors. Refuse a different
 * UART or reset export before changing either one's state. */
#ifndef DENEB_AVR_UART_PATH
#define DENEB_AVR_UART_PATH "/dev/ttyS1"
#endif
#ifndef DENEB_AVR_RESET_PATH
#define DENEB_AVR_RESET_PATH "/sys/class/gpio/deneb-avr-reset/value"
#endif
static bool bound_to(int fd, const char *path)
{
    struct stat actual, expected;
    return fstat(fd, &actual) == 0 && stat(path, &expected) == 0 &&
           actual.st_dev == expected.st_dev && actual.st_ino == expected.st_ino;
}
#endif

/* Exclude all controller access from the default RAM image. */
#ifndef DENEB_AVR_INSPECT_ONLY
static bool connected_local_stream(int fd)
{
    struct sockaddr_storage address;
    socklen_t address_size = sizeof(address);
    int type;
    socklen_t type_size = sizeof(type);

    return getpeername(fd, (struct sockaddr *)&address, &address_size) == 0 &&
           address.ss_family == AF_UNIX &&
           getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_size) == 0 &&
           type == SOCK_STREAM;
}

static bool configure_tty(peer_t *peer, unsigned int baud)
{
    struct termios2 orig;
    struct termios2 tio;

    if (ioctl(peer->fd, TCGETS2, &orig) != 0)
        return false;
    tio = orig;

    tio.c_iflag &= ~(IGNBRK | BRKINT | PARMRK | ISTRIP |
                     INLCR | IGNCR | ICRNL | IXON | IXOFF | IXANY);
    tio.c_oflag &= ~OPOST;
    tio.c_lflag &= ~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    tio.c_cflag &= ~(tcflag_t)(CSIZE | PARENB | CSTOPB | CRTSCTS | CBAUD | CIBAUD);
    tio.c_cflag |= (CLOCAL | CREAD | CS8 | BOTHER);
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    tio.c_ispeed = baud;
    tio.c_ospeed = baud;

    if (ioctl(peer->fd, TCSETS2, &tio) != 0)
        return false;
    /* Restore what was found, except echo. An echoing port sends the
     * controller's own output back to it as input, and a port nobody has
     * configured since boot echoes by default. */
    orig.c_lflag &= ~(tcflag_t)(ECHO | ECHONL);
    peer->saved_tio = orig;
    peer->tio_saved = true;
    return true;
}

static int lock_posix_exclusive(int fd)
{
    struct flock fl = {
        .l_type = F_WRLCK,
        .l_whence = SEEK_SET,
        .l_start = 0,
        .l_len = 0
    };
    int rc;
    do {
        rc = fcntl(fd, F_SETLK, &fl);
    } while (rc < 0 && errno == EINTR);
    return rc;
}

static void unlock_posix(int fd)
{
    struct flock fl = {
        .l_type = F_UNLCK,
        .l_whence = SEEK_SET,
        .l_start = 0,
        .l_len = 0
    };
    int rc;
    do {
        rc = fcntl(fd, F_SETLK, &fl);
    } while (rc < 0 && errno == EINTR);
}

static bool restore_peer(peer_t *peer)
{
    bool restored = true;
    if (peer->flags_saved) {
        if (fcntl(peer->fd, F_SETFL, peer->saved_flags) < 0)
            restored = false;
        peer->flags_saved = false;
    }
    if (peer->tio_saved) {
        if (ioctl(peer->fd, TCSETS2, &peer->saved_tio) < 0)
            restored = false;
        peer->tio_saved = false;
    }
    return restored;
}

static void unlock_peer(peer_t *peer)
{
    if (peer->locked) {
        (void)flock(peer->fd, LOCK_UN);
        peer->locked = false;
    }
    if (peer->posix_locked) {
        unlock_posix(peer->fd);
        peer->posix_locked = false;
    }
}

static verify_result_t open_peer(peer_t *peer, const verify_options_t *opts)
{
    memset(peer, 0, sizeof(*peer));
    peer->fd = STDIN_FILENO;

    if (connected_local_stream(STDIN_FILENO)) {
        if (opts->baud_set)
            return VERIFY_USAGE;
        return VERIFY_MATCH;
    }

    if (!isatty(STDIN_FILENO))
        return VERIFY_PEER;

    int flags = fcntl(STDIN_FILENO, F_GETFL);
    if (flags < 0 || (flags & O_ACCMODE) != O_RDWR)
        return VERIFY_PEER;

    /*
     * Acquire a per-process POSIX record lock before flock() so concurrent
     * verifier processes inheriting the same open TTY file description still
     * mutually exclude each other without disturbing the holder's flock().
     */
    if (lock_posix_exclusive(STDIN_FILENO) < 0)
        return (errno == EACCES || errno == EAGAIN) ? VERIFY_BUSY : VERIFY_PEER;
    peer->posix_locked = true;

    int lock_rc;
    do {
        lock_rc = flock(STDIN_FILENO, LOCK_EX | LOCK_NB);
    } while (lock_rc < 0 && errno == EINTR);
    if (lock_rc < 0) {
        int err = errno;
        return (err == EWOULDBLOCK || err == EAGAIN) ? VERIFY_BUSY : VERIFY_PEER;
    }
    peer->locked = true;

    if (!configure_tty(peer, opts->baud)) {
        return VERIFY_PEER;
    }

    /* Re-read status flags under both locks so a prior holder's O_NONBLOCK restore cannot race. */
    flags = fcntl(STDIN_FILENO, F_GETFL);
    if (flags < 0) {
        return VERIFY_PEER;
    }
    if (!(flags & O_NONBLOCK)) {
        if (fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK) < 0) {
            return VERIFY_PEER;
        }
        peer->saved_flags = flags;
        peer->flags_saved = true;
    }

    (void)ioctl(STDIN_FILENO, TCFLSH, TCIFLUSH);
    peer->is_tty = true;
    return VERIFY_MATCH;
}

static int64_t monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
        return -1;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static bool sleep_ms(int ms)
{
    struct timespec rem = {
        .tv_sec = ms / 1000,
        .tv_nsec = (long)(ms % 1000) * 1000000L
    };
    while (nanosleep(&rem, &rem) < 0) {
        if (errno != EINTR)
            return false;
    }
    return true;
}

static bool write_reset_level(char level)
{
#ifdef DENEB_AVR_FIXED_SESSION
    /* The stock sysfs descriptor inverts the active-high reset signal.
     * Our named GPIO 17 export exposes physical levels instead. */
    level = level == '0' ? '1' : '0';
#endif
    if (lseek(RESET_FD, 0, SEEK_SET) < 0 && errno != ESPIPE)
        return false;
    int64_t start = monotonic_ms();
    if (start < 0)
        return false;
    int64_t deadline = start + RESET_WRITE_TIMEOUT_MS;
    for (;;) {
        ssize_t n = write(RESET_FD, &level, 1);
        if (n == 1)
            return true;
        if (n < 0 && errno == EINTR)
            continue;
        if (n == 0 || (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))) {
            int64_t now = monotonic_ms();
            if (now < 0 || now >= deadline)
                return false;
            struct pollfd pfd = { .fd = RESET_FD, .events = POLLOUT };
            int ready = poll(&pfd, 1, (int)(deadline - now));
            if (ready < 0 && errno == EINTR)
                continue;
            if (ready <= 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)))
                return false;
            continue;
        }
        return false;
    }
}

static bool release_reset_gpio(void)
{
    for (int attempt = 0; attempt < RESET_RELEASE_ATTEMPTS; ++attempt) {
        if (write_reset_level('1'))
            return true;
        if (attempt + 1 < RESET_RELEASE_ATTEMPTS)
            (void)sleep_ms(RESET_RELEASE_RETRY_MS);
    }
    return false;
}

static verify_result_t pulse_reset_gpio(const peer_t *peer)
{
    int flags = fcntl(RESET_FD, F_GETFL);
    if (flags < 0)
        return VERIFY_RESET;
    int acc = flags & O_ACCMODE;
    if (acc != O_WRONLY && acc != O_RDWR)
        return VERIFY_RESET;

    bool flags_saved = false;
    if (!(flags & O_NONBLOCK)) {
        if (fcntl(RESET_FD, F_SETFL, flags | O_NONBLOCK) < 0)
            return VERIFY_RESET;
        flags_saved = true;
    }

    verify_result_t result = VERIFY_MATCH;
    if (!write_reset_level('0')) {
        result = VERIFY_RESET;
    } else if (!sleep_ms(RESET_HOLD_MS)) {
        (void)release_reset_gpio();
        result = VERIFY_RESET;
    } else if (!release_reset_gpio()) {
        result = VERIFY_RESET;
    } else if (!sleep_ms(RESET_SETTLE_MS)) {
        result = VERIFY_RESET;
    } else if (peer->is_tty) {
        (void)ioctl(peer->fd, TCFLSH, TCIFLUSH);
    }

    if (flags_saved)
        (void)fcntl(RESET_FD, F_SETFL, flags);
    return result;
}

static verify_result_t transfer(const peer_t *peer, bool input, uint8_t *bytes,
                                size_t len, int64_t deadline, bool receiving_frame)
{
    struct pollfd pfd = { .fd = peer->fd, .events = input ? POLLIN : POLLOUT };
    size_t done = 0;
    while (done < len) {
        bool partial_reply = input && (receiving_frame || done != 0);
        int64_t now = monotonic_ms();
        if (now < 0)
            return VERIFY_PEER;
        if (now >= deadline)
            return partial_reply ? VERIFY_TRUNCATED : VERIFY_TIMEOUT;

        int ready = poll(&pfd, 1, (int)(deadline - now));
        if (ready == 0 || (ready < 0 && errno == EINTR))
            continue;
        if (ready < 0 || (pfd.revents & POLLNVAL))
            return VERIFY_PEER;

        ssize_t n;
        if (peer->is_tty) {
            n = input
                ? read(peer->fd, bytes + done, len - done)
                : write(peer->fd, bytes + done, len - done);
        } else {
            n = input
                ? recv(peer->fd, bytes + done, len - done, MSG_DONTWAIT)
                : send(peer->fd, bytes + done, len - done, MSG_DONTWAIT | MSG_NOSIGNAL);
        }
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (n == 0 ||
            (n < 0 && (errno == ECONNRESET || errno == EPIPE ||
                       (peer->is_tty && errno == EIO))))
            return partial_reply ? VERIFY_TRUNCATED : VERIFY_DISCONNECT;
        if (n < 0)
            return VERIFY_PEER;
        done += (size_t)n;
    }
    return VERIFY_MATCH;
}

static uint8_t frame_xor(const uint8_t *p, size_t len)
{
    uint8_t checksum = 0;
    for (size_t i = 0; i < len; ++i)
        checksum ^= p[i];
    return checksum;
}

static verify_result_t exchange_frame(const peer_t *peer, uint8_t *sequence,
                                      const uint8_t *request, size_t request_size,
                                      uint8_t *reply, size_t max_reply_size,
                                      size_t expected_reply_size,
                                      size_t *actual_reply_size,
                                      int timeout_ms, bool skip_leading_noise)
{
    uint8_t frame[FRAME_HEADER_BYTES + REQUEST_BYTES + 1] = {
        STK_START, *sequence,
        (uint8_t)(request_size >> 8), (uint8_t)(request_size & 0xff),
        STK_TOKEN
    };
    size_t body_end = FRAME_HEADER_BYTES + request_size;
    memcpy(frame + FRAME_HEADER_BYTES, request, request_size);
    frame[body_end] = frame_xor(frame, body_end);

    int64_t start = monotonic_ms();
    if (start < 0)
        return VERIFY_PEER;
    verify_result_t result = transfer(peer, false, frame, body_end + 1,
                                      start + COMMAND_TIMEOUT_MS, false);
    if (result != VERIFY_MATCH)
        return result;

    /* AVR068 counts the time to receive the complete reply after sending. */
    start = monotonic_ms();
    if (start < 0)
        return VERIFY_PEER;
    int64_t deadline = start + timeout_ms;

    if (skip_leading_noise) {
        bool found_start = false;
        for (int discarded = 0; discarded < SIGN_ON_NOISE_LIMIT; ++discarded) {
            result = transfer(peer, true, &frame[0], 1, deadline, false);
            if (result != VERIFY_MATCH)
                return result;
            if (frame[0] == STK_START) {
                found_start = true;
                break;
            }
        }
        if (!found_start)
            return VERIFY_PROTOCOL;
        result = transfer(peer, true, frame + 1, FRAME_HEADER_BYTES - 1, deadline, true);
    } else {
        result = transfer(peer, true, frame, FRAME_HEADER_BYTES, deadline, false);
    }
    if (result != VERIFY_MATCH)
        return result;

    size_t claimed_size = ((size_t)frame[2] << 8) | frame[3];
    if (frame[0] != STK_START || frame[1] != *sequence || frame[4] != STK_TOKEN ||
        claimed_size < 2 || claimed_size > max_reply_size)
        return VERIFY_PROTOCOL;
    result = transfer(peer, true, reply, claimed_size + 1, deadline, true);
    if (result != VERIFY_MATCH)
        return result;
    if ((frame_xor(frame, FRAME_HEADER_BYTES) ^ frame_xor(reply, claimed_size + 1)) != 0 ||
        reply[0] != request[0])
        return VERIFY_PROTOCOL;
    if (reply[1] != STK_OK) {
        ++*sequence;
        if (request[0] == STK_PROGRAM_FLASH && claimed_size == 2)
            return VERIFY_PROGRAM;
        return VERIFY_PROTOCOL;
    }
    if (expected_reply_size != 0) {
        if (claimed_size < expected_reply_size)
            return VERIFY_TRUNCATED;
        if (reply[expected_reply_size - 1] != STK_OK) {
            /* The complete, checksum-valid response consumed this sequence.
             * Use a fresh one for LEAVE, just as for a leading error. */
            ++*sequence;
            return VERIFY_PROTOCOL;
        }
    }
    if (actual_reply_size)
        *actual_reply_size = claimed_size;

    ++*sequence;
    return VERIFY_MATCH;
}

static verify_result_t exchange(const peer_t *peer, uint8_t *sequence,
                                const uint8_t *request, size_t request_size,
                                uint8_t *reply, size_t reply_size)
{
    int timeout_ms = (request[0] == STK_READ_FLASH || request[0] == STK_PROGRAM_FLASH)
        ? FLASH_IO_TIMEOUT_MS
        : COMMAND_TIMEOUT_MS;
    return exchange_frame(peer, sequence, request, request_size,
                          reply, reply_size, reply_size, NULL, timeout_ms, false);
}

static verify_result_t sign_on(const peer_t *peer, uint8_t *sequence)
{
    const uint8_t request[] = { STK_SIGN_ON };
    uint8_t reply[3 + SIGN_ON_MAX_SIG_BYTES + 1];
    int attempts = peer->is_tty ? SIGN_ON_TTY_ATTEMPTS : 1;
    int timeout_ms = peer->is_tty ? SIGN_ON_TTY_TIMEOUT_MS : COMMAND_TIMEOUT_MS;

    for (int attempt = 0; attempt < attempts; ++attempt) {
        size_t reply_len = 0;
        verify_result_t result = exchange_frame(
            peer, sequence, request, sizeof(request),
            reply, 3 + SIGN_ON_MAX_SIG_BYTES, 0, &reply_len,
            timeout_ms, peer->is_tty);
        if (result == VERIFY_MATCH) {
            if (reply_len < 4 || reply[2] == 0 || reply_len != 3 + (size_t)reply[2])
                return VERIFY_PROTOCOL;
            for (size_t i = 0; i < reply[2]; ++i) {
                if (reply[3 + i] < 0x20 || reply[3 + i] > 0x7e)
                    return VERIFY_PROTOCOL;
            }
            return VERIFY_MATCH;
        }
        bool retryable = (result == VERIFY_TIMEOUT ||
                          result == VERIFY_TRUNCATED ||
                          result == VERIFY_PROTOCOL);
        if (!retryable || attempt + 1 == attempts)
            return result;
        ++*sequence;
        (void)ioctl(peer->fd, TCFLSH, TCIFLUSH);
    }
    return VERIFY_TIMEOUT;
}

static verify_result_t enter_progmode(const peer_t *peer, uint8_t *sequence)
{
    /* AVR068 CMD_ENTER_PROGMODE_ISP parameters for ATmega2560 ISP/bootloader. */
    const uint8_t request[] = {
        STK_ENTER_PROGMODE, 200, 100, 25, 32, 0, 0x53, 3, 0xac, 0x53, 0x00, 0x00
    };
    uint8_t reply[3];
    return exchange(peer, sequence, request, sizeof(request), reply, 2);
}

static verify_result_t leave_progmode(const peer_t *peer, uint8_t *sequence)
{
    const uint8_t request[] = { STK_LEAVE_PROGMODE, 1, 1 };
    uint8_t reply[3];
    return exchange(peer, sequence, request, sizeof(request), reply, 2);
}

static verify_result_t verify_signature(const peer_t *peer, uint8_t *sequence)
{
    static const uint8_t signature[] = { 0x1e, 0x98, 0x01 };
    uint8_t reply[5];

    for (size_t i = 0; i < sizeof(signature); ++i) {
        const uint8_t request[] = { STK_READ_SIGNATURE, 4, 0x30, 0, (uint8_t)i, 0 };
        verify_result_t result = exchange(peer, sequence, request, sizeof(request), reply, 4);
        if (result != VERIFY_MATCH)
            return result;
        if (reply[2] != signature[i])
            return VERIFY_IDENTITY;
    }
    return VERIFY_MATCH;
}

static verify_result_t load_word_address(const peer_t *peer, uint8_t *sequence, uint32_t byte_addr)
{
    uint32_t word = byte_addr / 2;
    const uint8_t address[] = {
        STK_LOAD_ADDRESS, 0x80, (uint8_t)(word >> 16),
        (uint8_t)(word >> 8), (uint8_t)word
    };
    uint8_t reply[3];
    return exchange(peer, sequence, address, sizeof(address), reply, 2);
}

static verify_result_t read_flash_page(const peer_t *peer, uint8_t *sequence,
                                       uint32_t page, uint8_t *reply)
{
    verify_result_t result = load_word_address(peer, sequence, page);
    if (result != VERIFY_MATCH)
        return result;
    const uint8_t request[] = {
        STK_READ_FLASH, (uint8_t)(FLASH_PAGE_BYTES >> 8),
        (uint8_t)(FLASH_PAGE_BYTES & 0xff), 0x20
    };
    return exchange(peer, sequence, request, sizeof(request), reply, FLASH_PAGE_BYTES + 3);
}

#ifndef DENEB_AVR_VERIFY_INSTALLED
static verify_result_t verify_flash_sparse(const peer_t *peer, uint8_t *sequence,
                                           const firmware_image_t *image)
{
    uint8_t reply[RESPONSE_BYTES + 1];

    for (uint32_t page = 0; page < APPLICATION_BYTES; page += FLASH_PAGE_BYTES) {
        uint32_t start = page;
        uint32_t end = page + FLASH_PAGE_BYTES;
        while (start < end && !image_has_byte(image, start))
            ++start;
        if (start == end)
            continue;
        /* The Connect returned a bad trailing status on the short final
         * read. Read a whole aligned page but compare only the HEX bytes. */
        verify_result_t result = read_flash_page(peer, sequence, page, reply);
        if (result != VERIFY_MATCH)
            return result;
        for (uint32_t a = start; a < end; ++a) {
            if (image_has_byte(image, a) && reply[2 + a - page] != image->bytes[a]) {
                fprintf(stderr, "Flash mismatch at byte 0x%05lx\n", (unsigned long)a);
                return VERIFY_MISMATCH;
            }
        }
    }
    return VERIFY_MATCH;
}

#endif

#if !defined(DENEB_AVR_FIXED_SESSION) || defined(DENEB_AVR_VERIFY_INSTALLED)
static bool sync_fd(int fd)
{
    int rc;
    do {
        rc = fsync(fd);
    } while (rc < 0 && errno == EINTR);
    return rc == 0;
}
#endif

#ifndef DENEB_AVR_FIXED_SESSION
static bool validate_cache_fd(void)
{
    int flags = fcntl(CACHE_FD, F_GETFL);
    if (flags < 0)
        return false;
    int acc = flags & O_ACCMODE;
    if (acc != O_WRONLY && acc != O_RDWR)
        return false;
    struct stat st;
    return fstat(CACHE_FD, &st) == 0 && S_ISREG(st.st_mode);
}

static bool sync_parent_dir(const char *path)
{
    const char *slash = strrchr(path, '/');
    if (!slash)
        return false;
    char dir_path[256];
    size_t len = (slash == path) ? 1u : (size_t)(slash - path);
    if (len >= sizeof(dir_path))
        return false;
    memcpy(dir_path, path, len);
    dir_path[len] = '\0';

    for (;;) {
        int dir_fd = open(dir_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dir_fd >= 0) {
            bool ok = sync_fd(dir_fd);
            close(dir_fd);
            return ok;
        }
        if (errno != ENOENT)
            return false;
        if (strcmp(dir_path, "/") == 0 || strcmp(dir_path, ".") == 0)
            return false;
        char *parent = strrchr(dir_path, '/');
        if (!parent) {
            strcpy(dir_path, ".");
        } else if (parent == dir_path) {
            dir_path[1] = '\0';
        } else {
            *parent = '\0';
        }
    }
}

static verify_result_t invalidate_firmware_cache(const peer_t *peer,
                                                 const verify_options_t *opts)
{
    if (opts->cache_fd) {
        if (!validate_cache_fd())
            return VERIFY_CACHE;
        int rc;
        do {
            rc = ftruncate(CACHE_FD, 0);
        } while (rc < 0 && errno == EINTR);
        if (rc < 0 || !sync_fd(CACHE_FD))
            return VERIFY_CACHE;
        return VERIFY_MATCH;
    }

    if (peer->is_tty) {
        /*
         * Sync the parent directory even on ENOENT so a retry after a prior
         * unlink() + failed directory fsync() cannot program flash before the
         * deletion is durable on storage.
         */
        if (unlink(DENEB_MOTION_FW_CACHE) == 0 || errno == ENOENT) {
            if (!sync_parent_dir(DENEB_MOTION_FW_CACHE))
                return VERIFY_CACHE;
        } else {
            return VERIFY_CACHE;
        }
    }
    return VERIFY_MATCH;
}

#endif

#ifndef DENEB_AVR_PROBE_ONLY
static uint8_t programmed_byte(const firmware_image_t *image, uint32_t address)
{
    if (image_has_byte(image, address))
        return image->bytes[address];
#ifdef DENEB_AVR_PINNED
    /* The pinned HEX is dense. The stock controller had 120 trailing zeros. */
    return 0x00;
#else
    return 0xff;
#endif
}

/* Compare every byte from the given page to the end of the programmed
 * span, including final padding. */
static verify_result_t verify_flash_pages(const peer_t *peer, uint8_t *sequence,
                                          const firmware_image_t *image, uint32_t page)
{
    const uint32_t max_page = last_page(image);
    uint8_t reply[RESPONSE_BYTES + 1];
    for (; page <= max_page; page += FLASH_PAGE_BYTES) {
        verify_result_t result = read_flash_page(peer, sequence, page, reply);
        if (result != VERIFY_MATCH)
            return result;

        for (uint32_t i = 0; i < FLASH_PAGE_BYTES; ++i) {
            uint32_t a = page + i;
            uint8_t expected = programmed_byte(image, a);
            if (reply[2 + i] != expected) {
                fprintf(stderr, "Flash mismatch at byte 0x%05lx\n", (unsigned long)a);
                return VERIFY_MISMATCH;
            }
        }
    }
    return VERIFY_MATCH;
}

#endif

#ifdef DENEB_AVR_CAN_PROGRAM
#if defined(DENEB_AVR_PROGRAM_STOCK) || defined(DENEB_CONTROLLER_REPAIR)
/* Reset the controller and open a new bootloader session on it. */
static verify_result_t restart_session(const peer_t *peer, uint8_t *sequence)
{
    verify_result_t result = pulse_reset_gpio(peer);
    *sequence = 1;
    if (result == VERIFY_MATCH)
        result = sign_on(peer, sequence);
    if (result == VERIFY_MATCH)
        result = enter_progmode(peer, sequence);
    if (result == VERIFY_MATCH)
        result = verify_signature(peer, sequence);
    return result;
}
#endif

static verify_result_t program_flash_page(const peer_t *peer, uint8_t *sequence,
                                          uint32_t page, const uint8_t *data,
                                          bool *flash_mutated)
{
    uint8_t request[PROGRAM_HEADER_BYTES + FLASH_PAGE_BYTES] = {
        STK_PROGRAM_FLASH,
        (uint8_t)(FLASH_PAGE_BYTES >> 8),
        (uint8_t)(FLASH_PAGE_BYTES & 0xff),
        0xc1,  /* Page mode, RDY/BSY poll, write page (AVR068). */
        10,    /* Delay ms (ATmega2560 tWD_FLASH >= 4.5 ms). */
        0x40,  /* Load Program Memory Page, Low byte. */
        0x4c,  /* Write Program Memory Page. */
        0x20,  /* Read Program Memory, Low byte. */
        0xff,
        0xff
    };
    uint8_t reply[3];

    verify_result_t result = load_word_address(peer, sequence, page);
    if (result != VERIFY_MATCH)
        return result;
    memcpy(request + PROGRAM_HEADER_BYTES, data, FLASH_PAGE_BYTES);
    *flash_mutated = true;
    return exchange(peer, sequence, request, sizeof(request), reply, 2);
}

/* Program sequentially, using the same padding as the verification pass. */
static verify_result_t program_flash_pages(const peer_t *peer, uint8_t *sequence,
                                           const firmware_image_t *image, uint32_t page,
                                           uint32_t max_page, bool *flash_mutated)
{
    uint8_t data[FLASH_PAGE_BYTES];
    verify_result_t result = VERIFY_MATCH;
    for (; result == VERIFY_MATCH && page <= max_page; page += FLASH_PAGE_BYTES) {
        for (uint32_t i = 0; i < FLASH_PAGE_BYTES; ++i)
            data[i] = programmed_byte(image, page + i);
        result = program_flash_page(peer, sequence, page, data, flash_mutated);
    }
    return result;
}

#ifndef DENEB_CONTROLLER_REPAIR
static verify_result_t program_and_verify_flash(const peer_t *peer, uint8_t *sequence,
                                                const firmware_image_t *image,
                                                const verify_options_t *opts,
                                                bool *flash_mutated)
{
#ifdef DENEB_AVR_PROGRAM_STOCK
    /* This RAM build has no installed receipt. Normal programming only
     * refreshes an identified, matching application. A separately requested
     * restore must also work after interruption left a partial image. */
    if (!opts->recover) {
        verify_result_t before = verify_flash_pages(peer, sequence, image, 0);
        if (before != VERIFY_MATCH)
            return before;
    }
#else
    /*
     * Invalidate any deployed firmware SHA-256 receipt before the first flash
     * mutation so an interrupted write or different image cannot leave the
     * service or stock wrapper believing the previous image is still intact.
     */
    verify_result_t cache_result = invalidate_firmware_cache(peer, opts);
    if (cache_result != VERIFY_MATCH)
        return cache_result;
#endif

    /*
     * Program sequentially from page 0 through the highest populated page.
     * Sequential page programming keeps ATmega2560 STK500v2 bootloaders that
     * auto-erase on write aligned with the target page address while staying
     * strictly below the 8 KiB bootloader boundary (APPLICATION_BYTES = 0x3e000).
     */
    verify_result_t result = program_flash_pages(peer, sequence, image, 0,
                                                 last_page(image), flash_mutated);
    if (result != VERIFY_MATCH)
        return result;

#ifdef DENEB_AVR_PROGRAM_STOCK
    /* With the stock loader in emulation, a read immediately after the
     * final write ended in 0xff instead of STK_OK. Keep both locks and
     * start a fresh session without sending LEAVE or relaxing framing.
     * The owner must authorize both reset pulses before programming. */
    result = restart_session(peer, sequence);
    if (result != VERIFY_MATCH)
        return result;
#endif
    return verify_flash_pages(peer, sequence, image, 0);
}
#endif

#ifdef DENEB_CONTROLLER_REPAIR
/* One mark per write attempt, made before the attempt changes flash. They
 * bound the writes over any number of boots. Only a receipt removes them. */
static const char *const write_marks[WRITE_ATTEMPTS] = {
    ".motion-controller-write.1", ".motion-controller-write.2", ".motion-controller-write.3"
};

/* Marks are made in order, so the last one stands for all of them. */
static verify_result_t check_write_attempts(int dir)
{
    struct stat st;
    if (fstatat(dir, write_marks[WRITE_ATTEMPTS - 1], &st, AT_SYMLINK_NOFOLLOW) == 0)
        return VERIFY_ATTEMPTS;
    return errno == ENOENT ? VERIFY_MATCH : VERIFY_MARK;
}

static verify_result_t mark_write_attempt(int dir)
{
    for (int i = 0; i < WRITE_ATTEMPTS; ++i) {
        int fd = openat(dir, write_marks[i], O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0 && errno == EEXIST)
            continue;
        if (fd < 0)
            return VERIFY_MARK;
        bool saved = sync_fd(fd);
        if (close(fd) != 0)
            saved = false;
        if (saved && sync_fd(dir))
            return VERIFY_MATCH;
        /* Without a safe mark nothing is written, so this was no attempt. */
        (void)unlinkat(dir, write_marks[i], 0);
        return VERIFY_MARK;
    }
    return VERIFY_ATTEMPTS;
}

/* Last mark first: what a power cut leaves still counts from one. */
static void clear_write_marks(int dir)
{
    for (int i = WRITE_ATTEMPTS; i-- > 0;)
        (void)unlinkat(dir, write_marks[i], 0);
    (void)sync_fd(dir);
}

/* Other firmware is confirmed only by two complete readbacks, each in its
 * own session, that agree on every byte. Two that agree with the carried
 * firmware instead are a match, on twice the proof of the ordinary check. */
static verify_result_t confirm_mismatch(const peer_t *peer, uint8_t *sequence,
                                        const firmware_image_t *image)
{
    static uint8_t first[APPLICATION_BYTES];
    const uint32_t max_page = last_page(image);
    uint8_t reply[RESPONSE_BYTES + 1];
    bool differs = false;

    for (int pass = 0; pass < 2; ++pass) {
        verify_result_t result = pass == 0 ? VERIFY_MATCH : restart_session(peer, sequence);
        for (uint32_t page = 0; result == VERIFY_MATCH && page <= max_page;
             page += FLASH_PAGE_BYTES) {
            result = read_flash_page(peer, sequence, page, reply);
            if (result != VERIFY_MATCH)
                break;
            if (pass == 0)
                memcpy(first + page, reply + 2, FLASH_PAGE_BYTES);
            else if (memcmp(first + page, reply + 2, FLASH_PAGE_BYTES) != 0)
                return VERIFY_UNSTABLE;
            for (uint32_t i = 0; i < FLASH_PAGE_BYTES; ++i)
                differs |= reply[2 + i] != programmed_byte(image, page + i);
        }
        if (result != VERIFY_MATCH)
            return result;
    }
    return differs ? VERIFY_MISMATCH : VERIFY_MATCH;
}

/* Put the stop instruction in the first page. No other page may change
 * before a new session has read it back. */
static verify_result_t write_stop_page(const peer_t *peer, uint8_t *sequence,
                                       bool *flash_mutated)
{
    uint8_t stop[FLASH_PAGE_BYTES] = { 0xf8, 0x94, 0xff, 0xcf };  /* cli; rjmp to itself */
    memset(stop + 4, 0xff, sizeof(stop) - 4);
    uint8_t reply[RESPONSE_BYTES + 1];

    verify_result_t result = restart_session(peer, sequence);
    for (int i = 0; result == VERIFY_MATCH && i < STOP_PAGE_WRITES; ++i) {
        result = program_flash_page(peer, sequence, 0, stop, flash_mutated);
        if (result == VERIFY_MATCH)
            result = restart_session(peer, sequence);
        if (result == VERIFY_MATCH)
            result = read_flash_page(peer, sequence, 0, reply);
        if (result == VERIFY_MATCH && memcmp(reply + 2, stop, sizeof(stop)) == 0)
            return VERIFY_MATCH;
    }
    return result == VERIFY_MATCH ? VERIFY_STOP_PAGE : result;
}

/*
 * One attempt to write the carried application.
 *
 * The stock bootloader starts the application by itself, about a second
 * after the last command and at every power-on, and does not check that it
 * is complete. So the first page holds a stop instruction, itself read
 * back, before any other page changes and until all of them have been read
 * back. Whatever interrupts the write in between, the controller then stands
 * still with its outputs off. A match means nothing had to be written.
 */
static verify_result_t repair_application(const peer_t *peer, uint8_t *sequence,
                                          const firmware_image_t *image, int dir,
                                          bool *flash_mutated)
{
    verify_result_t result = confirm_mismatch(peer, sequence, image);
    if (result != VERIFY_MISMATCH)
        return result;
    /* Saving the mark can outlast the bootloader's wait. In reset the other
     * firmware cannot start meanwhile. */
    if (!write_reset_level('0'))
        return VERIFY_RESET;
    result = mark_write_attempt(dir);
    if (result != VERIFY_MATCH)
        return result;
    /* Each readback starts from a reset: the bootloader reports a stale
     * status when it is read after a write in the same session. */
    result = write_stop_page(peer, sequence, flash_mutated);
    if (result == VERIFY_MATCH)
        result = program_flash_pages(peer, sequence, image, FLASH_PAGE_BYTES,
                                     last_page(image), flash_mutated);
    if (result == VERIFY_MATCH)
        result = restart_session(peer, sequence);
    if (result == VERIFY_MATCH)
        result = verify_flash_pages(peer, sequence, image, FLASH_PAGE_BYTES);
    if (result == VERIFY_MATCH)
        result = program_flash_pages(peer, sequence, image, 0, 0, flash_mutated);
    if (result == VERIFY_MATCH)
        result = restart_session(peer, sequence);
    if (result == VERIFY_MATCH)
        result = verify_flash_pages(peer, sequence, image, 0);
    return result;
}
#endif

#endif

static verify_result_t run_controller(const peer_t *peer, const firmware_image_t *image,
                                      const verify_options_t *opts, bool *flash_mutated)
{
    uint8_t sequence = 1;
    bool use_session = opts->session || opts->write_flash || peer->is_tty;
    verify_result_t result = VERIFY_MATCH;
    /*
     * A RAM write session might start with an incomplete application, and an
     * interrupted repair can leave one for any later check. Never explicitly
     * launch it after a failed check or write. A read-only probe can leave
     * if the peer is still connected.
     */
#if defined(DENEB_CONTROLLER_REPAIR)
    const bool leave_after_failure = false;
#elif defined(DENEB_AVR_PROGRAM_STOCK)
    const bool leave_after_failure = !opts->write_flash;
#else
    const bool leave_after_failure = true;
#endif

    if (use_session) {
        result = sign_on(peer, &sequence);
        if (result != VERIFY_MATCH)
            return result;
        /* ENTER can take effect even when its reply is lost or corrupt.
         * Fall through to LEAVE without issuing any reads in that case. */
        uint8_t enter_sequence = sequence;
        result = enter_progmode(peer, &sequence);
        if (result == VERIFY_PROTOCOL && sequence == enter_sequence) {
            if (peer->is_tty)
                (void)ioctl(peer->fd, TCFLSH, TCIFLUSH);
            ++sequence;
        }
    }

    if (result == VERIFY_MATCH)
        result = verify_signature(peer, &sequence);
    if (result == VERIFY_MATCH) {
#ifdef DENEB_CONTROLLER_REPAIR
        result = opts->write_flash
            ? repair_application(peer, &sequence, image, opts->receipt_dir, flash_mutated)
            : verify_flash_pages(peer, &sequence, image, 0);
#elif defined(DENEB_AVR_VERIFY_INSTALLED)
        result = verify_flash_pages(peer, &sequence, image, 0);
#elif defined(DENEB_AVR_PROBE_ONLY)
        puts("ATmega2560 signature matched");
        fflush(stdout);
        result = verify_flash_sparse(peer, &sequence, image);
#else
        result = opts->write_flash
            ? program_and_verify_flash(peer, &sequence, image, opts, flash_mutated)
            : verify_flash_sparse(peer, &sequence, image);
#endif
    }

    if (use_session) {
        if (result == VERIFY_MATCH) {
            result = leave_progmode(peer, &sequence);
        } else if (leave_after_failure && !*flash_mutated &&
                   result != VERIFY_DISCONNECT &&
                   result != VERIFY_PEER) {
            if (result == VERIFY_TIMEOUT || result == VERIFY_TRUNCATED) {
                if (peer->is_tty)
                    (void)ioctl(peer->fd, TCFLSH, TCIFLUSH);
                ++sequence;
            }
            (void)leave_progmode(peer, &sequence);
        }
    }
    return result;
}

#endif

#ifdef DENEB_AVR_VERIFY_INSTALLED
/* First receipt only. An existing one requires operator review before
 * another reset. A staging file is not a receipt: it is what an interrupted
 * publication left, whatever it holds. Remove that name, never what a link
 * there points to, and compare the controller again. */
#define RECEIPT_STAGE "." DENEB_MOTION_FW_NAME ".new"
static verify_result_t receipt_directory(int *out)
{
    int dir = open(DENEB_MOTION_FW_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dir < 0)
        return VERIFY_CACHE;
    struct stat st;
    if (fstat(dir, &st) != 0 || st.st_uid != geteuid() || (st.st_mode & 0022)) {
        close(dir);
        return VERIFY_CACHE;
    }
    verify_result_t result = VERIFY_MATCH;
    if (fstatat(dir, DENEB_MOTION_FW_NAME, &st, AT_SYMLINK_NOFOLLOW) == 0)
        result = VERIFY_RECEIPT_EXISTS;
    else if (errno != ENOENT ||
             (unlinkat(dir, RECEIPT_STAGE, 0) != 0 && errno != ENOENT))
        result = VERIFY_CACHE;
    if (result != VERIFY_MATCH) {
        close(dir);
        return result;
    }
    *out = dir;
    return VERIFY_MATCH;
}

/* Serial locks exclude other verifiers. This catches an earlier replacement,
 * but the name check and rename or unlink are separate operations. We rely
 * on the trusted directory excluding other writers between those calls. */
static bool same_receipt_stage(int dir, const struct stat *created)
{
    struct stat staged;
    return fstatat(dir, RECEIPT_STAGE, &staged, AT_SYMLINK_NOFOLLOW) == 0 &&
           staged.st_nlink == 1 && staged.st_dev == created->st_dev &&
           staged.st_ino == created->st_ino;
}

static verify_result_t publish_receipt(int dir)
{
    static const char record[] = DENEB_MOTION_FW_SHA256 "\n";
    int fd = openat(dir, RECEIPT_STAGE, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0)
        return errno == EEXIST ? VERIFY_RECEIPT_EXISTS : VERIFY_CACHE;
    bool ready = write(fd, record, sizeof(record) - 1) == sizeof(record) - 1 && sync_fd(fd);
    struct stat created;
    bool identified = fstat(fd, &created) == 0 && created.st_nlink == 1;
    if (close(fd) != 0)
        ready = false;
    if (!identified)
        return VERIFY_STAGE_UNCONFIRMED;

    verify_result_t result = VERIFY_CACHE;
    if (ready) {
        if (!same_receipt_stage(dir, &created))
            return VERIFY_STAGE_UNCONFIRMED;
        if (renameat2(dir, RECEIPT_STAGE, dir, DENEB_MOTION_FW_NAME, RENAME_NOREPLACE) == 0)
            return sync_fd(dir) ? VERIFY_MATCH : VERIFY_UNCONFIRMED;
        if (errno == EEXIST)
            result = VERIFY_RECEIPT_EXISTS;
    }
    if (!same_receipt_stage(dir, &created) || unlinkat(dir, RECEIPT_STAGE, 0) != 0 || !sync_fd(dir))
        return VERIFY_STAGE_UNCONFIRMED;
    return result;
}
#endif

int main(int argc, char **argv)
{
    (void)signal(SIGPIPE, SIG_IGN);
#ifdef DENEB_AVR_INSPECT_ONLY
    if (argc != 2 || strcmp(argv[1], "--inspect") != 0) {
        fprintf(stderr, "Usage: %s --inspect 3<IMAGE.hex (inspection only)\n", argv[0]);
        return VERIFY_USAGE;
    }
#elif defined(DENEB_AVR_FIXED_SESSION)
    verify_options_t opts = {
        .inspect = argc == 2 && strcmp(argv[1], "--inspect") == 0,
        .baud = 250000,
        .baud_set = true,
        .reset = true,
    };
#ifdef DENEB_AVR_PROGRAM_STOCK
    opts.recover = argc == 2 && strcmp(argv[1], "--recover-stock") == 0;
    opts.write_flash = opts.recover || (argc == 2 && strcmp(argv[1], "--program-stock") == 0);
#endif
#ifdef DENEB_AVR_VERIFY_INSTALLED
#ifdef DENEB_CONTROLLER_REPAIR
    opts.write_flash = argc == 2 && strcmp(argv[1], "--repair-installed") == 0;
    static const char operations[] = "--inspect or --verify-installed or --repair-installed";
#else
    static const char operations[] = "--inspect or --verify-installed";
#endif
    if (!opts.inspect && !opts.write_flash &&
        (argc != 2 || strcmp(argv[1], "--verify-installed") != 0)) {
        fprintf(stderr, "Usage: %s %s\n", argv[0], operations);
        return VERIFY_USAGE;
    }
    if (!opts.inspect && !bound_to(IMAGE_FD, DENEB_AVR_IMAGE_PATH)) {
        fputs("Expected the installed controller image\n", stderr);
        return VERIFY_IMAGE;
    }
#else
    if (!opts.inspect && !opts.write_flash && (argc != 2 || strcmp(argv[1], "--probe") != 0)) {
#ifdef DENEB_AVR_PROGRAM_STOCK
        fprintf(stderr, "Usage: %s --inspect | --probe | --program-stock | --recover-stock\n", argv[0]);
#else
        fprintf(stderr, "Usage: %s --inspect or --probe (readback only)\n", argv[0]);
#endif
        return VERIFY_USAGE;
    }
#endif
#else
    verify_options_t opts = {0};
    if (!parse_options(argc, argv, &opts)) {
        print_usage(argv[0]);
        return VERIFY_USAGE;
    }
#endif

    firmware_image_t *image = calloc(1, sizeof(*image));
    if (!image) {
        perror("Allocating firmware image");
        return VERIFY_IMAGE;
    }
    FILE *hex = fdopen(IMAGE_FD, "rb");
    if (!hex) {
        fprintf(stderr, "Cannot open firmware image on file descriptor %d (use %d<IMAGE.hex)\n",
                IMAGE_FD, IMAGE_FD);
        free(image);
        return VERIFY_IMAGE;
    }
    bool valid = read_image(hex, image);
    fclose(hex);

    if (!valid) {
        free(image);
#ifdef DENEB_AVR_VERIFY_INSTALLED
        fputs("Expected the pinned stock HEX file\n", stderr);
#else
        fputs("Invalid Intel HEX application image\n", stderr);
#endif
        return VERIFY_IMAGE;
    }
#ifdef DENEB_AVR_PINNED
    if (!carried_application(image)) {
        free(image);
        fputs("Expected the pinned stock application\n", stderr);
        return VERIFY_IMAGE;
    }
    if (!opts.inspect && (!bound_to(STDIN_FILENO, DENEB_AVR_UART_PATH) ||
                          !bound_to(RESET_FD, DENEB_AVR_RESET_PATH))) {
        free(image);
        fputs("Expected controller UART and reset descriptors\n", stderr);
        return VERIFY_PEER;
    }
#endif
#ifndef DENEB_AVR_INSPECT_ONLY
    if (opts.inspect)
#endif
    {
        uint32_t bytes = 0;
        const uint32_t end = last_page(image) + FLASH_PAGE_BYTES;
        for (uint32_t address = 0; address < end; ++address)
            bytes += image_has_byte(image, address);
        free(image);
        printf("Offline HEX: %lu data bytes, %lu pages, exclusive end 0x%05lx\n",
               (unsigned long)bytes, (unsigned long)(end / FLASH_PAGE_BYTES),
               (unsigned long)end);
        return 0;
    }
#ifndef DENEB_AVR_INSPECT_ONLY
#ifdef DENEB_AVR_FIXED_SESSION
    /* Defer termination and job control for the entire UART session.
     * Release reset, finish readback and LEAVE, then restore the serial
     * settings and drop both locks before delivering pending signals. */
    sigset_t defer, original;
    sigemptyset(&defer);
    sigaddset(&defer, SIGHUP);
    sigaddset(&defer, SIGINT);
    sigaddset(&defer, SIGQUIT);
    sigaddset(&defer, SIGTERM);
    sigaddset(&defer, SIGTSTP);
    sigaddset(&defer, SIGTTIN);
    sigaddset(&defer, SIGTTOU);
    if (sigprocmask(SIG_BLOCK, &defer, &original) < 0) {
        free(image);
        return VERIFY_RESET;
    }
#endif
    peer_t peer = {0};
    verify_result_t result;
    bool flash_mutated = false;
#ifndef DENEB_AVR_FIXED_SESSION
    if (opts.cache_fd && !validate_cache_fd()) {
        result = VERIFY_CACHE;
    } else
#endif
    {
#ifdef DENEB_AVR_VERIFY_INSTALLED
        int dir = -1;
#endif
        result = open_peer(&peer, &opts);
        if (result == VERIFY_USAGE) {
#ifdef DENEB_AVR_FIXED_SESSION
            fputs("Probe requires a serial TTY on stdin\n", stderr);
#else
            fprintf(stderr, "Option --baud requires a serial TTY on stdin\n");
#endif
        }
#ifdef DENEB_AVR_VERIFY_INSTALLED
        if (result == VERIFY_MATCH)
            result = receipt_directory(&dir);
#endif
#ifdef DENEB_CONTROLLER_REPAIR
        opts.receipt_dir = dir;
        if (result == VERIFY_MATCH && opts.write_flash)
            result = check_write_attempts(dir);
#endif
        if (result == VERIFY_MATCH && opts.reset) {
            result = pulse_reset_gpio(&peer);
        }
        if (result == VERIFY_MATCH) {
            result = run_controller(&peer, image, &opts, &flash_mutated);
#ifdef DENEB_CONTROLLER_REPAIR
            /* The bootloader would start whatever the controller holds. Leave
             * it in reset instead: the line keeps its level after this
             * process, so nothing runs until a repair or the next start. */
            if (result != VERIFY_MATCH && !write_reset_level('0'))
                result = VERIFY_RESET;
#endif
        }
        /* Always release both locks. Preserve an earlier protocol failure
         * and never report success when UART cleanup failed. */
        if (!restore_peer(&peer) && result == VERIFY_MATCH)
            result = VERIFY_RESTORE;
#ifdef DENEB_AVR_VERIFY_INSTALLED
        /* Keep both UART locks until the verified result is published. */
        if (result == VERIFY_MATCH)
            result = publish_receipt(dir);
#ifdef DENEB_CONTROLLER_REPAIR
        if (result == VERIFY_MATCH) {
            clear_write_marks(dir);
            if (opts.write_flash && !flash_mutated)
                result = VERIFY_NOT_NEEDED;
        }
#endif
        if (dir >= 0)
            close(dir);
#endif
        unlock_peer(&peer);
    }
#ifdef DENEB_AVR_FIXED_SESSION
    (void)sigprocmask(SIG_SETMASK, &original, NULL);
#endif
    free(image);

    static const char *const errors[] = {
        [VERIFY_PEER] = "Controller peer I/O unavailable",
        [VERIFY_IDENTITY] = "Unexpected controller signature",
        [VERIFY_TIMEOUT] = "Controller reply timed out",
        [VERIFY_DISCONNECT] = "Controller disconnected",
        [VERIFY_TRUNCATED] = "Truncated controller reply",
        [VERIFY_PROTOCOL] = "Invalid STK500v2 controller reply",
        [VERIFY_BUSY] = "Controller serial device is busy",
        [VERIFY_RESET] = "Controller reset GPIO unavailable",
        [VERIFY_RESTORE] = "Controller UART settings restoration failed",
#ifdef DENEB_AVR_VERIFY_INSTALLED
        [VERIFY_CACHE] = "Cannot create first controller receipt",
        [VERIFY_RECEIPT_EXISTS] = "Controller receipt or staging file already exists",
        [VERIFY_UNCONFIRMED] = "Controller receipt published but directory sync failed",
        [VERIFY_STAGE_UNCONFIRMED] = "Controller receipt staging cleanup unconfirmed",
#endif
#ifdef DENEB_AVR_CAN_PROGRAM
        [VERIFY_PROGRAM] = "Controller flash programming failed",
#ifndef DENEB_AVR_PINNED
        [VERIFY_CACHE] = "Firmware cache receipt invalidation failed"
#endif
#endif
#ifdef DENEB_CONTROLLER_REPAIR
        [VERIFY_UNSTABLE] = "Controller readback is not repeatable",
        [VERIFY_ATTEMPTS] = "All controller write attempts are used up",
        [VERIFY_MARK] = "Cannot record the controller write attempt",
        [VERIFY_STOP_PAGE] = "Controller stop page does not read back",
        [VERIFY_NOT_NEEDED] = "Both confirming readbacks match the carried firmware",
#endif
    };
    if (result == VERIFY_MATCH) {
#ifdef DENEB_AVR_CAN_PROGRAM
        if (opts.write_flash)
            puts("ATmega2560 application image programmed and verified by readback");
        else
#endif
            puts("ATmega2560 application image bytes verified by readback");
    } else if (result != VERIFY_MISMATCH && result != VERIFY_USAGE) {
        fprintf(stderr, "%s\n", errors[result]);
    }
    return result;
#endif
}
