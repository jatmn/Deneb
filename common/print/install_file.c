/* SPDX-License-Identifier: MPL-2.0
 * Content classifier for USB install candidates. It mirrors the host
 * checks in tools/check-image-update.sh and tools/check-install-layout.sh.
 * The UltiMaker identities are the size and SHA-256 values the repository
 * already records for UM2C_00100503 in tools/check-stock-recovery.sh.
 */
#include "install_file.h"
#include "sha256.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FIRMWARE_LIMIT 0x1f30000ULL /* firmware partition size */
#define ENVELOPE 80U                /* length digits, marker, signature */
#define METADATA_LIMIT 4096U
#define INFO_LIMIT 65536U
#define TAR_HEADER_LIMIT 256
/* Host tests may substitute a synthetic identity. Never ship such a build. */
#ifndef STOCK_ARCHIVE_SIZE
#define STOCK_ARCHIVE_SIZE 21263973ULL
#define STOCK_ARCHIVE_SHA256 "774632587fc8b434f78efdde01f040483d1eb4616ddb38bcf3f216e322c939c7"
#define STOCK_PAYLOAD_SIZE 21233843ULL
#define STOCK_PAYLOAD_SHA256 "064f8343140225303648b448c7c69475af84079a28fafc712a305a9717e7a2bc"
#endif
/* Same pin as controller_digest in tools/check-image-update.sh. */
static const char metadata_prefix[] =
    "{\"board\":\"ultimaker,um2-connect\",\"controller\":\"2022.4.4\","
    "\"controller_sha256\":\"84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5\","
    "\"firmware_offset\":327680,\"firmware_size\":32702464,\"os\":\"";
static const char metadata_suffix[] = "\"}\n";

