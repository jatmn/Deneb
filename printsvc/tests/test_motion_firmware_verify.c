/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "motion_firmware.h"
#include "sha256.h"
#include "serial_transport.h"

#undef NDEBUG
#include <asm/ioctls.h>
#include <asm/termbits.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char valid_image[] =
    ":020000040003F7\r\n"    /* Extended linear address 0x30000. */
    ":01DFFF0079A8\r\n"      /* Last comparable byte. */
    ":020000040002F8\n"
    ":0100010056a8\n"        /* An odd byte above 128 KiB. */
    ":020000020100FB\n"      /* Extended segment address 0x1000. */
    ":01002000558A\n"
    ":020000040000FA\n"
    ":0101000042BC\n"
    ":0101FF00F00F\n"        /* Last byte in the same page. */
    ":0200040000FFFB\n"      /* Explicit zero and 0xff. */
    ":01000100AA54\n"
    ":00000001FF";           /* EOF with no final newline. */

static const char compact_image[] =
    ":040000001122334452\n"  /* Page 0 bytes 0..3. */
    ":0202010055AAFC\n"      /* Page 2 bytes 0x201..0x202 (leaving page 1 as 0xff gap). */
    ":00000001FF\n";

typedef enum {
    PEER_UNUSED,
    PEER_MATCH,
    PEER_IDENTITY,
    PEER_TIMEOUT,
    PEER_DISCONNECT,
    PEER_TRUNCATED,
    PEER_CHECKSUM,
    PEER_MISMATCH
} peer_case_t;

typedef enum {
    SIM_SESSION_READ_OK,
    SIM_SESSION_BAD_SIGNON,
    SIM_SESSION_BAD_IDENTITY,
    SIM_SESSION_BAD_LEAVE,
    SIM_SESSION_READ_PROTOCOL_FAIL,
    SIM_WRITE_OK_FULL,
    SIM_WRITE_CARRIED,
    SIM_WRITE_OK_COMPACT,
    SIM_WRITE_BAD_IDENTITY,
    SIM_WRITE_PREWRITE_ADDR_FAIL,
    SIM_WRITE_CACHE_FAIL,
    SIM_WRITE_PROGRAM_FAIL,
    SIM_WRITE_READBACK_MISMATCH,
    SIM_WRITE_DISCONNECT_MIDWRITE,
    SIM_PTY_PROBE,
    SIM_PTY_PROBE_ENTER_LOST,
    SIM_PTY_PROBE_ENTER_CORRUPT,
    SIM_PTY_PROBE_BAD_TAIL,
    SIM_PTY_PROBE_BROKEN_PIPE,
    SIM_PTY_READ_RETRY_NOISE,
    SIM_PTY_WRITE_COMPACT,
    SIM_PTY_DISCONNECT,
    SIM_STOCK_REFRESH,
    SIM_STOCK_PRECHECK_TIMEOUT,
    SIM_STOCK_INTERRUPTION,
    SIM_STOCK_RECOVERY_INTERRUPTION,
    SIM_STOCK_MISMATCH,
    SIM_STOCK_BAD_IDENTITY,
    SIM_STOCK_SECOND_IDENTITY,
    SIM_STOCK_RECOVERY,
    SIM_STOCK_UART_FAILURE,
    SIM_STOCK_PADDING_BEFORE,
    SIM_STOCK_BAD_PADDING,
    SIM_INSTALLED_VERIFY,
    SIM_INSTALLED_BAD_PADDING,
    SIM_INSTALLED_BAD_IDENTITY,
    SIM_INSTALLED_BAD_LEAVE,
    SIM_INSTALLED_UART_FAILURE,
    SIM_INSTALLED_RACE,
    SIM_INSTALLED_STAGE_RACE,
    SIM_INSTALLED_PREFLIGHT,
    SIM_INSTALLED_FOREIGN_DIR,
    SIM_REPAIR
} sim_mode_t;

