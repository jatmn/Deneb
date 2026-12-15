/* SPDX-License-Identifier: MPL-2.0
 * Identification of USB install candidates by content. This is the part
 * the printer build carries. Verification lives in install_file_verify.c.
 * The UltiMaker identities are the size and SHA-256 values the repository
 * already records for UM2C_00100503 in tools/check-stock-recovery.sh.
 */
#include "install_file.h"
#include "install_file_internal.h"
#include "sha256.h"

#define TAR_HEADER_LIMIT 256
/* Host tests may substitute a synthetic identity. Never ship such a build. */
#ifndef STOCK_ARCHIVE_SIZE
#define STOCK_ARCHIVE_SIZE 21263973ULL
#define STOCK_ARCHIVE_SHA256 "774632587fc8b434f78efdde01f040483d1eb4616ddb38bcf3f216e322c939c7"
#define STOCK_PAYLOAD_SIZE 21233843ULL
#define STOCK_PAYLOAD_SHA256 "064f8343140225303648b448c7c69475af84079a28fafc712a305a9717e7a2bc"
#endif

/* The whole file must be readable: a read error is reported, never taken
 * as a different file, so it cannot hide the UltiMaker warning. */
static enum install_file_kind stock_digest(int fd, uint64_t length, const char *expected)
{
    unsigned char buffer[16384];
    deneb_sha256_t sha;
    deneb_sha256_init(&sha);
    for (uint64_t offset = 0; offset < length;) {
        size_t n = length - offset < sizeof(buffer) ? (size_t)(length - offset) : sizeof(buffer);
        if (!install_read_at(fd, buffer, n, offset))
            return INSTALL_FILE_READ_ERROR;
        deneb_sha256_update(&sha, buffer, n);
        offset += n;
    }
    uint8_t digest[32];
    char hex[65];
    deneb_sha256_final(&sha, digest);
    deneb_sha256_hex(digest, hex);
    return strcmp(hex, expected) ? INSTALL_FILE_UNKNOWN : INSTALL_FILE_STOCK_ULTIMAKER;
}

static bool octal_field(const unsigned char *field, size_t length, uint64_t *value)
{
    size_t i = 0;
    *value = 0;
    while (i < length && field[i] == ' ')
        ++i;
    size_t digits = 0;
    for (; i < length && field[i] >= '0' && field[i] <= '7'; ++i, ++digits) {
        if (*value >> 60)
            return false;
        *value = *value << 3 | (uint64_t)(field[i] - '0');
    }
    for (; i < length; ++i)
        if (field[i] != ' ' && field[i] != '\0')
            return false;
    return digits > 0;
}

/* Walk tar headers without reading any member data. Old .deneb packages
 * and the stock-menu first-install archive both run a root update.sh. */
static bool tar_runs_script(int fd, uint64_t size)
{
    unsigned char header[512];
    uint64_t offset = 0;
    for (int count = 0; count < TAR_HEADER_LIMIT && offset + sizeof(header) <= size; ++count) {
        if (!install_read_at(fd, header, sizeof(header), offset))
            return false;
        if (memcmp(header + 257, "ustar", 5))
            return false;
        uint64_t stored, length, sum = 0;
        if (!octal_field(header + 148, 8, &stored) || !octal_field(header + 124, 12, &length))
            return false;
        for (size_t i = 0; i < sizeof(header); ++i)
            sum += i >= 148 && i < 156 ? ' ' : header[i];
        if (sum != stored)
            return false;
        char type = (char)header[156];
        if ((type == '0' || type == '\0') && header[99] == '\0' &&
            (!strcmp((const char *)header, "update.sh") || !strcmp((const char *)header, "./update.sh")))
            return true;
        uint64_t blocks = (length + 511) / 512;
        if (blocks > (size - offset) / 512)
            return false;
        offset += 512 + blocks * 512;
    }
    return false;
}

enum install_file_kind install_file_identify(int fd, uint64_t size)
{
    unsigned char header[64] = {0}, trailer[16];
    if (install_deneb_marker(fd, size))
        return size > FIRMWARE_LIMIT ? INSTALL_FILE_WRONG_BOARD_OR_LAYOUT : INSTALL_FILE_DENEB_UNVERIFIED;
    /* At a recorded UltiMaker size, an unreadable header is a read error. */
    if ((size == STOCK_PAYLOAD_SIZE || size == STOCK_ARCHIVE_SIZE) && !install_read_at(fd, header, 64, 0))
        return INSTALL_FILE_READ_ERROR;
    if (install_uimage_header(fd, size, header)) {
        /* The recorded stock omega2.bin: same size and the whole digest. */
        if (size == STOCK_PAYLOAD_SIZE)
            return stock_digest(fd, size, STOCK_PAYLOAD_SHA256);
        if (size > FIRMWARE_LIMIT)
            return INSTALL_FILE_WRONG_BOARD_OR_LAYOUT;
        /* Any other complete sysupgrade image without a Deneb signature,
         * whatever board it names, is handled as raw OpenWrt and refused. */
        return install_uimage_header_crc(header) && install_fwtool_trailer(fd, size, trailer)
            ? INSTALL_FILE_RAW_OPENWRT : INSTALL_FILE_UNKNOWN;
    }
    /* The stock download is gzip, and it is never inflated here. Its exact
     * size and gzip magic select it, and only the full digest confirms it. */
    if (size == STOCK_ARCHIVE_SIZE && header[0] == 0x1f && header[1] == 0x8b && header[2] == 8)
        return stock_digest(fd, size, STOCK_ARCHIVE_SHA256);
    if (size >= 1024 && tar_runs_script(fd, size))
        return INSTALL_FILE_LEGACY_DENEB_PACKAGE;
    return INSTALL_FILE_UNKNOWN;
}

const char *install_file_kind_name(enum install_file_kind kind)
{
    static const char *const names[INSTALL_FILE_KINDS] = {
        [INSTALL_FILE_UNKNOWN] = "unknown",
        [INSTALL_FILE_DENEB_UNVERIFIED] = "deneb-unverified",
        [INSTALL_FILE_DENEB_SIGNED_VALID] = "deneb-signed-valid",
        [INSTALL_FILE_DENEB_BAD_SIGNATURE] = "deneb-bad-signature",
        [INSTALL_FILE_WRONG_BOARD_OR_LAYOUT] = "wrong-board-or-layout",
        [INSTALL_FILE_STOCK_ULTIMAKER] = "stock-ultimaker",
        [INSTALL_FILE_RAW_OPENWRT] = "raw-openwrt",
        [INSTALL_FILE_LEGACY_DENEB_PACKAGE] = "legacy-deneb-package",
        [INSTALL_FILE_READ_ERROR] = "read-error",
    };
    return (unsigned)kind < INSTALL_FILE_KINDS ? names[kind] : "unknown";
}