static bool read_at(int fd, void *buffer, size_t length, uint64_t offset)
{
    unsigned char *out = buffer;
    while (length) {
        ssize_t n = pread(fd, out, length, (off_t)offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        out += n;
        offset += (uint64_t)n;
        length -= (size_t)n;
    }
    return true;
}

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

/* IEEE CRC-32 register, without the final inversion. */
static uint32_t crc_update(uint32_t crc, const unsigned char *data, size_t length)
{
    static const uint32_t table[16] = {
        0x00000000U, 0x1db71064U, 0x3b6e20c8U, 0x26d930acU, 0x76dc4190U, 0x6b6b51f4U,
        0x4db26158U, 0x5005713cU, 0xedb88320U, 0xf00f9344U, 0xd6d6a3e8U, 0xcb61b38cU,
        0x9b64c2b0U, 0x86d3d2d4U, 0xa00ae278U, 0xbdbdf21cU,
    };
    for (size_t i = 0; i < length; ++i) {
        crc = (crc >> 4) ^ table[(crc ^ data[i]) & 15];
        crc = (crc >> 4) ^ table[(crc ^ (data[i] >> 4)) & 15];
    }
    return crc;
}

static bool crc_range(int fd, uint64_t offset, uint64_t length, uint32_t *register_out)
{
    unsigned char buffer[4096];
    uint32_t crc = 0xffffffffU;
    while (length) {
        size_t n = length < sizeof(buffer) ? (size_t)length : sizeof(buffer);
        if (!read_at(fd, buffer, n, offset))
            return false;
        crc = crc_update(crc, buffer, n);
        offset += n;
        length -= n;
    }
    *register_out = crc;
    return true;
}

static bool sha256_matches(int fd, uint64_t length, const char *expected)
{
    unsigned char buffer[4096];
    deneb_sha256_t sha;
    deneb_sha256_init(&sha);
    for (uint64_t offset = 0; offset < length;) {
        size_t n = length - offset < sizeof(buffer) ? (size_t)(length - offset) : sizeof(buffer);
        if (!read_at(fd, buffer, n, offset))
            return false;
        deneb_sha256_update(&sha, buffer, n);
        offset += n;
    }
    uint8_t digest[32];
    char hex[65];
    deneb_sha256_final(&sha, digest);
    deneb_sha256_hex(digest, hex);
    return !strcmp(hex, expected);
}

static bool deneb_marker(int fd, uint64_t size)
{
    char marker[8];
    return size > ENVELOPE && read_at(fd, marker, sizeof(marker), size - 72) &&
           !memcmp(marker, "DENEB002", sizeof(marker));
}

static bool uimage_header(int fd, uint64_t size, unsigned char header[64])
{
    return size >= 64 && read_at(fd, header, 64, 0) && be32(header) == 0x27051956U;
}

static bool uimage_header_crc(const unsigned char header[64])
{
    unsigned char copy[64];
    memcpy(copy, header, sizeof(copy));
    memset(copy + 4, 0, 4);
    return (crc_update(0xffffffffU, copy, sizeof(copy)) ^ 0xffffffffU) == be32(header + 4);
}

static bool fwtool_trailer(int fd, uint64_t size, unsigned char trailer[16])
{
    return size >= 64 + 16 && read_at(fd, trailer, 16, size - 16) &&
           be32(trailer) == 0x46577830U && be32(trailer + 8) == 0x01000000U;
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
        if (!read_at(fd, header, sizeof(header), offset))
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
    if (deneb_marker(fd, size))
        return size > FIRMWARE_LIMIT ? INSTALL_FILE_WRONG_BOARD_OR_LAYOUT : INSTALL_FILE_DENEB_UNVERIFIED;
    if (uimage_header(fd, size, header)) {
        if (size == STOCK_PAYLOAD_SIZE)
            return INSTALL_FILE_STOCK_ULTIMAKER;
        if (size > FIRMWARE_LIMIT)
            return INSTALL_FILE_WRONG_BOARD_OR_LAYOUT;
        /* Any other complete sysupgrade image without a Deneb signature,
         * whatever board it names, is handled as raw OpenWrt and refused. */
        return uimage_header_crc(header) && fwtool_trailer(fd, size, trailer)
            ? INSTALL_FILE_RAW_OPENWRT : INSTALL_FILE_UNKNOWN;
    }
    /* The stock archive is gzip. Without inflating it, only the exact size
     * of the recorded release, confirmed later by SHA-256, identifies it. */
    if (size == STOCK_ARCHIVE_SIZE && header[0] == 0x1f && header[1] == 0x8b && header[2] == 8)
        return INSTALL_FILE_STOCK_ULTIMAKER;
    if (size >= 1024 && tar_runs_script(fd, size))
        return INSTALL_FILE_LEGACY_DENEB_PACKAGE;
    return INSTALL_FILE_UNKNOWN;
}

static bool version_valid(const char *text, size_t length)
{
    size_t i = 0;
    for (int part = 0; part < 3; ++part) {
        size_t start = i;
        while (i < length && text[i] >= '0' && text[i] <= '9')
            ++i;
        size_t digits = i - start;
        if (!digits || digits > 6 || (digits > 1 && text[start] == '0'))
            return false;
        if (part < 2) {
            if (i >= length || text[i] != '.')
                return false;
            ++i;
        }
    }
    return i == length;
}

/* The signed metadata must be the exact canonical record the builder writes. */
static bool metadata_valid(const char *metadata, size_t length)
{
    size_t prefix = sizeof(metadata_prefix) - 1, suffix = sizeof(metadata_suffix) - 1;
    return length > prefix + suffix && !memcmp(metadata, metadata_prefix, prefix) &&
           !memcmp(metadata + length - suffix, metadata_suffix, suffix) &&
           version_valid(metadata + prefix, length - prefix - suffix);
}

/* The fwtool record is already covered by the Deneb signature. Remove
 * whitespace outside strings and require the printer profile fields. */
static bool profile_valid(int fd, uint64_t offset, size_t length)
{
    if (!length || length > INFO_LIMIT)
        return false;
    /* Compact in place. Keep the record off small worker stacks. */
    char *compact = malloc(length + 1);
    if (!compact || !read_at(fd, compact, length, offset)) {
        free(compact);
        return false;
    }
    size_t out = 0;
    bool string = false, escaped = false, valid = true;
    for (size_t i = 0; i < length && valid; ++i) {
        char c = compact[i];
        if (!c) {
            valid = false;
            break;
        }
        if (string) {
            escaped = !escaped && c == '\\';
            if (!escaped && c == '"')
                string = false;
        } else if (c == '"') {
            string = true;
        } else if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
            continue;
        }
        compact[out++] = c;
    }
    compact[out] = '\0';
    static const char *const required[] = {
        "\"metadata_version\":\"1.1\"", "\"compat_version\":\"1.0\"",
        "\"supported_devices\":[\"ultimaker,um2-connect\"]",
        "\"target\":\"ramips/mt76x8\"", "\"board\":\"ultimaker_um2-connect\"",
    };
    valid = valid && !string && out >= 2 && compact[0] == '{' && compact[out - 1] == '}';
    for (size_t i = 0; valid && i < sizeof(required) / sizeof(*required); ++i)
        valid = strstr(compact, required[i]) != NULL;
    free(compact);
    return valid;
}

/* Same order and limits as verify_layout in tools/check-install-layout.sh,
 * applied to payload bytes [0, size). The controller file inside SquashFS
 * is bound only by the signed metadata here. */