static int64_t monotonic_ms(void)
{
    struct timespec now;
    assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int64_t realtime_ms(void)
{
    struct timespec now;
    assert(clock_gettime(CLOCK_REALTIME, &now) == 0);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* Stands in for the reset GPIO. The kernel records when the tool writes a
 * level, so a loaded machine that reads it late still sees the real pulse. */
static void open_reset_line(int line[2])
{
    const int on = 1;
    assert(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, line) == 0);
    assert(setsockopt(line[0], SOL_SOCKET, SO_TIMESTAMPNS, &on, sizeof(on)) == 0);
}

/* The time at which the tool wrote this level, on the clock of realtime_ms(). */
static int64_t read_reset_level(int fd, char expected)
{
    char level;
    union {
        struct cmsghdr align;
        char bytes[CMSG_SPACE(sizeof(struct timespec))];
    } control;
    struct iovec data = { .iov_base = &level, .iov_len = 1 };
    struct msghdr message = { .msg_iov = &data, .msg_iovlen = 1,
        .msg_control = &control, .msg_controllen = sizeof(control) };
    ssize_t n;
    do
        n = recvmsg(fd, &message, 0);
    while (n < 0 && errno == EINTR);
    /* Exactly one byte, as the GPIO expects. */
    assert(n == 1 && !(message.msg_flags & MSG_TRUNC) && level == expected);
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    assert(header && header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_TIMESTAMPNS);
    struct timespec stamp;
    memcpy(&stamp, CMSG_DATA(header), sizeof(stamp));
    return (int64_t)stamp.tv_sec * 1000 + stamp.tv_nsec / 1000000;
}

static uint8_t checksum(const uint8_t *bytes, size_t len)
{
    uint8_t result = 0;
    for (size_t i = 0; i < len; ++i)
        result ^= bytes[i];
    return result;
}

static void read_exact(int fd, uint8_t *buf, size_t len)
{
    size_t pos = 0;
    while (pos < len) {
        ssize_t n = read(fd, buf + pos, len - pos);
        if (n < 0 && errno == EINTR)
            continue;
        assert(n > 0);
        pos += (size_t)n;
    }
}

static void write_exact(int fd, const uint8_t *buf, size_t len)
{
    size_t pos = 0;
    while (pos < len) {
        ssize_t n = write(fd, buf + pos, len - pos);
        if (n < 0 && errno == EINTR)
            continue;
        assert(n > 0);
        pos += (size_t)n;
    }
}

static void read_request_frame(int fd, uint8_t *seq_out, uint8_t *body_out, size_t *len_out)
{
    uint8_t hdr[5];
    read_exact(fd, hdr, sizeof(hdr));
    assert(hdr[0] == 0x1b && hdr[4] == 0x0e);
    size_t len = ((size_t)hdr[2] << 8) | hdr[3];
    assert(len >= 1 && len <= 10 + 256);
    uint8_t tail[10 + 256 + 1];
    read_exact(fd, tail, len + 1);
    assert((checksum(hdr, sizeof(hdr)) ^ checksum(tail, len + 1)) == 0);
    *seq_out = hdr[1];
    memcpy(body_out, tail, len);
    *len_out = len;
}

static void expect_request(int fd, uint8_t sequence, const uint8_t *payload, size_t len)
{
    uint8_t got_seq = 0;
    uint8_t body[10 + 256];
    size_t got_len = 0;
    read_request_frame(fd, &got_seq, body, &got_len);
    assert(got_seq == sequence);
    assert(got_len == len);
    assert(memcmp(body, payload, len) == 0);
}

static void reply(int fd, uint8_t sequence, const uint8_t *data, size_t len,
                  peer_case_t scenario)
{
    uint8_t frame[6 + 256 + 3] = {
        0x1b, sequence, (uint8_t)(len >> 8), (uint8_t)len, 0x0e
    };
    assert(len + 6 <= sizeof(frame));
    memcpy(frame + 5, data, len);
    frame[5 + len] = checksum(frame, 5 + len);
    if (scenario == PEER_CHECKSUM)
        frame[5 + len] ^= 1;
    size_t send_size = scenario == PEER_TRUNCATED ? 6 : 6 + len;
    write_exact(fd, frame, send_size);
}

static void expect_page_reply(int fd, uint8_t sequence, uint32_t word,
                              const uint8_t *payload, size_t count, bool slow_reply,
                              uint8_t trailing_status)
{
    assert(count == 256 && word % 128 == 0 && word < 0x1f000);
    const uint8_t address[] = { 0x06, 0x80, (uint8_t)(word >> 16),
                                (uint8_t)(word >> 8), (uint8_t)word };
    expect_request(fd, sequence, address, sizeof(address));
    reply(fd, sequence, (uint8_t[]){ 0x06, 0 }, 2, PEER_MATCH);

    const uint8_t read_flash[] = { 0x14, (uint8_t)(count >> 8), (uint8_t)count, 0x20 };
    expect_request(fd, (uint8_t)(sequence + 1), read_flash, sizeof(read_flash));
    if (slow_reply) {
        /* AVR068 allows five seconds for flash, longer than other replies. */
        const struct timespec delay = { .tv_sec = 1, .tv_nsec = 500000000 };
        assert(nanosleep(&delay, NULL) == 0);
    }
    uint8_t response[256 + 3] = { 0x14, 0 };
    assert(count <= 256);
    memcpy(response + 2, payload, count);
    response[2 + count] = trailing_status;
    reply(fd, (uint8_t)(sequence + 1), response, count + 3, PEER_MATCH);
}

static void expect_flash_read(int fd, uint8_t sequence, uint32_t word,
                              const uint8_t *payload, size_t count, bool slow_reply)
{
    expect_page_reply(fd, sequence, word, payload, count, slow_reply, 0);
}

static void simulate_controller(int fd, peer_case_t scenario)
{
    if (scenario == PEER_UNUSED)
        return;
    const uint8_t identity[] = { 0x1e, 0x98, 0x01 };
    for (uint8_t index = 0; index < sizeof(identity); ++index) {
        uint8_t sequence = index + 1;
        expect_request(fd, sequence, (uint8_t[]){ 0x1b, 4, 0x30, 0, index, 0 }, 6);
        if (scenario == PEER_TIMEOUT)
            return;
        if (scenario != PEER_DISCONNECT) {
            uint8_t value = scenario == PEER_IDENTITY ? 0xff : identity[index];
            reply(fd, sequence, (uint8_t[]){ 0x1b, 0, value, 0 }, 4, scenario);
        }
        if (scenario == PEER_DISCONNECT || scenario == PEER_TRUNCATED)
            assert(shutdown(fd, SHUT_WR) == 0);
        if (scenario != PEER_MATCH && scenario != PEER_MISMATCH)
            return;
    }

    /* Include arbitrary bytes outside the records in the returned pages. */
    uint8_t low[256] = { 0x95, 0xaa, 0x11, 0x22, 0x00, 0xff };
    expect_flash_read(fd, 4, 0, low, sizeof(low), scenario == PEER_MATCH);
    uint8_t page[256] = { [0] = 0x42, [255] = 0xf0 };
    expect_flash_read(fd, 6, 0x0080, page, sizeof(page), false);
    expect_flash_read(fd, 8, 0x0800, (uint8_t[256]){ [32] = 0x55, 0x31 }, 256, false);
    expect_flash_read(fd, 10, 0x10000, (uint8_t[256]){ 0x81, 0x56 }, 256, false);
    uint8_t last_byte = scenario == PEER_MISMATCH ? 0x7a : 0x79;
    expect_flash_read(fd, 12, 0x1ef80, (uint8_t[256]){ [254] = 0x0c, last_byte }, 256, false);
}

static void expect_sign_on(int fd, uint8_t *seq, const char *sig, bool with_noise)
{
    expect_request(fd, *seq, (uint8_t[]){ 0x01 }, 1);
    if (with_noise) {
        const uint8_t noise[] = { 0x00, 0xfe, '\n' };
        write_exact(fd, noise, sizeof(noise));
    }
    size_t sig_len = strlen(sig);
    uint8_t resp[3 + 32];
    resp[0] = 0x01;
    resp[1] = 0x00;
    resp[2] = (uint8_t)sig_len;
    memcpy(resp + 3, sig, sig_len);
    reply(fd, *seq, resp, 3 + sig_len, PEER_MATCH);
    ++*seq;
}

static void expect_enter_request(int fd, uint8_t seq)
{
    const uint8_t req[] = { 0x10, 200, 100, 25, 32, 0, 0x53, 3, 0xac, 0x53, 0x00, 0x00 };
    expect_request(fd, seq, req, sizeof(req));
}

static void expect_enter_progmode(int fd, uint8_t *seq)
{
    expect_enter_request(fd, *seq);
    reply(fd, *seq, (uint8_t[]){ 0x10, 0x00 }, 2, PEER_MATCH);
    ++*seq;
}

static void expect_leave_progmode(int fd, uint8_t *seq, uint8_t status)
{
    const uint8_t req[] = { 0x11, 1, 1 };
    expect_request(fd, *seq, req, sizeof(req));
    reply(fd, *seq, (uint8_t[]){ 0x11, status }, 2, PEER_MATCH);
    ++*seq;
}

static void expect_signature_reads(int fd, uint8_t *seq, bool bad_identity)
{
    const uint8_t identity[] = { 0x1e, 0x98, 0x01 };
    for (uint8_t i = 0; i < sizeof(identity); ++i) {
        expect_request(fd, *seq, (uint8_t[]){ 0x1b, 4, 0x30, 0, i, 0 }, 6);
        uint8_t val = (bad_identity && i == 1) ? 0x97 : identity[i];
        reply(fd, *seq, (uint8_t[]){ 0x1b, 0x00, val, 0x00 }, 4, PEER_MATCH);
        ++*seq;
        if (bad_identity && i == 1)
            return;
    }
}

static void assert_receipt_invalidated(const char *image_path, const char *cache_path)
{
    if (!cache_path)
        return;
    char hash[65];
    assert(deneb_motion_firmware_check_cache(image_path, cache_path, hash) ==
           DENEB_MOTION_FW_PROGRAM_REQUIRED);
    struct stat st;
    if (stat(cache_path, &st) == 0)
        assert(st.st_size == 0);
    else
        assert(errno == ENOENT);
}

static uint8_t flash[0x3e000];

enum {
    REPAIR_PAGES = 281,
    REPAIR_BYTES = REPAIR_PAGES * 256,
    POWER_CUT = 128 + SIGKILL
};

/* The faults of one repair run, and what the controller saw of it.
 * A count of n means the n-th command of that kind. */
typedef struct {
    int cut_program;    /* Power goes with the page half written. */
    int cut_read;
    int cut_leave;
    int fail_program;   /* The bootloader reports an error. */
    int silent_session; /* No reply to ENTER after the n-th reset. */
    int changed_read;   /* One bit reads differently. */
    int other_chip;     /* Another signature after the n-th reset. */
    int stuck_program;  /* One bit does not take, */
    int stuck_writes;   /* in this many writes in a row (0 means 1). */
} repair_faults_t;

static struct {
    repair_faults_t fault;
    pid_t verifier;
    const char *mark;   /* Must be there before the first write. */
    const uint8_t *carried;
    int resets, programs, reads, leaves;
    bool held;          /* In reset, also after the verifier has exited. */
    int64_t longest_hold;
} repair;

static bool repair_cut(int command, int count)
{
    if (command != count)
        return false;
    assert(kill(repair.verifier, SIGKILL) == 0);
    return true;
}

/* Answer a repair like the stock bootloader, on flash that keeps its
 * content between runs, until the verifier exits or the power is cut. */
static void simulate_repair(int fd, int reset_fd)
{
    uint8_t stop[256] = { 0xf8, 0x94, 0xff, 0xcf };  /* cli; rjmp to itself */
    memset(stop + 4, 0xff, sizeof(stop) - 4);
    uint32_t address = UINT32_MAX;
    bool written = false;
    bool stopped = false;   /* The stop page was read back, in a new session. */
    int identity = 0;
    int pages = 0;      /* Pages 1 and up written. */
    int verified = 0;   /* Pages 1 and up read back since the last write. */
    int64_t held_since = 0;
    for (;;) {
        struct pollfd peers[] = { { .fd = reset_fd, .events = POLLIN },
                                  { .fd = fd, .events = POLLIN } };
        assert(poll(peers, 2, 10000) > 0);
        if (peers[0].revents) {
            uint8_t level;
            ssize_t n = read(reset_fd, &level, 1);
            assert(n >= 0);
            if (n == 0)
                return;     /* The verifier has exited. */
            if (level == '1') {
                /* Until the release nothing runs, however long it takes. */
                if (!repair.held)
                    held_since = monotonic_ms();
                repair.held = true;
                continue;
            }
            assert(level == '0' && repair.held);
            repair.held = false;
            if (monotonic_ms() - held_since > repair.longest_hold)
                repair.longest_hold = monotonic_ms() - held_since;
            ++repair.resets;
            address = UINT32_MAX;
            written = false;
            identity = 0;
            continue;
        }

        uint8_t seq, body[10 + 256];
        size_t len;
        read_request_frame(fd, &seq, body, &len);
        assert(repair.resets > 0 && !repair.held);
        uint8_t answer[256 + 3] = { body[0], 0 };
        size_t answer_len = 2;
        switch (body[0]) {
        case 0x01:
            answer[2] = 8;
            memcpy(answer + 3, "AVRISP_2", 8);
            answer_len = 11;
            break;
        case 0x10:
            if (repair.fault.silent_session == repair.resets)
                continue;
            break;
        case 0x1b: {
            const uint8_t bytes[] = { 0x1e, 0x98, 0x01 };
            assert(body[4] == identity && identity < 3);
            answer[2] = bytes[identity++];
            if (repair.fault.other_chip == repair.resets && identity == 2)
                answer[2] = 0x97;
            answer_len = 4;
            break;
        }
        case 0x06:
            assert(len == 5 && body[1] == 0x80 && identity == 3);
            address = (((uint32_t)body[2] << 16) | ((uint32_t)body[3] << 8) | body[4]) * 2;
            assert(address % 256 == 0 && address < REPAIR_BYTES);
            break;
        case 0x14:
            assert(len == 4 && body[1] == 1 && body[2] == 0 && address < REPAIR_BYTES);
            if (repair_cut(++repair.reads, repair.fault.cut_read))
                return;
            memcpy(answer + 2, flash + address, 256);
            if (repair.reads == repair.fault.changed_read)
                answer[2] ^= 1;
            /* After a write in the same session the stock bootloader ends
             * a read with a leftover byte instead of its status. */
            answer[2 + 256] = written ? 0xff : 0;
            answer_len = 256 + 3;
            if (address == 0)
                stopped = !written && memcmp(flash, stop, sizeof(stop)) == 0;
            verified = address == 0 ? 0 : verified + 1;
            address = UINT32_MAX;
            break;
        case 0x13:
            assert(len == 10 + 256 && body[1] == 1 && body[2] == 0 && address < REPAIR_BYTES);
            assert(access(repair.mark, F_OK) == 0);
            ++repair.programs;
            /* The controller stands still until everything else is in. */
            if (address != 0) {
                assert(stopped && memcmp(flash, stop, sizeof(stop)) == 0);
                assert(address == (uint32_t)++pages * 256);
            } else if (memcmp(body + 10, stop, sizeof(stop)) == 0) {
                assert(pages == 0);
                stopped = false;
            } else {
                assert(pages == REPAIR_PAGES - 1 && verified == REPAIR_PAGES - 1);
                assert(memcmp(flash + 256, repair.carried + 256, REPAIR_BYTES - 256) == 0);
            }
            memset(flash + address, 0xff, 256);
            memcpy(flash + address, body + 10, 128);
            if (repair_cut(repair.programs, repair.fault.cut_program))
                return;
            memcpy(flash + address, body + 10, 256);
            if (repair.fault.stuck_program && repair.programs >= repair.fault.stuck_program &&
                repair.programs <= repair.fault.stuck_program +
                                   (repair.fault.stuck_writes ? repair.fault.stuck_writes - 1 : 0))
                flash[address] ^= 1;
            if (repair.programs == repair.fault.fail_program)
                answer[1] = 0xc0;
            written = true;
            verified = 0;
            address = UINT32_MAX;
            break;
        case 0x11:
            if (repair_cut(++repair.leaves, repair.fault.cut_leave))
                return;
            /* Only a complete application is ever started on purpose. */
            assert(memcmp(flash, repair.carried, REPAIR_BYTES) == 0);
            break;
        default:
            assert(!"unexpected bootloader command");
        }
        reply(fd, seq, answer, answer_len, PEER_MATCH);
    }
}

static void simulate_bootloader(int fd, sim_mode_t mode, int reset_read_fd,
                                const char *image_path, const char *cache_path)
{
    if (mode == SIM_REPAIR) {
        simulate_repair(fd, reset_read_fd);
        return;
    }
    /* Preserve the flash seeded by SIM_WRITE_CARRIED across RAM sessions. */
    const bool stock = mode >= SIM_STOCK_REFRESH;
    if (!stock)
        memset(flash, 0xaa, sizeof(flash));
    else if (mode == SIM_STOCK_REFRESH)
        memset(flash + 71816, 0, 120);  /* Observed stock tail for the first refresh. */
    uint8_t seq = 1;

    const bool failed_entry = mode == SIM_PTY_PROBE_ENTER_LOST ||
                              mode == SIM_PTY_PROBE_ENTER_CORRUPT;
    const bool probe = mode == SIM_PTY_PROBE || failed_entry ||
                       mode == SIM_PTY_PROBE_BROKEN_PIPE || mode == SIM_PTY_PROBE_BAD_TAIL;
    if (probe || stock)
        assert(reset_read_fd >= 0);
    int64_t reset_released_ms = -1;
    if (reset_read_fd >= 0) {
        const bool high = probe || stock;
        int64_t t0 = read_reset_level(reset_read_fd, high ? '1' : '0');
        int64_t t1 = read_reset_level(reset_read_fd, high ? '0' : '1');
        /* 20 ms pulse with allowance for scheduling on a shared runner. */
        assert(t1 - t0 >= 15 && t1 - t0 <= 1000);
        reset_released_ms = t1;
    }

    if (mode == SIM_PTY_READ_RETRY_NOISE || probe) {
        /*
         * Verify the 150 ms settle wait after reset, then exercise both
         * timeout retry (attempt 1 dropped) and stale-sequence protocol retry
         * (attempt 2 answered with wrong seq), before succeeding with leading
         * UART noise on attempt 3.
         */
        expect_request(fd, 1, (uint8_t[]){ 0x01 }, 1);
        if (reset_released_ms >= 0)
            assert(realtime_ms() - reset_released_ms >= 135);
        struct termios2 tio;
        assert(ioctl(fd, TCGETS2, &tio) == 0);
        unsigned int baud = probe ? 250000 : 115200;
        assert(tio.c_ispeed == baud && tio.c_ospeed == baud);
        expect_request(fd, 2, (uint8_t[]){ 0x01 }, 1);
        reply(fd, 99, (uint8_t[]){ 0x01, 0x00, 8, 'S', 'T', 'K', '5', '0', '0', '_', '2' },
              11, PEER_MATCH);
        seq = 3;
        expect_sign_on(fd, &seq, "STK500_2", true);
        if (failed_entry) {
            expect_enter_request(fd, seq);
            if (mode == SIM_PTY_PROBE_ENTER_CORRUPT)
                reply(fd, seq, (uint8_t[]){ 0x10, 0x00 }, 2, PEER_CHECKSUM);
            ++seq;
            expect_leave_progmode(fd, &seq, 0x00);
            return;
        }
        expect_enter_progmode(fd, &seq);
        expect_signature_reads(fd, &seq, false);
        uint8_t p0[256] = { 0x11, 0x22, 0x33, 0x44 };
        expect_flash_read(fd, seq, 0, p0, sizeof(p0), false);
        seq = (uint8_t)(seq + 2);
        uint8_t p2[256] = { 0xee, 0x55, 0xaa, 0xdd, [255] = 0xfe };
        expect_page_reply(fd, seq, 0x0100, p2, sizeof(p2), false,
                          mode == SIM_PTY_PROBE_BAD_TAIL ? 0x20 : 0);
        seq = (uint8_t)(seq + 2);
        expect_leave_progmode(fd, &seq, 0x00);
        return;
    }

    if (mode == SIM_PTY_DISCONNECT) {
        expect_request(fd, 1, (uint8_t[]){ 0x01 }, 1);
        return;
    }

    if (mode == SIM_SESSION_BAD_SIGNON) {
        expect_request(fd, 1, (uint8_t[]){ 0x01 }, 1);
        /* Claim 8-byte signature but only supply 4 bytes in frame. */
        reply(fd, 1, (uint8_t[]){ 0x01, 0x00, 8, 'B', 'A', 'D', '!' }, 7, PEER_MATCH);
        return;
    }

    expect_sign_on(fd, &seq, "AVRISP_2", false);
    if (stock) {
        struct termios2 tio;
        assert(realtime_ms() - reset_released_ms >= 135);
        assert(ioctl(fd, TCGETS2, &tio) == 0);
        assert(tio.c_ispeed == 250000 && tio.c_ospeed == 250000);
    }
    expect_enter_progmode(fd, &seq);

    if (mode == SIM_STOCK_BAD_IDENTITY) {
        expect_signature_reads(fd, &seq, true);
        return;
    }
    if (mode == SIM_SESSION_BAD_IDENTITY || mode == SIM_WRITE_BAD_IDENTITY ||
        mode == SIM_INSTALLED_BAD_IDENTITY) {
        expect_signature_reads(fd, &seq, true);
        expect_leave_progmode(fd, &seq, 0x00);
        return;
    }

    expect_signature_reads(fd, &seq, false);

    if (mode >= SIM_INSTALLED_VERIFY) {
        /* Model the installed application's final page for each readback. */
        memset(flash + 71816, mode == SIM_INSTALLED_BAD_PADDING ? 0xff : 0, 120);
        for (uint32_t page = 0; page < 281; ++page) {
            expect_flash_read(fd, seq, page * 128, flash + page * 256, 256, false);
            seq = (uint8_t)(seq + 2);
        }
        if (mode == SIM_INSTALLED_RACE || mode == SIM_INSTALLED_STAGE_RACE) {
            /* Install a competing entry before the verifier can publish. */
            int dir = open(cache_path, O_RDONLY | O_DIRECTORY);
            assert(dir >= 0);
            const char *name = mode == SIM_INSTALLED_RACE ?
                "receipt-dir/motion-controller-firmware.sha256" :
                "receipt-dir/.motion-controller-firmware.sha256.new";
            assert(symlinkat("other", dir, name) == 0);
            assert(close(dir) == 0);
        }
        expect_leave_progmode(fd, &seq, mode == SIM_INSTALLED_BAD_LEAVE ? 0xc0 : 0x00);
        return;
    }

    if (mode == SIM_WRITE_CACHE_FAIL) {
        expect_leave_progmode(fd, &seq, 0x00);
        return;
    }

    if (mode == SIM_SESSION_READ_PROTOCOL_FAIL || mode == SIM_WRITE_PREWRITE_ADDR_FAIL) {
        const uint8_t load_addr[] = { 0x06, 0x80, 0x00, 0x00, 0x00 };
        expect_request(fd, seq, load_addr, sizeof(load_addr));
        reply(fd, seq, (uint8_t[]){ 0x06, 0xc0 }, 2, PEER_MATCH);
        ++seq;
        /* Flash was never mutated, so verifier must leave progmode cleanly. */
        expect_leave_progmode(fd, &seq, 0x00);
        return;
    }

    if (mode == SIM_SESSION_READ_OK || mode == SIM_SESSION_BAD_LEAVE) {
        uint8_t p0[256] = { 0x11, 0x22, 0x33, 0x44 };
        expect_flash_read(fd, seq, 0, p0, sizeof(p0), false);
        seq = (uint8_t)(seq + 2);
        uint8_t p2[256] = { 0xee, 0x55, 0xaa, 0xdd };
        expect_flash_read(fd, seq, 0x0100, p2, sizeof(p2), false);
        seq = (uint8_t)(seq + 2);
        expect_leave_progmode(fd, &seq, mode == SIM_SESSION_BAD_LEAVE ? 0xc0 : 0x00);
        return;
    }

    /* Programming modes: verify sequential page writes from 0 through max_page. */
    uint32_t expected_pages = (mode == SIM_WRITE_OK_FULL) ? (0x3e000u / 256u) : 3u;
    if (mode == SIM_WRITE_CARRIED || stock)
        expected_pages = 281;
    if (mode == SIM_STOCK_PRECHECK_TIMEOUT) {
        expect_request(fd, seq, (uint8_t[]){ 0x06, 0x80, 0, 0, 0 }, 5);
        reply(fd, seq, (uint8_t[]){ 0x06, 0 }, 2, PEER_MATCH);
        expect_request(fd, (uint8_t)(seq + 1), (uint8_t[]){ 0x14, 1, 0, 0x20 }, 4);
        return;
    }
    if (mode == SIM_STOCK_REFRESH || mode == SIM_STOCK_INTERRUPTION ||
        mode == SIM_STOCK_MISMATCH || mode == SIM_STOCK_PADDING_BEFORE) {
        for (uint32_t page = 0; page < expected_pages; ++page) {
            expect_flash_read(fd, seq, page * 128, flash + page * 256, 256, false);
            seq = (uint8_t)(seq + 2);
            if ((mode == SIM_STOCK_MISMATCH && page == 140) ||
                (mode == SIM_STOCK_PADDING_BEFORE && page == 280))
                return;
        }
    }
    uint32_t current_byte_addr = 0;

    for (uint32_t page = 0; page < expected_pages; ++page) {
        uint32_t byte_addr = page * 256u;
        uint32_t word = byte_addr / 2u;
        const uint8_t load_addr[] = {
            0x06, 0x80, (uint8_t)(word >> 16), (uint8_t)(word >> 8), (uint8_t)word
        };
        expect_request(fd, seq, load_addr, sizeof(load_addr));
        reply(fd, seq, (uint8_t[]){ 0x06, 0x00 }, 2, PEER_MATCH);
        ++seq;
        current_byte_addr = byte_addr;

        uint8_t got_seq = 0;
        uint8_t body[10 + 256];
        size_t got_len = 0;
        read_request_frame(fd, &got_seq, body, &got_len);
        assert(got_seq == seq);
        assert(got_len == 10 + 256);
        assert(body[0] == 0x13 && body[1] == 0x01 && body[2] == 0x00);
        assert(body[3] == 0xc1 && body[5] == 0x40 && body[6] == 0x4c && body[7] == 0x20);
        assert(current_byte_addr + 256u <= sizeof(flash));
        if (page == 0 && !stock) {
            /* Receipt must already be invalidated BEFORE page 0 is committed/acked. */
            assert_receipt_invalidated(image_path, cache_path);
        }

        if (mode == SIM_WRITE_PROGRAM_FAIL && page == 1) {
            reply(fd, seq, (uint8_t[]){ 0x13, 0xc0 }, 2, PEER_MATCH);
            /* Must NOT send CMD_LEAVE_PROGMODE_ISP after flash mutation failed. */
            return;
        }
        if (mode == SIM_WRITE_DISCONNECT_MIDWRITE && page == 1) {
            assert(shutdown(fd, SHUT_WR) == 0);
            return;
        }

        if (mode == SIM_STOCK_INTERRUPTION && page == 140) {
            /* Power loss after erase, before the first word was restored. */
            memset(flash + current_byte_addr, 0xff, 256);
            return;
        }
        if (mode == SIM_STOCK_RECOVERY_INTERRUPTION && page == 80) {
            /* Lose the reply with a half-restored page and page 140 still blank. */
            memset(flash + current_byte_addr, 0xff, 256);
            memcpy(flash + current_byte_addr, body + 10, 128);
            return;
        }
        memcpy(flash + current_byte_addr, body + 10, 256);
        reply(fd, seq, (uint8_t[]){ 0x13, 0x00 }, 2, PEER_MATCH);
        ++seq;
    }

    /* Validate the programmed flash image contents before readback. */
    if (mode == SIM_WRITE_CARRIED || stock) {
        /* Independent reference from GNU objcopy -I ihex -O binary. */
        deneb_sha256_t sha;
        uint8_t digest[32];
        char hex[65];
        deneb_sha256_init(&sha);
        deneb_sha256_update(&sha, flash, 71816);
        deneb_sha256_final(&sha, digest);
        deneb_sha256_hex(digest, hex);
        assert(!strcmp(hex, "76f7ae033620434e99989a02cf73962fa08104a31404522115e60c1131aa6e82"));
        for (size_t i = 71816; i < expected_pages * 256; ++i)
            assert(flash[i] == (stock ? 0x00 : 0xff));
        assert(flash[expected_pages * 256] == 0xaa);
    } else if (mode == SIM_WRITE_OK_FULL) {
        assert(flash[0x00000] == 0xff);
        assert(flash[0x00001] == 0xaa);
        assert(flash[0x00004] == 0x00);
        assert(flash[0x00005] == 0xff);
        assert(flash[0x00100] == 0x42);
        assert(flash[0x001ff] == 0xf0);
        assert(flash[0x01020] == 0x55);
        assert(flash[0x20001] == 0x56);
        assert(flash[0x3dfff] == 0x79);
    } else {
        assert(flash[0] == 0x11 && flash[1] == 0x22 && flash[2] == 0x33 && flash[3] == 0x44);
        assert(flash[4] == 0xff);
        for (size_t i = 0x100; i < 0x200; ++i)
            assert(flash[i] == 0xff);
        assert(flash[0x200] == 0xff && flash[0x201] == 0x55 && flash[0x202] == 0xaa);
    }

    if (mode == SIM_WRITE_READBACK_MISMATCH)
        flash[0x202] ^= 0x01;

    if (stock) {
        /* No LEAVE between writing and the independent readback session. */
        int64_t high = read_reset_level(reset_read_fd, '1');
        int64_t released = read_reset_level(reset_read_fd, '0');
        assert(released - high >= 15 && released - high <= 1000);
        seq = 1;
        expect_sign_on(fd, &seq, "AVRISP_2", false);
        assert(realtime_ms() - released >= 135);
        expect_enter_progmode(fd, &seq);
        expect_signature_reads(fd, &seq, mode == SIM_STOCK_SECOND_IDENTITY);
        if (mode == SIM_STOCK_SECOND_IDENTITY)
            return;
        if (mode == SIM_STOCK_BAD_PADDING)
            flash[71816] ^= 1;
    }

    /* Serve mandatory post-write readback verification. */
    for (uint32_t page = 0; page < expected_pages; ++page) {
        uint32_t byte_addr = page * 256u;
        uint32_t word = byte_addr / 2u;
        expect_flash_read(fd, seq, word, flash + byte_addr, 256, false);
        seq = (uint8_t)(seq + 2);
        if ((mode == SIM_WRITE_READBACK_MISMATCH && page == 2) ||
            (mode == SIM_STOCK_BAD_PADDING && page == 280)) {
            /* Must NOT send CMD_LEAVE_PROGMODE_ISP after post-write readback failed. */
            return;
        }
    }

    expect_leave_progmode(fd, &seq, 0x00);
}

static void collect_child(pid_t child, int output_fd, const char *expected, int exit_code,
                          bool exact_match)
{
    char diagnostic[512];
    size_t got = 0;
    while (got < sizeof(diagnostic) - 1) {
        ssize_t n = read(output_fd, diagnostic + got, sizeof(diagnostic) - 1 - got);
        if (n < 0 && errno == EINTR)
            continue;
        assert(n >= 0);
        if (n == 0)
            break;
        got += (size_t)n;
    }
    diagnostic[got] = '\0';
    assert(close(output_fd) == 0);

    int status = 0;
    assert(waitpid(child, &status, 0) == child);
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    bool ok = exact_match ? (strcmp(diagnostic, expected) == 0)
                          : (strstr(diagnostic, expected) != NULL);
    if (!ok || code != exit_code) {
        fprintf(stderr, "Wanted exit %d and %sGot exit %d and %s",
                exit_code, expected, code, diagnostic);
        abort();
    }
}

static void run_socket_case_ex(const char *binary, const char *const *extra_args,
                               const char *image_path, int reset_mode,
                               const char *cache_path, int cache_mode,
                               peer_case_t legacy_scenario, bool use_sim, sim_mode_t sim_mode,
                               const char *expected, int exit_code, bool exact_match)
{
    const int image_input = 3;
    const int reset_input = 4;
    const int cache_input = 5;
    int peer[2];
    int output[2];
    int reset_pipe[2] = { -1, -1 };
    int cache_pipe[2] = { -1, -1 };
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, peer) == 0);
    assert(pipe(output) == 0);
    if (reset_mode == 1)
        open_reset_line(reset_pipe);
    else if (reset_mode != 0)
        assert(pipe(reset_pipe) == 0);
    if (cache_mode == 3)
        assert(pipe(cache_pipe) == 0);

    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(peer[0]);
        close(output[0]);
        if (dup2(peer[1], STDIN_FILENO) < 0 ||
            dup2(output[1], STDOUT_FILENO) < 0 ||
            dup2(output[1], STDERR_FILENO) < 0)
            _exit(126);
        if (peer[1] != STDIN_FILENO)
            close(peer[1]);
        close(output[1]);
        if (image_path) {
            int image_fd = open(image_path, O_RDONLY);
            if (image_fd < 0 || dup2(image_fd, image_input) < 0)
                _exit(126);
            if (image_fd != image_input)
                close(image_fd);
        } else {
            close(image_input);
        }
        if (reset_mode == 1) {
            /* Writable reset pipe on fd 4. */
            close(reset_pipe[0]);
            if (dup2(reset_pipe[1], reset_input) < 0)
                _exit(126);
            if (reset_pipe[1] != reset_input)
                close(reset_pipe[1]);
        } else if (reset_mode == 2) {
            /* Read-only fd 4 (invalid for reset output). */
            close(reset_pipe[1]);
            if (dup2(reset_pipe[0], reset_input) < 0)
                _exit(126);
            if (reset_pipe[0] != reset_input)
                close(reset_pipe[0]);
        } else {
            close(reset_input);
        }
        if (cache_mode == 1 && cache_path) {
            /* Writable regular receipt file on fd 5. */
            int cfd = open(cache_path, O_RDWR);
            if (cfd < 0 || dup2(cfd, cache_input) < 0)
                _exit(126);
            if (cfd != cache_input)
                close(cfd);
        } else if (cache_mode == 2 && cache_path) {
            /* Read-only regular receipt file on fd 5 (invalid). */
            int cfd = open(cache_path, O_RDONLY);
            if (cfd < 0 || dup2(cfd, cache_input) < 0)
                _exit(126);
            if (cfd != cache_input)
                close(cfd);
        } else if (cache_mode == 3) {
            /* Non-regular writable pipe on fd 5 (invalid). */
            close(cache_pipe[0]);
            if (dup2(cache_pipe[1], cache_input) < 0)
                _exit(126);
            if (cache_pipe[1] != cache_input)
                close(cache_pipe[1]);
        } else {
            close(cache_input);
        }
        char *argv[12];
        int argc = 0;
        argv[argc++] = (char *)binary;
        if (extra_args) {
            for (int i = 0; extra_args[i] != NULL; ++i)
                argv[argc++] = (char *)extra_args[i];
        }
        argv[argc] = NULL;
        execv(binary, argv);
        _exit(127);
    }
    close(peer[1]);
    close(output[1]);
    if (reset_mode == 1)
        close(reset_pipe[1]);
    else if (reset_mode == 2)
        close(reset_pipe[0]);
    if (cache_mode == 3)
        close(cache_pipe[1]);

    if (use_sim)
        simulate_bootloader(peer[0], sim_mode, reset_mode == 1 ? reset_pipe[0] : -1,
                            image_path, cache_mode == 1 ? cache_path : NULL);
    else
        simulate_controller(peer[0], legacy_scenario);

    char extra = 0;
    /* A different or unexpected extra command fails, including on bad HEX. */
    assert(read(peer[0], &extra, 1) == 0);
    assert(close(peer[0]) == 0);
    if (reset_mode == 1) {
        if (!use_sim)
            assert(read(reset_pipe[0], &extra, 1) == 0);
        assert(close(reset_pipe[0]) == 0);
    } else if (reset_mode == 2) {
        assert(close(reset_pipe[1]) == 0);
    }
    if (cache_mode == 3)
        assert(close(cache_pipe[0]) == 0);

    collect_child(child, output[0], expected, exit_code, exact_match);
}

static void run_socket_case(const char *binary, const char *const *extra_args,
                            const char *image_path, int reset_mode,
                            peer_case_t legacy_scenario, bool use_sim, sim_mode_t sim_mode,
                            const char *expected, int exit_code, bool exact_match)
{
    run_socket_case_ex(binary, extra_args, image_path, reset_mode, NULL, 0,
                       legacy_scenario, use_sim, sim_mode, expected, exit_code, exact_match);
}

static void verify_case(const char *binary, const char *image_path,
                        peer_case_t scenario, const char *expected, int exit_code)
{
    run_socket_case(binary, NULL, image_path, 0, scenario, false, SIM_SESSION_READ_OK,
                    expected, exit_code, true);
}

static void configure_pty_raw(int fd)
{
    struct termios2 tio;
    assert(ioctl(fd, TCGETS2, &tio) == 0);
    tio.c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | PARMRK | ISTRIP |
                               INLCR | IGNCR | ICRNL | IXON);
    tio.c_oflag &= ~(tcflag_t)OPOST;
    tio.c_lflag &= ~(tcflag_t)(ICANON | ISIG | IEXTEN);
    /* A port nobody has configured since boot echoes. The verifier must
     * leave echo off and put every other setting back, ECHOK included. */
    tio.c_lflag |= (tcflag_t)(ECHO | ECHONL | ECHOK);
    /* Preset distinct standard RX/TX speeds so configure_tty() must clear CIBAUD too. */
    tio.c_cflag &= ~(tcflag_t)(CSIZE | PARENB | CBAUD | CIBAUD);
    tio.c_cflag |= (tcflag_t)(CS8 | B19200 | (B9600 << IBSHIFT));
    tio.c_ispeed = 9600;
    tio.c_ospeed = 19200;
    assert(ioctl(fd, TCSETS2, &tio) == 0);
}