static bool layout_valid(int fd, uint64_t size)
{
    unsigned char header[64], trailer[16], info_header[8], fs[48];
    if (size <= 64 + 96 + 24 || size > FIRMWARE_LIMIT || !uimage_header(fd, size, header) ||
        be32(header + 16) != 0x80000000U || be32(header + 20) != 0x80000000U ||
        be32(header + 28) != 0x05050203U || !uimage_header_crc(header) ||
        !fwtool_trailer(fd, size, trailer))
        return false;
    uint64_t end = size - 16, info_length = be32(trailer + 12);
    if (info_length > size)
        return false;
    uint64_t info = size - info_length;
    uint32_t crc;
    if (info <= 64 + 96 || info + 8 >= end || end - info > INFO_LIMIT ||
        !read_at(fd, info_header, sizeof(info_header), info) ||
        memcmp(info_header, "\0\0\0\0\0\0\0\0", 8) || !crc_range(fd, 0, end, &crc) ||
        crc != be32(trailer + 4))
        return false;
    uint64_t kernel = be32(header + 12), start = 64 + kernel;
    if (!kernel || start + 96 > info || !crc_range(fd, 64, kernel, &crc) ||
        (crc ^ 0xffffffffU) != be32(header + 24) || !read_at(fd, fs, sizeof(fs), start) ||
        be32(fs) != 0x68737173U || be32(fs + 28) != 0x04000000U || be32(fs + 44))
        return false;
    uint64_t used = le32(fs + 40);
    return used >= 96 && used <= info - start && profile_valid(fd, info + 8, (size_t)(end - info - 8));
}

static enum install_file_kind verify_deneb(int fd, uint64_t size, const struct install_file_verifier *verifier)
{
    uint8_t signature[64];
    char digits[17];
    if (size <= ENVELOPE || size > FIRMWARE_LIMIT)
        return INSTALL_FILE_WRONG_BOARD_OR_LAYOUT;
    /* Authenticate before reading any supplied length, version or layout. */
    if (!verifier || !verifier->verify || !read_at(fd, signature, sizeof(signature), size - 64) ||
        !verifier->verify(verifier->context, fd, size - 64, signature))
        return INSTALL_FILE_DENEB_BAD_SIGNATURE;
    if (!read_at(fd, digits, 16, size - ENVELOPE) || memcmp(digits + 8, "DENEB002", 8))
        return INSTALL_FILE_UNKNOWN;
    uint64_t length = 0;
    for (int i = 0; i < 8; ++i) {
        if (digits[i] < '0' || digits[i] > '9')
            return INSTALL_FILE_WRONG_BOARD_OR_LAYOUT;
        length = length * 10 + (uint64_t)(digits[i] - '0');
    }
    if (!length || length > METADATA_LIMIT || length >= size - ENVELOPE)
        return INSTALL_FILE_WRONG_BOARD_OR_LAYOUT;
    uint64_t payload = size - ENVELOPE - length;
    char metadata[METADATA_LIMIT];
    if (!read_at(fd, metadata, (size_t)length, payload) || !metadata_valid(metadata, (size_t)length) ||
        !layout_valid(fd, payload))
        return INSTALL_FILE_WRONG_BOARD_OR_LAYOUT;
    return INSTALL_FILE_DENEB_SIGNED_VALID;
}

enum install_file_kind install_file_verify(int fd, uint64_t size, enum install_file_kind identified,
                                           const struct install_file_verifier *verifier)
{
    switch (identified) {
    case INSTALL_FILE_DENEB_UNVERIFIED:
        return verify_deneb(fd, size, verifier);
    case INSTALL_FILE_STOCK_ULTIMAKER:
        if (size == STOCK_ARCHIVE_SIZE && sha256_matches(fd, size, STOCK_ARCHIVE_SHA256))
            return INSTALL_FILE_STOCK_ULTIMAKER;
        if (size == STOCK_PAYLOAD_SIZE && sha256_matches(fd, size, STOCK_PAYLOAD_SHA256))
            return INSTALL_FILE_STOCK_ULTIMAKER;
        return INSTALL_FILE_UNKNOWN;
    case INSTALL_FILE_DENEB_SIGNED_VALID:
    case INSTALL_FILE_DENEB_BAD_SIGNATURE:
    case INSTALL_FILE_KINDS:
        return INSTALL_FILE_UNKNOWN; /* not an identification result */
    default:
        return identified;
    }
}

enum install_file_kind install_file_classify(int fd, const struct install_file_verifier *verifier)
{
    struct stat before, after;
    if (fstat(fd, &before) || !S_ISREG(before.st_mode) || before.st_size <= 0)
        return INSTALL_FILE_UNKNOWN;
    uint64_t size = (uint64_t)before.st_size;
    enum install_file_kind kind = install_file_verify(fd, size, install_file_identify(fd, size), verifier);
    if (fstat(fd, &after) || after.st_dev != before.st_dev || after.st_ino != before.st_ino ||
        after.st_size != before.st_size || after.st_mtim.tv_sec != before.st_mtim.tv_sec ||
        after.st_mtim.tv_nsec != before.st_mtim.tv_nsec)
        return INSTALL_FILE_UNKNOWN;
    return kind;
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
    };
    return (unsigned)kind < INSTALL_FILE_KINDS ? names[kind] : "unknown";
}