static void run_pty_case_ex(const char *binary, const char *const *extra_args,
                            const char *image_path, bool attach_reset,
                            const char *cache_path, const char *cwd_dir,
                            const char *fail_dir_fsync,
                            int slave_open_flags, bool hold_printsvc_lock,
                            sim_mode_t sim_mode, const char *expected, int exit_code)
{
    const int image_input = 3;
    const int reset_input = 4;
    const int cache_input = 5;

    int master = posix_openpt(O_RDWR | O_NOCTTY);
    assert(master >= 0);
    assert(grantpt(master) == 0);
    assert(unlockpt(master) == 0);
    const char *slave_name = ptsname(master);
    assert(slave_name != NULL);

    int slave_setup = open(slave_name, O_RDWR | O_NOCTTY);
    assert(slave_setup >= 0);
    configure_pty_raw(slave_setup);
    assert(close(slave_setup) == 0);

    deneb_serial_transport_t held_serial;
    if (hold_printsvc_lock) {
        assert(deneb_serial_open(&held_serial, slave_name, 250000) == 0);
        /* A second deneb_serial_open on the same TTY must also fail closed. */
        deneb_serial_transport_t second_serial;
        assert(deneb_serial_open(&second_serial, slave_name, 250000) != 0);
    }

    int output[2];
    int ready_pipe[2];
    int reset_pipe[2] = { -1, -1 };
    assert(pipe(output) == 0);
    assert(pipe2(ready_pipe, O_CLOEXEC) == 0);
    if (attach_reset)
        open_reset_line(reset_pipe);

    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(master);
        close(output[0]);
        close(ready_pipe[0]);
        if (cwd_dir && chdir(cwd_dir) != 0)
            _exit(126);
        if (sim_mode == SIM_INSTALLED_FOREIGN_DIR)
            assert(setenv("DENEB_TEST_FOREIGN_DIR", "1", 1) == 0);
        else
            unsetenv("DENEB_TEST_FOREIGN_DIR");
        if (fail_dir_fsync)
            setenv("DENEB_TEST_FAIL_DIR_FSYNC", fail_dir_fsync, 1);
        else
            unsetenv("DENEB_TEST_FAIL_DIR_FSYNC");
        if (sim_mode == SIM_STOCK_UART_FAILURE || sim_mode == SIM_INSTALLED_UART_FAILURE)
            assert(setenv("DENEB_TEST_FAIL_UART_RESTORE", "1", 1) == 0);
        else
            unsetenv("DENEB_TEST_FAIL_UART_RESTORE");
        int slave = open(slave_name, slave_open_flags | O_NOCTTY);
        if (slave < 0 ||
            dup2(slave, STDIN_FILENO) < 0 ||
            dup2(output[1], STDOUT_FILENO) < 0 ||
            dup2(output[1], STDERR_FILENO) < 0)
            _exit(126);
        if (slave != STDIN_FILENO)
            close(slave);
        close(output[1]);
        int image_fd = open(image_path, O_RDONLY);
        if (image_fd < 0 || dup2(image_fd, image_input) < 0)
            _exit(126);
        if (image_fd != image_input)
            close(image_fd);
        if (attach_reset) {
            close(reset_pipe[0]);
            if (dup2(reset_pipe[1], reset_input) < 0)
                _exit(126);
            if (reset_pipe[1] != reset_input)
                close(reset_pipe[1]);
        } else {
            close(reset_input);
        }
        if (cache_path) {
            int cfd = open(cache_path, O_RDWR);
            if (cfd < 0 || dup2(cfd, cache_input) < 0)
                _exit(126);
            if (cfd != cache_input)
                close(cfd);
        } else {
            close(cache_input);
        }
        char *argv[12];
        int argc = 0;
        argv[argc++] = (char *)binary;
        if (extra_args) {
            for (int i = 0; extra_args[i] != NULL; ++i)
                argv[argc++] = (char *)extra_args[i];
        }
        argv[argc] = NULL;
        execv(binary, argv);
        _exit(127);
    }

    repair.verifier = child;
    close(output[1]);
    close(ready_pipe[1]);
    if (attach_reset)
        close(reset_pipe[1]);

    /* Wait until child opened the PTY slave and reached execv (O_CLOEXEC closes ready_pipe). */
    char sync_byte = 0;
    assert(read(ready_pipe[0], &sync_byte, 1) == 0);
    assert(close(ready_pipe[0]) == 0);
    if (sim_mode == SIM_PTY_PROBE_BROKEN_PIPE)
        assert(close(output[0]) == 0);

    bool expect_session = !hold_printsvc_lock && slave_open_flags == O_RDWR &&
                          sim_mode != SIM_INSTALLED_PREFLIGHT && sim_mode != SIM_INSTALLED_FOREIGN_DIR;
    if (expect_session) {
        simulate_bootloader(master, sim_mode, attach_reset ? reset_pipe[0] : -1,
                            image_path, sim_mode >= SIM_INSTALLED_VERIFY ? cwd_dir : cache_path);
        if (sim_mode == SIM_PTY_DISCONNECT) {
            assert(close(master) == 0);
            master = -1;
        }
    }

    if (sim_mode == SIM_PTY_PROBE_BROKEN_PIPE) {
        int status;
        assert(waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == exit_code);
    } else {
        collect_child(child, output[0], expected, exit_code, true);
    }

    /* Verify original TTY termios2 settings were restored before exit. */
    if (!hold_printsvc_lock && master >= 0 && exit_code != POWER_CUT) {
        int slave_check = open(slave_name, O_RDWR | O_NOCTTY);
        assert(slave_check >= 0);
        struct termios2 tio;
        assert(ioctl(slave_check, TCGETS2, &tio) == 0);
        if (sim_mode == SIM_STOCK_UART_FAILURE || sim_mode == SIM_INSTALLED_UART_FAILURE)
            assert(tio.c_ispeed == 250000 && tio.c_ospeed == 250000);
        else
            assert(tio.c_ispeed == 9600 && tio.c_ospeed == 19200 && (tio.c_lflag & ECHOK));
        /* Every session configured the port, so none may leave it echoing. */
        assert(!expect_session || !(tio.c_lflag & (ECHO | ECHONL)));
        assert(close(slave_check) == 0);
    }

    if (attach_reset) {
        if (!expect_session) {
            char unexpected = 0;
            assert(read(reset_pipe[0], &unexpected, 1) == 0);
        }
        assert(close(reset_pipe[0]) == 0);
    }
    if (hold_printsvc_lock)
        deneb_serial_close(&held_serial);
    if (master >= 0) {
        struct pollfd pfd = { .fd = master, .events = POLLIN };
        if (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
            char leftover = 0;
            ssize_t n = read(master, &leftover, 1);
            assert(n <= 0);
        }
        assert(close(master) == 0);
    }
}

static void run_pty_case(const char *binary, const char *const *extra_args,
                         const char *image_path, bool attach_reset,
                         const char *cache_path,
                         int slave_open_flags, bool hold_printsvc_lock,
                         sim_mode_t sim_mode, const char *expected, int exit_code)
{
    run_pty_case_ex(binary, extra_args, image_path, attach_reset, cache_path,
                    NULL, NULL, slave_open_flags, hold_printsvc_lock,
                    sim_mode, expected, exit_code);
}

static void write_image(const char *path, const char *image, size_t size)
{
    FILE *file = fopen(path, "wb");
    assert(file);
    assert(fwrite(image, 1, size, file) == size);
    assert(fclose(file) == 0);
}

static void installed_receipt_tests(const char *writer, const char *binary,
                                    const char *hex, const char *wrong_hex)
{
    /* Seed this simulator explicitly, independently of the RAM recovery tests. */
    const char *write_args[] = { "--write-flash", NULL };
    run_socket_case(writer, write_args, hex, 0, PEER_UNUSED, true, SIM_WRITE_CARRIED,
                    "ATmega2560 application image programmed and verified by readback\n", 0, true);
    const char *args[] = { "--verify-installed", NULL };
    char dir[] = "/tmp/deneb-installed-XXXXXX";
    assert(mkdtemp(dir));
    char hash[65];
    int root = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(root >= 0);
    const char *refused = "Cannot create first controller receipt\n";
    const char *exists = "Controller receipt or staging file already exists\n";
    run_pty_case_ex(binary, args, wrong_hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_PREFLIGHT, "Expected the installed controller image\n", 3);
    assert(symlinkat(".", root, "receipt-dir") == 0);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_PREFLIGHT, refused, 14);
    assert(unlinkat(root, "receipt-dir", 0) == 0);
    assert(mkdirat(root, "receipt-dir", 0700) == 0);
    const mode_t unsafe[] = { 0720, 0702 };
    for (size_t i = 0; i < sizeof(unsafe) / sizeof(unsafe[0]); ++i) {
        assert(fchmodat(root, "receipt-dir", unsafe[i], 0) == 0);
        run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                        SIM_INSTALLED_PREFLIGHT, refused, 14);
    }
    assert(fchmodat(root, "receipt-dir", 0700, 0) == 0);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_FOREIGN_DIR, refused, 14);
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s/receipt-dir/motion-controller-firmware.sha256", dir);
    assert(n > 0 && (size_t)n < sizeof(path));
    static const struct {
        sim_mode_t mode;
        int status;
        const char *message;
    } failures[] = {
        { SIM_INSTALLED_BAD_PADDING, 10, "Flash mismatch at byte 0x11888\n" },
        { SIM_INSTALLED_BAD_IDENTITY, 5, "Unexpected controller signature\n" },
        { SIM_INSTALLED_BAD_LEAVE, 9, "Invalid STK500v2 controller reply\n" },
        { SIM_INSTALLED_UART_FAILURE, 15, "Controller UART settings restoration failed\n" },
    };
    for (size_t i = 0; i < sizeof(failures) / sizeof(failures[0]); ++i) {
        run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                        failures[i].mode, failures[i].message, failures[i].status);
        assert(access(path, F_OK) < 0 && errno == ENOENT);
    }
    const char *stage = "receipt-dir/.motion-controller-firmware.sha256.new";
    const char *verified = "ATmega2560 application image bytes verified by readback\n";
    struct stat st;
    /* A staging file alone is no receipt and does not stop the check. A link
     * is replaced, and what it points to stays. */
    int saved = openat(root, "receipt-dir/saved", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    assert(saved >= 0 && write(saved, "keep", 4) == 4 && close(saved) == 0);
    assert(symlinkat("saved", root, stage) == 0);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_VERIFY, verified, 0);
    assert(lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 65 && st.st_nlink == 1);
    assert(fstatat(root, stage, &st, AT_SYMLINK_NOFOLLOW) < 0 && errno == ENOENT);
    assert(fstatat(root, "receipt-dir/saved", &st, AT_SYMLINK_NOFOLLOW) == 0 && st.st_size == 4);
    assert(unlinkat(root, "receipt-dir/saved", 0) == 0 && unlink(path) == 0);
    /* What cannot be removed stops the check before the reset. */
    assert(mkdirat(root, stage, 0700) == 0);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_PREFLIGHT, refused, 14);
    assert(unlinkat(root, stage, AT_REMOVEDIR) == 0);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_STAGE_RACE, exists, 17);
    assert(unlinkat(root, stage, 0) == 0);
    assert(access(path, F_OK) < 0 && errno == ENOENT);
    assert(symlink("missing", path) == 0);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_PREFLIGHT, exists, 17);
    assert(lstat(path, &st) == 0 && S_ISLNK(st.st_mode));
    assert(unlink(path) == 0);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_RACE, exists, 17);
    assert(lstat(path, &st) == 0 && S_ISLNK(st.st_mode));
    assert(unlink(path) == 0);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, "file", O_RDWR, false,
                    SIM_INSTALLED_VERIFY, refused, 14);
    assert(access(path, F_OK) < 0 && errno == ENOENT);
    assert(fstatat(root, stage, &st, AT_SYMLINK_NOFOLLOW) < 0 && errno == ENOENT);

    /* A stopped verifier may leave even a complete digest in staging. It
     * must neither authorize startup nor count for a controller that holds
     * something else. */
    run_pty_case_ex(binary, args, hex, true, NULL, dir, "stop-after-sync", O_RDWR, false,
                    SIM_INSTALLED_VERIFY, "", 99);
    assert(deneb_motion_firmware_check_cache(hex, path, hash) == DENEB_MOTION_FW_PROGRAM_REQUIRED);
    assert(fstatat(root, stage, &st, AT_SYMLINK_NOFOLLOW) == 0 && st.st_size == 65);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_BAD_PADDING, "Flash mismatch at byte 0x11888\n", 10);
    assert(deneb_motion_firmware_check_cache(hex, path, hash) == DENEB_MOTION_FW_PROGRAM_REQUIRED);
    assert(fstatat(root, stage, &st, AT_SYMLINK_NOFOLLOW) < 0 && errno == ENOENT);

    const char *uncertain = "Controller receipt staging cleanup unconfirmed\n";
    run_pty_case_ex(binary, args, hex, true, NULL, dir, "all", O_RDWR, false,
                    SIM_INSTALLED_VERIFY, uncertain, 18);
    assert(lstat(path, &st) < 0 && errno == ENOENT);
    assert(fstatat(root, stage, &st, AT_SYMLINK_NOFOLLOW) < 0 && errno == ENOENT);

    /* An extra link makes the stage ineligible for publication or removal. */
    run_pty_case_ex(binary, args, hex, true, NULL, dir, "link-stage", O_RDWR, false,
                    SIM_INSTALLED_VERIFY, uncertain, 18);
    assert(lstat(path, &st) < 0 && errno == ENOENT);
    assert(fstatat(root, stage, &st, AT_SYMLINK_NOFOLLOW) == 0 && st.st_nlink == 2);
    assert(unlinkat(root, stage, 0) == 0);
    assert(unlinkat(root, "receipt-dir/saved", 0) == 0);

    /* A replacement that points back to the same file must survive both
     * publication and cleanup attempts without becoming the receipt. */
    const char *replace[] = { "replace-stage", "replace-and-fail" };
    for (size_t i = 0; i < sizeof(replace) / sizeof(replace[0]); ++i) {
        run_pty_case_ex(binary, args, hex, true, NULL, dir, replace[i], O_RDWR, false,
                        SIM_INSTALLED_VERIFY, uncertain, 18);
        assert(lstat(path, &st) < 0 && errno == ENOENT);
        assert(fstatat(root, stage, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode));
        assert(unlinkat(root, stage, 0) == 0);
        assert(unlinkat(root, "receipt-dir/saved", 0) == 0);
    }

    run_pty_case_ex(binary, args, hex, true, NULL, dir, "interrupt", O_RDWR, false,
                    SIM_INSTALLED_VERIFY, "ATmega2560 application image bytes verified by readback\n", 0);
    assert(deneb_motion_firmware_check_cache(hex, path, hash) == DENEB_MOTION_FW_CACHE_MATCH);
    assert(unlink(path) == 0);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, "1", O_RDWR, false,
                    SIM_INSTALLED_VERIFY, "Controller receipt published but directory sync failed\n", 16);
    assert(deneb_motion_firmware_check_cache(hex, path, hash) == DENEB_MOTION_FW_CACHE_MATCH);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_PREFLIGHT, exists, 17);
    assert(unlink(path) == 0);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_VERIFY, "ATmega2560 application image bytes verified by readback\n", 0);
    assert(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600 && st.st_size == 65);
    assert(deneb_motion_firmware_check_cache(hex, path, hash) == DENEB_MOTION_FW_CACHE_MATCH);
    write_image(path, "old", 3);
    run_pty_case_ex(binary, args, hex, true, NULL, dir, NULL, O_RDWR, false,
                    SIM_INSTALLED_PREFLIGHT, exists, 17);
    assert(stat(path, &st) == 0 && st.st_size == 3);
    assert(unlink(path) == 0);
    assert(unlinkat(root, "receipt-dir", AT_REMOVEDIR) == 0);
    assert(close(root) == 0);
    assert(rmdir(dir) == 0);
}

static void run_repair(const char *binary, const char *operation, const char *hex,
                       const char *dir, const char *fsync_fault, repair_faults_t fault,
                       const char *expected, int exit_code)
{
    const char *args[] = { operation, NULL };
    repair.fault = fault;
    repair.resets = repair.programs = repair.reads = repair.leaves = 0;
    repair.held = false;
    repair.longest_hold = 0;
    run_pty_case_ex(binary, args, hex, true, NULL, dir, fsync_fault, O_RDWR, false,
                    SIM_REPAIR, expected, exit_code);
    /* Firmware that failed the check never runs: the controller stays in
     * reset. One that passed is started, and was the only one. */
    if (exit_code != POWER_CUT)
        assert(repair.held == (repair.resets > 0 && repair.leaves == 0));
}

static int count_marks(int root)
{
    static const char *const marks[] = {
        "receipt-dir/.motion-controller-write.1", "receipt-dir/.motion-controller-write.2",
        "receipt-dir/.motion-controller-write.3"
    };
    int count = 0;
    while (count < 3 && faccessat(root, marks[count], F_OK, 0) == 0)
        ++count;
    for (int i = count; i < 3; ++i)
        assert(faccessat(root, marks[i], F_OK, 0) < 0 && errno == ENOENT);
    return count;
}

/* The repair that only --controller-repair images can do. */
static void installed_repair_tests(const char *writer, const char *plain,
                                   const char *binary, const char *hex)
{
    const char *seed[] = { "--write-flash", NULL };
    run_socket_case(writer, seed, hex, 0, PEER_UNUSED, true, SIM_WRITE_CARRIED,
                    "ATmega2560 application image programmed and verified by readback\n", 0, true);
    static uint8_t carried[REPAIR_BYTES], other[sizeof(flash)];
    memcpy(carried, flash, 71816);  /* The rest is the zero tail. */
    for (size_t i = 0; i < sizeof(other); ++i)
        other[i] = (uint8_t)(i * 7 + i / 256);
    char dir[] = "/tmp/deneb-repair-XXXXXX";
    assert(mkdtemp(dir));
    int root = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(root >= 0 && mkdirat(root, "receipt-dir", 0700) == 0);
    char receipt[4096], first_mark[4096], hash[65];
    assert((size_t)snprintf(receipt, sizeof(receipt), "%s/receipt-dir/motion-controller-firmware.sha256",
                            dir) < sizeof(receipt));
    assert((size_t)snprintf(first_mark, sizeof(first_mark), "%s/receipt-dir/.motion-controller-write.1",
                            dir) < sizeof(first_mark));
    repair.carried = carried;
    repair.mark = first_mark;
    const char *verify = "--verify-installed", *write = "--repair-installed";
    const char *verified = "ATmega2560 application image bytes verified by readback\n";
    const char *repaired = "ATmega2560 application image programmed and verified by readback\n";
    const repair_faults_t none = { 0 };

    /* Every other image has no such operation. */
    const char *write_args[] = { write, NULL };
    run_socket_case(plain, write_args, hex, 1, PEER_UNUSED, false, SIM_SESSION_READ_OK,
                    " --inspect or --verify-installed\n", 2, false);

    /* The check alone changes nothing and does not start the application. */
    memcpy(flash, other, sizeof(flash));
    run_repair(binary, verify, hex, dir, NULL, none, "Flash mismatch at byte 0x00000\n", 10);
    assert(repair.resets == 1 && repair.leaves == 0);

    /* None of these is a confirmed mismatch, or the attempt cannot be
     * recorded. Nothing is written and no attempt is used up. */
    static const struct {
        repair_faults_t fault;
        const char *fsync_fault;
        int status;
        const char *message;
    } refused[] = {
        { { .changed_read = 400 }, NULL, 19, "Controller readback is not repeatable\n" },
        { { .other_chip = 1 }, NULL, 5, "Unexpected controller signature\n" },
        { { .other_chip = 2 }, NULL, 5, "Unexpected controller signature\n" },
        { { .silent_session = 2 }, NULL, 6, "Controller reply timed out\n" },
        { { 0 }, "file", 21, "Cannot record the controller write attempt\n" },
        { { 0 }, "1", 21, "Cannot record the controller write attempt\n" },
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) {
        run_repair(binary, write, hex, dir, refused[i].fsync_fault, refused[i].fault,
                   refused[i].message, refused[i].status);
        assert(repair.programs == 0 && repair.leaves == 0 && count_marks(root) == 0);
        assert(memcmp(flash, other, sizeof(flash)) == 0);
    }
    /* Both readbacks match the carried firmware after all. That is the proof
     * of the ordinary check, twice: the receipt follows, without a write. */
    memcpy(flash, carried, sizeof(carried));
    run_repair(binary, write, hex, dir, NULL, none,
               "Both confirming readbacks match the carried firmware\n", 23);
    assert(repair.resets == 2 && repair.reads == 2 * REPAIR_PAGES && repair.programs == 0);
    assert(repair.leaves == 1 && count_marks(root) == 0);
    assert(deneb_motion_firmware_check_cache(hex, receipt, hash) == DENEB_MOTION_FW_CACHE_MATCH);
    assert(unlink(receipt) == 0);

    /* The stop instruction does not take. One failure is written again.
     * After three, no other page has changed. Saving the mark is slow here,
     * and the other firmware must not start meanwhile. */
    memcpy(flash, other, sizeof(flash));
    run_repair(binary, write, hex, dir, "slow-mark",
               (repair_faults_t){ .stuck_program = 1, .stuck_writes = 3 },
               "Controller stop page does not read back\n", 22);
    assert(repair.programs == 3 && count_marks(root) == 1 && repair.longest_hold >= 300);
    assert(memcmp(flash + 256, other + 256, sizeof(flash) - 256) == 0);
    run_repair(binary, write, hex, dir, NULL, (repair_faults_t){ .stuck_program = 1 }, repaired, 0);
    assert(repair.resets == 7 && repair.programs == REPAIR_PAGES + 2 && count_marks(root) == 0);
    assert(memcmp(flash, carried, sizeof(carried)) == 0 && unlink(receipt) == 0);

    /* Cut the power, then start again: check, repair if needed, receipt. */
    static const struct {
        repair_faults_t fault;
        const char *differs;    /* NULL: the application is complete. */
    } cuts[] = {
        { { .cut_program = 1 }, "Flash mismatch at byte 0x00000\n" },
        { { .cut_read = 2 * REPAIR_PAGES + 1 }, "Flash mismatch at byte 0x00000\n" },
        { { .cut_program = 140 }, "Flash mismatch at byte 0x00000\n" },
        { { .cut_program = REPAIR_PAGES }, "Flash mismatch at byte 0x00000\n" },
        { { .cut_read = 2 * REPAIR_PAGES + 100 }, "Flash mismatch at byte 0x00000\n" },
        { { .cut_program = REPAIR_PAGES + 1 }, "Flash mismatch at byte 0x00080\n" },
        { { .cut_leave = 1 }, NULL },
    };
    for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); ++i) {
        memcpy(flash, other, sizeof(flash));
        run_repair(binary, write, hex, dir, NULL, cuts[i].fault, "", POWER_CUT);
        assert(access(receipt, F_OK) < 0 && errno == ENOENT);
        assert(count_marks(root) == 1);
        if (cuts[i].differs) {
            run_repair(binary, verify, hex, dir, NULL, none, cuts[i].differs, 10);
            assert(repair.leaves == 0 && count_marks(root) == 1);
            run_repair(binary, write, hex, dir, NULL, none, repaired, 0);
            assert(repair.resets == 6 && repair.programs == REPAIR_PAGES + 1);
        } else {
            run_repair(binary, verify, hex, dir, NULL, none, verified, 0);
            assert(repair.programs == 0);
        }
        assert(repair.leaves == 1 && count_marks(root) == 0);
        assert(memcmp(flash, carried, sizeof(carried)) == 0);
        assert(memcmp(flash + REPAIR_BYTES, other + REPAIR_BYTES,
                      sizeof(flash) - REPAIR_BYTES) == 0);
        assert(deneb_motion_firmware_check_cache(hex, receipt, hash) == DENEB_MOTION_FW_CACHE_MATCH);
        assert(unlink(receipt) == 0);
    }

    /* Cut the power while the receipt of a finished write is published, on
     * the last attempt. The next check must publish one without a write. */
    static const struct {
        const char *step;
        off_t staged;   /* -1: no staging file is left, but a receipt. */
    } publications[] = {
        { "cut-created", 0 }, { "cut-partial", 32 }, { "cut-written", 65 },
        { "cut-synced", 65 }, { "cut-before-rename", 65 }, { "cut-renamed", -1 },
    };
    const char *stage = "receipt-dir/.motion-controller-firmware.sha256.new";
    for (size_t i = 0; i < sizeof(publications) / sizeof(publications[0]); ++i) {
        memcpy(flash, other, sizeof(flash));
        for (int mark = 1; mark <= 2; ++mark) {
            char name[64];
            snprintf(name, sizeof(name), "receipt-dir/.motion-controller-write.%d", mark);
            int fd = openat(root, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            assert(fd >= 0 && close(fd) == 0);
        }
        run_repair(binary, write, hex, dir, publications[i].step, none, "", POWER_CUT);
        assert(repair.leaves == 1 && count_marks(root) == 3);
        struct stat st;
        if (publications[i].staged >= 0) {
            assert(fstatat(root, stage, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
                   st.st_size == publications[i].staged);
            assert(access(receipt, F_OK) < 0 && errno == ENOENT);
            run_repair(binary, verify, hex, dir, NULL, none, verified, 0);
            assert(repair.programs == 0 && count_marks(root) == 0);
        }
        assert(fstatat(root, stage, &st, AT_SYMLINK_NOFOLLOW) < 0 && errno == ENOENT);
        assert(deneb_motion_firmware_check_cache(hex, receipt, hash) == DENEB_MOTION_FW_CACHE_MATCH);
        assert(unlink(receipt) == 0);
    }
    /* The last one had its receipt, so nothing cleared its marks. */
    assert(count_marks(root) == 3);
    memcpy(flash, carried, sizeof(carried));
    run_repair(binary, verify, hex, dir, NULL, none, verified, 0);
    assert(count_marks(root) == 0 && unlink(receipt) == 0);

    /* Three failed writes, each in its own way, use up the attempts. Then
     * the controller is not even reset. */
    memcpy(flash, other, sizeof(flash));
    run_repair(binary, write, hex, dir, NULL, (repair_faults_t){ .stuck_program = 101 },
               "Flash mismatch at byte 0x06400\n", 10);
    assert(repair.programs == REPAIR_PAGES && repair.leaves == 0 && count_marks(root) == 1);
    run_repair(binary, write, hex, dir, NULL, (repair_faults_t){ .stuck_program = REPAIR_PAGES + 1 },
               "Flash mismatch at byte 0x00000\n", 10);
    assert(repair.programs == REPAIR_PAGES + 1 && repair.leaves == 0 && count_marks(root) == 2);
    run_repair(binary, write, hex, dir, NULL, (repair_faults_t){ .fail_program = 7 },
               "Controller flash programming failed\n", 13);
    assert(repair.programs == 7 && repair.leaves == 0 && count_marks(root) == 3);
    run_repair(binary, write, hex, dir, NULL, none, "All controller write attempts are used up\n", 20);
    assert(repair.resets == 0 && count_marks(root) == 3);
    assert(access(receipt, F_OK) < 0 && errno == ENOENT);

    /* A controller that turns out right still gets its receipt, which ends
     * the count. */
    memcpy(flash, carried, sizeof(carried));
    run_repair(binary, verify, hex, dir, NULL, none, verified, 0);
    assert(count_marks(root) == 0 && unlink(receipt) == 0);

    assert(unlinkat(root, "receipt-dir", AT_REMOVEDIR) == 0);
    assert(close(root) == 0 && rmdir(dir) == 0);
}

int main(int argc, char **argv)
{
    if (argc == 6 && strcmp(argv[1], "--repair") == 0) {
        installed_repair_tests(argv[2], argv[3], argv[4], argv[5]);
        return 0;
    }
    assert(argc >= 2 && argc <= 7);
    const char *binary = argv[1];
    const char *fsync_probe = (argc >= 3) ? argv[2] : NULL;
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp)
        tmp = "/tmp";
    char image_path[4096];
    int len = snprintf(image_path, sizeof(image_path), "%s/deneb-readback-XXXXXX", tmp);
    assert(len > 0 && (size_t)len < sizeof(image_path));
    int fd = mkstemp(image_path);
    assert(fd >= 0 && close(fd) == 0);

    /* Existing read-only socket tests. */
    verify_case(binary, NULL, PEER_UNUSED,
                "Cannot open firmware image on file descriptor 3 (use 3<IMAGE.hex)\n", 3);

    static const char *const invalid_images[] = {
        ":01000100xA54\n:00000001FF\n",                         /* Non-hex. */
        ":01000100AA55\n:00000001FF\n",                         /* Checksum. */
        ":01000100AA54\n",                                      /* Missing EOF. */
        ":01000100AA54\n:00000001F",                             /* Partial EOF. */
        ":020000040003F7\n:01E0000079A6\n:00000001FF\n",      /* Bootloader. */
        ":02FFFF000001FF\n:00000001FF\n",                       /* Offset wrap. */
        ":01000100AA54\n:01000100AA54\n:00000001FF\n",         /* Duplicate. */
        ":01000100AA54\n:00000001FF\n:01000100AA54\n",         /* After EOF. */
        ":01000100AA54\n:0400000500000000F7\n:00000001FF\n",  /* Start address. */
        ":00000001FF\n"                                        /* No data. */
    };
    for (size_t i = 0; i < sizeof(invalid_images) / sizeof(invalid_images[0]); ++i) {
        write_image(image_path, invalid_images[i], strlen(invalid_images[i]));
        verify_case(binary, image_path, PEER_UNUSED, "Invalid Intel HEX application image\n", 3);
    }
    const char nul_image[] = ":01000100AA54\n:00000001FF\0";
    write_image(image_path, nul_image, sizeof(nul_image) - 1);
    verify_case(binary, image_path, PEER_UNUSED, "Invalid Intel HEX application image\n", 3);

    /* Invalid HEX must reject --write-flash + --reset before touching peer or reset fd. */
    const char *write_reset_args[] = { "--write-flash", "--reset", NULL };
    run_socket_case(binary, write_reset_args, image_path, 1, PEER_UNUSED, false,
                    SIM_SESSION_READ_OK, "Invalid Intel HEX application image\n", 3, true);

    write_image(image_path, valid_image, sizeof(valid_image) - 1);
    char cache_path[sizeof(image_path) + sizeof(".sha256")];
    assert(snprintf(cache_path, sizeof(cache_path), "%s.sha256", image_path) > 0);
    char hash[65];
    assert(deneb_motion_firmware_hash_file(image_path, hash) == 0);
    write_image(cache_path, hash, strlen(hash));
    assert(deneb_motion_firmware_check_cache(image_path, cache_path, hash) ==
           DENEB_MOTION_FW_CACHE_MATCH);
    verify_case(binary, image_path, PEER_DISCONNECT, "Controller disconnected\n", 7);

    verify_case(binary, image_path, PEER_MATCH,
                "ATmega2560 application image bytes verified by readback\n", 0);
    verify_case(binary, image_path, PEER_IDENTITY, "Unexpected controller signature\n", 5);
    verify_case(binary, image_path, PEER_TIMEOUT, "Controller reply timed out\n", 6);
    verify_case(binary, image_path, PEER_TRUNCATED, "Truncated controller reply\n", 8);
    verify_case(binary, image_path, PEER_CHECKSUM, "Invalid STK500v2 controller reply\n", 9);
    verify_case(binary, image_path, PEER_MISMATCH, "Flash mismatch at byte 0x3dfff\n", 10);

    /* CLI and descriptor validation failures. */
    const char *bad_pos_arg[] = { "unexpected.hex", NULL };
    run_socket_case(binary, bad_pos_arg, image_path, 0, PEER_UNUSED, false,
                    SIM_SESSION_READ_OK, "Usage: ", 2, false);
    const char *bad_baud_low[] = { "--baud", "1200", NULL };
    run_socket_case(binary, bad_baud_low, image_path, 0, PEER_UNUSED, false,
                    SIM_SESSION_READ_OK, "Usage: ", 2, false);
    const char *bad_baud_txt[] = { "--baud", "115200x", NULL };
    run_socket_case(binary, bad_baud_txt, image_path, 0, PEER_UNUSED, false,
                    SIM_SESSION_READ_OK, "Usage: ", 2, false);
    const char *baud_on_socket[] = { "--baud", "115200", NULL };
    run_socket_case(binary, baud_on_socket, image_path, 0, PEER_UNUSED, false,
                    SIM_SESSION_READ_OK, "Option --baud requires a serial TTY on stdin\n", 2, true);
    const char *reset_only[] = { "--reset", NULL };
    run_socket_case(binary, reset_only, image_path, 0, PEER_UNUSED, false,
                    SIM_SESSION_READ_OK, "Controller reset GPIO unavailable\n", 12, true);
    run_socket_case(binary, reset_only, image_path, 2, PEER_UNUSED, false,
                    SIM_SESSION_READ_OK, "Controller reset GPIO unavailable\n", 12, true);

    /* Full 992-page extended-address write + readback + sequence wrap-around on valid_image. */
    const char *write_args[] = { "--write-flash", NULL };
    run_socket_case(binary, write_args, image_path, 0, PEER_UNUSED, true,
                    SIM_WRITE_OK_FULL,
                    "ATmega2560 application image programmed and verified by readback\n", 0, true);

    const char *inspect[] = { "--inspect", NULL };
    const char *mixed[] = { "--write-flash", "--inspect", NULL };
    run_socket_case(binary, mixed, image_path, 1, PEER_UNUSED, false,
                    SIM_SESSION_READ_OK, "Usage: ", 2, false);
    run_socket_case(binary, inspect, image_path, 1, PEER_UNUSED, false,
                    SIM_SESSION_READ_OK, "992 pages, exclusive end 0x3e000", 0, false);
    if (argc == 7)
        installed_receipt_tests(binary, argv[6], argv[3], image_path);
    if (argc >= 4) {
        run_socket_case(binary, inspect, argv[3], 1, PEER_UNUSED, false,
                        SIM_SESSION_READ_OK, "Offline HEX: 71816 data bytes, 281 pages, exclusive end 0x11900\n", 0, true);
        run_socket_case(binary, write_args, argv[3], 0, PEER_UNUSED, true,
                        SIM_WRITE_CARRIED,
                        "ATmega2560 application image programmed and verified by readback\n", 0, true);
    }

    /* Compact multi-page image tests for session and write-flash negative paths. */
    write_image(image_path, compact_image, sizeof(compact_image) - 1);

    if (argc >= 6) {
        const char *refresh[] = { "--program-stock", NULL };
        const char *recover[] = { "--recover-stock", NULL };
        const char *success = "ATmega2560 application image programmed and verified by readback\n";
        run_socket_case(argv[5], recover, image_path, 0, PEER_UNUSED, false,
                        SIM_SESSION_READ_OK, "Expected the pinned stock application\n", 3, true);
        run_pty_case(argv[5], refresh, argv[3], true, NULL, O_RDWR, true,
                     SIM_STOCK_REFRESH, "Controller serial device is busy\n", 11);
        run_pty_case(argv[5], refresh, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_PADDING_BEFORE, "Flash mismatch at byte 0x11888\n", 10);
        run_pty_case(argv[5], refresh, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_REFRESH, success, 0);
        run_pty_case(argv[5], refresh, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_PRECHECK_TIMEOUT, "Controller reply timed out\n", 6);
        run_pty_case(argv[5], refresh, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_INTERRUPTION, "Controller reply timed out\n", 6);
        run_pty_case(argv[5], refresh, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_MISMATCH, "Flash mismatch at byte 0x08c00\n", 10);
        run_pty_case(argv[5], recover, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_BAD_IDENTITY, "Unexpected controller signature\n", 5);
        run_pty_case(argv[5], recover, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_RECOVERY_INTERRUPTION, "Controller reply timed out\n", 6);
        run_pty_case(argv[5], recover, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_RECOVERY, success, 0);
        run_pty_case(argv[5], recover, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_UART_FAILURE, "Controller UART settings restoration failed\n", 15);
        run_pty_case(argv[5], recover, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_SECOND_IDENTITY, "Unexpected controller signature\n", 5);
        run_pty_case(argv[5], recover, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_BAD_PADDING, "Flash mismatch at byte 0x11888\n", 10);
        run_pty_case(argv[5], refresh, argv[3], true, NULL, O_RDWR, false,
                     SIM_STOCK_PADDING_BEFORE, "Flash mismatch at byte 0x11888\n", 10);
    }
    if (argc >= 5) {
        const char *probe_args[] = { "--probe", NULL };
        run_pty_case(argv[4], probe_args, image_path, true, NULL, O_RDWR, false,
                     SIM_PTY_PROBE, "ATmega2560 signature matched\n"
                     "ATmega2560 application image bytes verified by readback\n", 0);
        run_pty_case(argv[4], probe_args, image_path, true, NULL, O_RDWR, true,
                     SIM_PTY_PROBE, "Controller serial device is busy\n", 11);
        run_pty_case(argv[4], probe_args, image_path, true, NULL, O_RDWR, false,
                     SIM_PTY_PROBE_ENTER_LOST, "Controller reply timed out\n", 6);
        run_pty_case(argv[4], probe_args, image_path, true, NULL, O_RDWR, false,
                     SIM_PTY_PROBE_ENTER_CORRUPT, "Invalid STK500v2 controller reply\n", 9);
        run_pty_case(argv[4], probe_args, image_path, true, NULL, O_RDWR, false,
                     SIM_PTY_PROBE_BROKEN_PIPE, NULL, 0);
        run_pty_case(argv[4], probe_args, image_path, true, NULL, O_RDWR, false,
                     SIM_PTY_PROBE_BAD_TAIL, "ATmega2560 signature matched\n"
                     "Invalid STK500v2 controller reply\n", 9);
        run_socket_case(argv[4], probe_args, image_path, 1, PEER_UNUSED, false,
                        SIM_SESSION_READ_OK, "Probe requires a serial TTY on stdin\n", 2, true);
    }

    const char *session_args[] = { "--session", NULL };
    run_socket_case(binary, session_args, image_path, 0, PEER_UNUSED, true,
                    SIM_SESSION_READ_OK,
                    "ATmega2560 application image bytes verified by readback\n", 0, true);
    run_socket_case(binary, session_args, image_path, 0, PEER_UNUSED, true,
                    SIM_SESSION_BAD_SIGNON, "Invalid STK500v2 controller reply\n", 9, true);
    run_socket_case(binary, session_args, image_path, 0, PEER_UNUSED, true,
                    SIM_SESSION_BAD_IDENTITY, "Unexpected controller signature\n", 5, true);
    run_socket_case(binary, session_args, image_path, 0, PEER_UNUSED, true,
                    SIM_SESSION_BAD_LEAVE, "Invalid STK500v2 controller reply\n", 9, true);
    run_socket_case(binary, session_args, image_path, 0, PEER_UNUSED, true,
                    SIM_SESSION_READ_PROTOCOL_FAIL, "Invalid STK500v2 controller reply\n", 9, true);

    run_socket_case(binary, write_args, image_path, 0, PEER_UNUSED, true,
                    SIM_WRITE_OK_COMPACT,
                    "ATmega2560 application image programmed and verified by readback\n", 0, true);
    run_socket_case(binary, write_args, image_path, 0, PEER_UNUSED, true,
                    SIM_WRITE_BAD_IDENTITY, "Unexpected controller signature\n", 5, true);
    run_socket_case(binary, write_args, image_path, 0, PEER_UNUSED, true,
                    SIM_WRITE_PREWRITE_ADDR_FAIL, "Invalid STK500v2 controller reply\n", 9, true);
    run_socket_case(binary, write_args, image_path, 0, PEER_UNUSED, true,
                    SIM_WRITE_PROGRAM_FAIL, "Controller flash programming failed\n", 13, true);
    run_socket_case(binary, write_args, image_path, 0, PEER_UNUSED, true,
                    SIM_WRITE_READBACK_MISMATCH, "Flash mismatch at byte 0x00202\n", 10, true);
    run_socket_case(binary, write_args, image_path, 0, PEER_UNUSED, true,
                    SIM_WRITE_DISCONNECT_MIDWRITE, "Controller disconnected\n", 7, true);

    /* Firmware SHA-256 receipt invalidation (--cache-fd on fd 5). */
    const char *cache_without_write[] = { "--cache-fd", NULL };
    run_socket_case(binary, cache_without_write, image_path, 0, PEER_UNUSED, false,
                    SIM_SESSION_READ_OK, "Usage: ", 2, false);
    const char *write_cache_args[] = { "--write-flash", "--cache-fd", NULL };
    run_socket_case_ex(binary, write_cache_args, image_path, 0, NULL, 0, PEER_UNUSED, false,
                       SIM_SESSION_READ_OK, "Firmware cache receipt invalidation failed\n", 14, true);
    assert(deneb_motion_firmware_hash_file(image_path, hash) == 0);
    write_image(cache_path, hash, strlen(hash));
    run_socket_case_ex(binary, write_cache_args, image_path, 0, cache_path, 2, PEER_UNUSED, false,
                       SIM_SESSION_READ_OK, "Firmware cache receipt invalidation failed\n", 14, true);
    run_socket_case_ex(binary, write_cache_args, image_path, 0, NULL, 3, PEER_UNUSED, false,
                       SIM_SESSION_READ_OK, "Firmware cache receipt invalidation failed\n", 14, true);

    /* Wrong signature aborts before flash mutation and leaves existing receipt intact. */
    assert(deneb_motion_firmware_check_cache(image_path, cache_path, hash) ==
           DENEB_MOTION_FW_CACHE_MATCH);
    run_socket_case_ex(binary, write_cache_args, image_path, 0, cache_path, 1, PEER_UNUSED, true,
                       SIM_WRITE_BAD_IDENTITY, "Unexpected controller signature\n", 5, true);
    assert(deneb_motion_firmware_check_cache(image_path, cache_path, hash) ==
           DENEB_MOTION_FW_CACHE_MATCH);

    /* Successful write invalidates the old receipt before mutating flash. */
    run_socket_case_ex(binary, write_cache_args, image_path, 0, cache_path, 1, PEER_UNUSED, true,
                       SIM_WRITE_OK_COMPACT,
                       "ATmega2560 application image programmed and verified by readback\n", 0, true);
    assert(deneb_motion_firmware_check_cache(image_path, cache_path, hash) ==
           DENEB_MOTION_FW_PROGRAM_REQUIRED);

    /* Interrupted and failed writes also leave the old receipt invalidated. */
    write_image(cache_path, hash, strlen(hash));
    assert(deneb_motion_firmware_check_cache(image_path, cache_path, hash) ==
           DENEB_MOTION_FW_CACHE_MATCH);
    run_socket_case_ex(binary, write_cache_args, image_path, 0, cache_path, 1, PEER_UNUSED, true,
                       SIM_WRITE_DISCONNECT_MIDWRITE, "Controller disconnected\n", 7, true);
    assert(deneb_motion_firmware_check_cache(image_path, cache_path, hash) ==
           DENEB_MOTION_FW_PROGRAM_REQUIRED);

    write_image(cache_path, hash, strlen(hash));
    run_socket_case_ex(binary, write_cache_args, image_path, 0, cache_path, 1, PEER_UNUSED, true,
                       SIM_WRITE_PROGRAM_FAIL, "Controller flash programming failed\n", 13, true);
    assert(deneb_motion_firmware_check_cache(image_path, cache_path, hash) ==
           DENEB_MOTION_FW_PROGRAM_REQUIRED);

    /* Real Linux PTY serial transport, reset GPIO pulse, noise/retry, and flock exclusion. */
    const char *pty_read_args[] = { "--baud", "115200", "--reset", NULL };
    run_pty_case(binary, pty_read_args, image_path, true, NULL, O_RDWR, false,
                 SIM_PTY_READ_RETRY_NOISE,
                 "ATmega2560 application image bytes verified by readback\n", 0);

    write_image(cache_path, hash, strlen(hash));
    assert(deneb_motion_firmware_check_cache(image_path, cache_path, hash) ==
           DENEB_MOTION_FW_CACHE_MATCH);
    const char *pty_write_args[] = { "--write-flash", "--cache-fd", "--baud", "250000", NULL };
    run_pty_case(binary, pty_write_args, image_path, false, cache_path, O_RDWR, false,
                 SIM_WRITE_OK_COMPACT,
                 "ATmega2560 application image programmed and verified by readback\n", 0);
    assert(deneb_motion_firmware_check_cache(image_path, cache_path, hash) ==
           DENEB_MOTION_FW_PROGRAM_REQUIRED);

    /* Mutual exclusion: when deneb_serial_open holds the PTY, programmer fails closed. */
    run_pty_case(binary, pty_read_args, image_path, true, NULL, O_RDWR, true,
                 SIM_PTY_READ_RETRY_NOISE,
                 "Controller serial device is busy\n", 11);

    /* Reverse mutual exclusion: while programmer holds the PTY, deneb_serial_open fails. */
    {
        int master = posix_openpt(O_RDWR | O_NOCTTY);
        assert(master >= 0);
        assert(grantpt(master) == 0);
        assert(unlockpt(master) == 0);
        const char *slave_name = ptsname(master);
        assert(slave_name != NULL);

        int slave_setup = open(slave_name, O_RDWR | O_NOCTTY);
        assert(slave_setup >= 0);
        configure_pty_raw(slave_setup);
        assert(close(slave_setup) == 0);

        char reset_file[4096];
        int rlen = snprintf(reset_file, sizeof(reset_file), "%s/deneb-reset-XXXXXX", tmp);
        assert(rlen > 0 && (size_t)rlen < sizeof(reset_file));
        int rfd = mkstemp(reset_file);
        assert(rfd >= 0);

        int output[2];
        int ready_pipe[2];
        assert(pipe(output) == 0);
        assert(pipe2(ready_pipe, O_CLOEXEC) == 0);
        pid_t child = fork();
        assert(child >= 0);
        if (child == 0) {
            close(master);
            close(output[0]);
            close(ready_pipe[0]);
            int slave = open(slave_name, O_RDWR | O_NOCTTY);
            if (slave < 0 ||
                dup2(slave, STDIN_FILENO) < 0 ||
                dup2(output[1], STDOUT_FILENO) < 0 ||
                dup2(output[1], STDERR_FILENO) < 0)
                _exit(126);
            if (slave != STDIN_FILENO)
                close(slave);
            close(output[1]);
            int image_fd = open(image_path, O_RDONLY);
            if (image_fd < 0 || dup2(image_fd, 3) < 0)
                _exit(126);
            if (image_fd != 3)
                close(image_fd);
            if (dup2(rfd, 4) < 0)
                _exit(126);
            if (rfd != 4)
                close(rfd);
            execl(binary, binary, "--reset", (char *)NULL);
            _exit(127);
        }
        close(output[1]);
        close(ready_pipe[1]);
        close(rfd);
        char sync_byte = 0;
        assert(read(ready_pipe[0], &sync_byte, 1) == 0);
        assert(close(ready_pipe[0]) == 0);

        uint8_t seq = 1;
        /* Once CMD_SIGN_ON arrives, the programmer holds flock on the TTY and finished reset. */
        expect_sign_on(master, &seq, "AVRISP_2", false);
        deneb_serial_transport_t blocked;
        assert(deneb_serial_open(&blocked, slave_name, 250000) != 0);
        expect_enter_progmode(master, &seq);
        expect_signature_reads(master, &seq, false);
        uint8_t p0[256] = { 0x11, 0x22, 0x33, 0x44 };
        expect_flash_read(master, seq, 0, p0, sizeof(p0), false);
        seq = (uint8_t)(seq + 2);
        uint8_t p2[256] = { 0xee, 0x55, 0xaa, 0xdd };
        expect_flash_read(master, seq, 0x0100, p2, sizeof(p2), false);
        seq = (uint8_t)(seq + 2);
        expect_leave_progmode(master, &seq, 0x00);

        collect_child(child, output[0],
                      "ATmega2560 application image bytes verified by readback\n", 0, true);

        /* Seekable reset file must have been rewritten at offset 0 with released level '1'. */
        int check_fd = open(reset_file, O_RDONLY);
        assert(check_fd >= 0);
        char reset_buf[4] = { 0 };
        assert(read(check_fd, reset_buf, sizeof(reset_buf)) == 1 && reset_buf[0] == '1');
        assert(close(check_fd) == 0);
        assert(unlink(reset_file) == 0);

        /* After programmer exits, deneb_serial_open must succeed again. */
        deneb_serial_transport_t reopened;
        assert(deneb_serial_open(&reopened, slave_name, 250000) == 0);
        deneb_serial_close(&reopened);
        assert(close(master) == 0);
    }

    /* Read-only TTY descriptor must fail closed. */
    run_pty_case(binary, NULL, image_path, false, NULL, O_RDONLY, false,
                 SIM_PTY_READ_RETRY_NOISE,
                 "Controller peer I/O unavailable\n", 4);

    /* Closing PTY master mid-session reports disconnect (Linux EIO on slave). */
    run_pty_case(binary, NULL, image_path, false, NULL, O_RDWR, false,
                 SIM_PTY_DISCONNECT,
                 "Controller disconnected\n", 7);

    /*
     * Inherited TTY descriptor exclusion: two concurrent verifier children
     * inheriting the exact same open PTY slave fd share an OFD, so flock()
     * alone would not exclude them. POSIX F_SETLK must reject the second child
     * without disturbing the first child's lock or STK500v2 session.
     */
    {
        int master = posix_openpt(O_RDWR | O_NOCTTY);
        assert(master >= 0);
        assert(grantpt(master) == 0);
        assert(unlockpt(master) == 0);
        const char *slave_name = ptsname(master);
        assert(slave_name != NULL);

        int shared_slave = open(slave_name, O_RDWR | O_NOCTTY);
        assert(shared_slave >= 0);
        configure_pty_raw(shared_slave);

        int out1[2], ready1[2];
        assert(pipe(out1) == 0);
        assert(pipe2(ready1, O_CLOEXEC) == 0);
        pid_t child1 = fork();
        assert(child1 >= 0);
        if (child1 == 0) {
            close(master);
            close(out1[0]);
            close(ready1[0]);
            if (dup2(shared_slave, STDIN_FILENO) < 0 ||
                dup2(out1[1], STDOUT_FILENO) < 0 ||
                dup2(out1[1], STDERR_FILENO) < 0)
                _exit(126);
            if (shared_slave != STDIN_FILENO)
                close(shared_slave);
            close(out1[1]);
            int image_fd = open(image_path, O_RDONLY);
            if (image_fd < 0 || dup2(image_fd, 3) < 0)
                _exit(126);
            if (image_fd != 3)
                close(image_fd);
            execl(binary, binary, (char *)NULL);
            _exit(127);
        }
        close(out1[1]);
        close(ready1[1]);
        char sync_byte = 0;
        assert(read(ready1[0], &sync_byte, 1) == 0);
        assert(close(ready1[0]) == 0);

        uint8_t seq = 1;
        /* Once child1 sends CMD_SIGN_ON, it holds both F_SETLK and flock on shared_slave. */
        expect_sign_on(master, &seq, "AVRISP_2", false);

        int out2[2];
        assert(pipe(out2) == 0);
        pid_t child2 = fork();
        assert(child2 >= 0);
        if (child2 == 0) {
            close(master);
            close(out1[0]);
            close(out2[0]);
            if (dup2(shared_slave, STDIN_FILENO) < 0 ||
                dup2(out2[1], STDOUT_FILENO) < 0 ||
                dup2(out2[1], STDERR_FILENO) < 0)
                _exit(126);
            if (shared_slave != STDIN_FILENO)
                close(shared_slave);
            close(out2[1]);
            int image_fd = open(image_path, O_RDONLY);
            if (image_fd < 0 || dup2(image_fd, 3) < 0)
                _exit(126);
            if (image_fd != 3)
                close(image_fd);
            execl(binary, binary, (char *)NULL);
            _exit(127);
        }
        close(out2[1]);
        collect_child(child2, out2[0], "Controller serial device is busy\n", 11, true);

        /* Child1's flock must still exclude deneb_serial_open and finish cleanly. */
        deneb_serial_transport_t blocked;
        assert(deneb_serial_open(&blocked, slave_name, 250000) != 0);
        expect_enter_progmode(master, &seq);
        expect_signature_reads(master, &seq, false);
        uint8_t p0[256] = { 0x11, 0x22, 0x33, 0x44 };
        expect_flash_read(master, seq, 0, p0, sizeof(p0), false);
        seq = (uint8_t)(seq + 2);
        uint8_t p2[256] = { 0xee, 0x55, 0xaa, 0xdd };
        expect_flash_read(master, seq, 0x0100, p2, sizeof(p2), false);
        seq = (uint8_t)(seq + 2);
        expect_leave_progmode(master, &seq, 0x00);

        collect_child(child1, out1[0],
                      "ATmega2560 application image bytes verified by readback\n", 0, true);

        /* Termios2 must be restored on shared_slave after child1 exits. */
        struct termios2 tio;
        assert(ioctl(shared_slave, TCGETS2, &tio) == 0);
        assert(tio.c_ispeed == 9600 && tio.c_ospeed == 19200);
        assert((tio.c_lflag & (ECHO | ECHONL | ECHOK)) == ECHOK);
        assert(close(shared_slave) == 0);
        assert(close(master) == 0);
    }

    /*
     * Reset GPIO release retry: fill a non-blocking reset pipe so exactly 1
     * byte remains free in its final buffer page; asserting '0' succeeds
     * immediately and fills the pipe, forcing releasing '1' to hit EAGAIN and
     * retry until the reader drains the pipe.
     */
    {
        int peer[2];
        int output[2];
        int reset_pipe[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, peer) == 0);
        assert(pipe(output) == 0);
        assert(pipe(reset_pipe) == 0);
        assert(fcntl(reset_pipe[1], F_SETFL, O_NONBLOCK) == 0);

        uint8_t fill[4096];
        memset(fill, 'X', sizeof(fill));
        size_t prefilled = 0;
        for (;;) {
            ssize_t n = write(reset_pipe[1], fill, sizeof(fill));
            if (n > 0) {
                prefilled += (size_t)n;
                continue;
            }
            assert(errno == EAGAIN || errno == EWOULDBLOCK);
            break;
        }
        assert(prefilled >= sizeof(fill));
        /* Free one full page slot and fill 4095 bytes of it, leaving 1 byte free. */
        read_exact(reset_pipe[0], fill, sizeof(fill));
        prefilled -= sizeof(fill);
        ssize_t almost = write(reset_pipe[1], fill, sizeof(fill) - 1);
        assert(almost == (ssize_t)(sizeof(fill) - 1));
        prefilled += (size_t)almost;

        int avail_before = 0;
        assert(ioctl(reset_pipe[0], FIONREAD, &avail_before) == 0);
        assert((size_t)avail_before == prefilled);

        pid_t child = fork();
        assert(child >= 0);
        if (child == 0) {
            close(peer[0]);
            close(output[0]);
            close(reset_pipe[0]);
            int reset_wr = reset_pipe[1];
            if (reset_wr <= 4) {
                reset_wr = fcntl(reset_wr, F_DUPFD_CLOEXEC, 10);
                if (reset_wr < 0)
                    _exit(126);
                close(reset_pipe[1]);
            }
            if (dup2(peer[1], STDIN_FILENO) < 0 ||
                dup2(output[1], STDOUT_FILENO) < 0 ||
                dup2(output[1], STDERR_FILENO) < 0)
                _exit(126);
            if (peer[1] != STDIN_FILENO)
                close(peer[1]);
            if (output[1] > STDERR_FILENO)
                close(output[1]);
            if (dup2(reset_wr, 4) < 0)
                _exit(126);
            if (reset_wr != 4)
                close(reset_wr);
            int image_fd = open(image_path, O_RDONLY);
            if (image_fd < 0 || dup2(image_fd, 3) < 0)
                _exit(126);
            if (image_fd != 3)
                close(image_fd);
            execl(binary, binary, "--session", "--reset", (char *)NULL);
            _exit(127);
        }
        close(peer[1]);
        close(output[1]);
        close(reset_pipe[1]);

        /* Synchronize on observed '0' assertion (+1 byte), then wait past RESET_HOLD_MS. */
        int avail_mid = 0;
        int64_t wait_deadline = monotonic_ms() + 2000;
        for (;;) {
            assert(ioctl(reset_pipe[0], FIONREAD, &avail_mid) == 0);
            if ((size_t)avail_mid >= prefilled + 1)
                break;
            assert(monotonic_ms() < wait_deadline);
            const struct timespec step = { .tv_sec = 0, .tv_nsec = 5000000L };
            assert(nanosleep(&step, NULL) == 0);
        }
        assert((size_t)avail_mid == prefilled + 1);
        const struct timespec wait_hold = { .tv_sec = 0, .tv_nsec = 30000000L };
        assert(nanosleep(&wait_hold, NULL) == 0);
        assert(ioctl(reset_pipe[0], FIONREAD, &avail_mid) == 0);
        assert((size_t)avail_mid == prefilled + 1);

        size_t drained = 0;
        while (drained < prefilled) {
            size_t chunk = prefilled - drained;
            if (chunk > sizeof(fill))
                chunk = sizeof(fill);
            read_exact(reset_pipe[0], fill, chunk);
            drained += chunk;
        }
        uint8_t levels[2] = { 0, 0 };
        read_exact(reset_pipe[0], levels, 2);
        assert(levels[0] == '0' && levels[1] == '1');
        assert(close(reset_pipe[0]) == 0);

        simulate_bootloader(peer[0], SIM_SESSION_READ_OK, -1, image_path, NULL);
        char extra = 0;
        assert(read(peer[0], &extra, 1) == 0);
        assert(close(peer[0]) == 0);
        collect_child(child, output[0],
                      "ATmega2560 application image bytes verified by readback\n", 0, true);
    }

    /* Blocking reset fd that stalls on release must hit bounded deadline and restore flags. */
    {
        int peer[2];
        int output[2];
        int reset_pipe[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, peer) == 0);
        assert(pipe(output) == 0);
        assert(pipe(reset_pipe) == 0);

        /* Pre-fill using temporary O_NONBLOCK, then restore blocking mode before exec. */
        int orig_flags = fcntl(reset_pipe[1], F_GETFL);
        assert(orig_flags >= 0 && !(orig_flags & O_NONBLOCK));
        assert(fcntl(reset_pipe[1], F_SETFL, orig_flags | O_NONBLOCK) == 0);
        uint8_t fill[4096];
        memset(fill, 'Y', sizeof(fill));
        size_t prefilled = 0;
        for (;;) {
            ssize_t n = write(reset_pipe[1], fill, sizeof(fill));
            if (n > 0) {
                prefilled += (size_t)n;
                continue;
            }
            assert(errno == EAGAIN || errno == EWOULDBLOCK);
            break;
        }
        assert(prefilled >= sizeof(fill));
        read_exact(reset_pipe[0], fill, sizeof(fill));
        prefilled -= sizeof(fill);
        ssize_t almost = write(reset_pipe[1], fill, sizeof(fill) - 1);
        assert(almost == (ssize_t)(sizeof(fill) - 1));
        prefilled += (size_t)almost;
        assert(fcntl(reset_pipe[1], F_SETFL, orig_flags) == 0);

        pid_t child = fork();
        assert(child >= 0);
        if (child == 0) {
            close(peer[0]);
            close(output[0]);
            close(reset_pipe[0]);
            int reset_wr = reset_pipe[1];
            if (reset_wr <= 4) {
                reset_wr = fcntl(reset_wr, F_DUPFD_CLOEXEC, 10);
                if (reset_wr < 0)
                    _exit(126);
                close(reset_pipe[1]);
            }
            if (dup2(peer[1], STDIN_FILENO) < 0 ||
                dup2(output[1], STDOUT_FILENO) < 0 ||
                dup2(output[1], STDERR_FILENO) < 0)
                _exit(126);
            if (peer[1] != STDIN_FILENO)
                close(peer[1]);
            if (output[1] > STDERR_FILENO)
                close(output[1]);
            if (dup2(reset_wr, 4) < 0)
                _exit(126);
            if (reset_wr != 4)
                close(reset_wr);
            int image_fd = open(image_path, O_RDONLY);
            if (image_fd < 0 || dup2(image_fd, 3) < 0)
                _exit(126);
            if (image_fd != 3)
                close(image_fd);
            execl(binary, binary, "--session", "--reset", (char *)NULL);
            _exit(127);
        }
        close(peer[1]);
        close(output[1]);

        int64_t t0 = monotonic_ms();
        collect_child(child, output[0], "Controller reset GPIO unavailable\n", 12, true);
        assert(monotonic_ms() - t0 < 2000);
        int after_flags = fcntl(reset_pipe[1], F_GETFL);
        assert(after_flags >= 0 && !(after_flags & O_NONBLOCK));

        /* Confirm '0' actually landed in the last free byte before '1' timed out. */
        int avail_after = 0;
        assert(ioctl(reset_pipe[0], FIONREAD, &avail_after) == 0);
        assert((size_t)avail_after == prefilled + 1);
        size_t drained = 0;
        while (drained < prefilled) {
            size_t chunk = prefilled - drained;
            if (chunk > sizeof(fill))
                chunk = sizeof(fill);
            read_exact(reset_pipe[0], fill, chunk);
            drained += chunk;
        }
        uint8_t asserted = 0;
        read_exact(reset_pipe[0], &asserted, 1);
        assert(asserted == '0');

        char extra = 0;
        assert(read(peer[0], &extra, 1) == 0);
        assert(close(peer[0]) == 0);
        assert(close(reset_pipe[1]) == 0);
        assert(close(reset_pipe[0]) == 0);
    }

    /* Reset release failure (EPIPE after '0') must fail closed before STK500v2 traffic. */
    {
        int peer[2];
        int output[2];
        int reset_pipe[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, peer) == 0);
        assert(pipe(output) == 0);
        assert(pipe(reset_pipe) == 0);

        pid_t child = fork();
        assert(child >= 0);
        if (child == 0) {
            close(peer[0]);
            close(output[0]);
            close(reset_pipe[0]);
            int reset_wr = reset_pipe[1];
            if (reset_wr <= 4) {
                reset_wr = fcntl(reset_wr, F_DUPFD_CLOEXEC, 10);
                if (reset_wr < 0)
                    _exit(126);
                close(reset_pipe[1]);
            }
            if (dup2(peer[1], STDIN_FILENO) < 0 ||
                dup2(output[1], STDOUT_FILENO) < 0 ||
                dup2(output[1], STDERR_FILENO) < 0)
                _exit(126);
            if (peer[1] != STDIN_FILENO)
                close(peer[1]);
            if (output[1] > STDERR_FILENO)
                close(output[1]);
            if (dup2(reset_wr, 4) < 0)
                _exit(126);
            if (reset_wr != 4)
                close(reset_wr);
            int image_fd = open(image_path, O_RDONLY);
            if (image_fd < 0 || dup2(image_fd, 3) < 0)
                _exit(126);
            if (image_fd != 3)
                close(image_fd);
            execl(binary, binary, "--session", "--reset", (char *)NULL);
            _exit(127);
        }
        close(peer[1]);
        close(output[1]);
        close(reset_pipe[1]);

        uint8_t lv0 = 0;
        read_exact(reset_pipe[0], &lv0, 1);
        assert(lv0 == '0');
        assert(close(reset_pipe[0]) == 0);

        char extra = 0;
        assert(read(peer[0], &extra, 1) == 0);
        assert(close(peer[0]) == 0);
        collect_child(child, output[0], "Controller reset GPIO unavailable\n", 12, true);
    }

    /*
     * TTY default receipt invalidation durability across retry:
     * Attempt 1 unlinks the receipt then fails parent-dir fsync (EIO -> exit 14,
     * zero flash writes, clean leave_progmode). Attempt 2 retries immediately
     * when unlink sees ENOENT; it MUST still require parent-dir fsync and block
     * programming while dir fsync fails, then succeed once dir fsync succeeds.
     */
    if (fsync_probe) {
        char probe_dir[4096];
        int dlen = snprintf(probe_dir, sizeof(probe_dir), "%s/deneb-fsync-probe-XXXXXX", tmp);
        assert(dlen > 0 && (size_t)dlen < sizeof(probe_dir));
        assert(mkdtemp(probe_dir) != NULL);

        char receipt_dir[sizeof(probe_dir) + sizeof("/receipt-dir")];
        assert(snprintf(receipt_dir, sizeof(receipt_dir), "%s/receipt-dir", probe_dir) > 0);
        assert(mkdir(receipt_dir, 0700) == 0);

        char default_receipt[sizeof(receipt_dir) + sizeof("/motion-controller-firmware.sha256")];
        assert(snprintf(default_receipt, sizeof(default_receipt),
                        "%s/motion-controller-firmware.sha256", receipt_dir) > 0);
        write_image(default_receipt, hash, strlen(hash));
        assert(deneb_motion_firmware_check_cache(image_path, default_receipt, hash) ==
               DENEB_MOTION_FW_CACHE_MATCH);

        const char *tty_default_write_args[] = { "--write-flash", NULL };
        /* Attempt 1: unlink succeeds, parent-dir fsync fails with EIO -> VERIFY_CACHE. */
        run_pty_case_ex(fsync_probe, tty_default_write_args, image_path, false, NULL,
                        probe_dir, "1", O_RDWR, false, SIM_WRITE_CACHE_FAIL,
                        "Firmware cache receipt invalidation failed\n", 14);
        struct stat st;
        assert(stat(default_receipt, &st) < 0 && errno == ENOENT);

        /* Attempt 2: receipt already absent (ENOENT), dir fsync STILL failing -> MUST block. */
        run_pty_case_ex(fsync_probe, tty_default_write_args, image_path, false, NULL,
                        probe_dir, "1", O_RDWR, false, SIM_WRITE_CACHE_FAIL,
                        "Firmware cache receipt invalidation failed\n", 14);

        /* Attempt 3: receipt absent (ENOENT), dir fsync healthy -> programs and verifies. */
        run_pty_case_ex(fsync_probe, tty_default_write_args, image_path, false, NULL,
                        probe_dir, "0", O_RDWR, false, SIM_WRITE_OK_COMPACT,
                        "ATmega2560 application image programmed and verified by readback\n", 0);

        /* Also cover absent parent directory (walks up to existing ancestor '.'). */
        assert(rmdir(receipt_dir) == 0);
        run_pty_case_ex(fsync_probe, tty_default_write_args, image_path, false, NULL,
                        probe_dir, "1", O_RDWR, false, SIM_WRITE_CACHE_FAIL,
                        "Firmware cache receipt invalidation failed\n", 14);
        run_pty_case_ex(fsync_probe, tty_default_write_args, image_path, false, NULL,
                        probe_dir, "0", O_RDWR, false, SIM_WRITE_OK_COMPACT,
                        "ATmega2560 application image programmed and verified by readback\n", 0);
        assert(rmdir(probe_dir) == 0);
    }

    assert(unlink(cache_path) == 0);
    assert(unlink(image_path) == 0);
    return 0;
}
