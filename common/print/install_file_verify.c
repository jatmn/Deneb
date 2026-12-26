/* SPDX-License-Identifier: MPL-2.0
 * Verification of USB install candidates: the signed package format rules.
 * The printer's update scan uses it with install_file_usign.c. The host
 * checkers in tools/ use it through tools/install-file-check.c.
 */
#include "install_file.h"
#include "install_file_internal.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#define METADATA_LIMIT 4096U
#define INFO_LIMIT 65536U
#define CONTROLLER_VERSION "2022.4.4"

/* The package date follows PKG_VERSION of deneb-controller-firmware. The
 * controller bytes are pinned independently of the package and the key. */
const char install_file_controller_sha256[] =
    "84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5";

static const char unsigned_reason[] =
    "invalid signature or unsigned image (including raw OpenWrt and legacy packages)";

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

static bool crc_range(int fd, uint64_t offset, uint64_t length, uint32_t *register_out)
{
    unsigned char buffer[16384];
    uint32_t crc = 0xffffffffU;
    while (length) {
        size_t n = length < sizeof(buffer) ? (size_t)length : sizeof(buffer);
        if (!install_read_at(fd, buffer, n, offset))
            return false;
        crc = deneb_crc32_update(crc, buffer, n);
        offset += n;
        length -= n;
    }
    *register_out = crc;
    return true;
}

bool install_file_version_valid(const char *text)
{
    size_t i = 0;
    for (int part = 0; part < 3; ++part) {
        size_t start = i;
        while (text[i] >= '0' && text[i] <= '9')
            ++i;
        size_t digits = i - start;
        if (!digits || digits > 6 || (digits > 1 && text[start] == '0'))
            return false;
        if (part < 2 && text[i++] != '.')
            return false;
    }
    return !text[i];
}

bool install_file_version_release(const char *version)
{
    return install_file_version_valid(version) && strcmp(version, "0.0.0");
}

bool install_file_version_test(const char *version)
{
    static const char prefix[] = "0.0.0-test+";
    if (strncmp(version, prefix, sizeof(prefix) - 1))
        return false;
    version += sizeof(prefix) - 1;
    for (int i = 0; i < 12; ++i)
        if (!((version[i] >= '0' && version[i] <= '9') || (version[i] >= 'a' && version[i] <= 'f')))
            return false;
    return !version[12] || !strcmp(version + 12, ".dirty");
}

bool install_file_read_version(const char *path, char out[INSTALL_FILE_VERSION_SIZE])
{
    char text[INSTALL_FILE_VERSION_SIZE + 1];
    out[0] = '\0';
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return false;
    struct stat st;
    ssize_t n = -1;
    /* One byte more than the limit shows a longer file. */
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size <= INSTALL_FILE_VERSION_SIZE)
        n = read(fd, text, sizeof(text));
    close(fd);
    if (n < 2 || n > INSTALL_FILE_VERSION_SIZE || text[n - 1] != '\n')
        return false;
    text[n - 1] = '\0';
    if (strlen(text) != (size_t)n - 1 || !(install_file_version_release(text) || install_file_version_test(text)))
        return false;
    memcpy(out, text, (size_t)n);
    return true;
}

int install_file_version_compare(const char *installed, const char *offered)
{
    if (!installed || !offered || !install_file_version_valid(installed) || !install_file_version_valid(offered))
        return INSTALL_FILE_VERSION_INVALID;
    for (int i = 0; i < 3; ++i) {
        char *installed_end, *offered_end;
        unsigned long old = strtoul(installed, &installed_end, 10), new = strtoul(offered, &offered_end, 10);
        if (new != old)
            return new > old ? 1 : -1;
        installed = installed_end + 1;
        offered = offered_end + 1;
    }
    return 0;
}

const char install_file_controller_version[] = CONTROLLER_VERSION;

const char *install_file_metadata(const char *os, const char *controller, char *out, size_t out_size)
{
    if (!install_file_version_valid(os) || !install_file_version_valid(controller))
        return "expected three bounded decimal version components";
    if (strcmp(controller, CONTROLLER_VERSION))
        return "wrong controller package version";
    int n = snprintf(out, out_size,
                     "{\"board\":\"ultimaker,um2-connect\",\"controller\":\"%s\",\"controller_sha256\":\"%s\","
                     "\"firmware_offset\":327680,\"firmware_size\":32702464,\"os\":\"%s\"}\n",
                     controller, install_file_controller_sha256, os);
    return n > 0 && (size_t)n < out_size ? NULL : "invalid update metadata";
}

/* Copy the first string value of a compact key. The record is checked
 * byte for byte afterwards, so this only selects what to compare with. */
static bool metadata_field(const char *record, const char *key, char *out, size_t out_size)
{
    const char *value = strstr(record, key);
    if (!value)
        return false;
    value += strlen(key);
    size_t n = 0;
    while (value[n] && value[n] != '"')
        if (++n >= out_size)
            return false;
    if (value[n] != '"')
        return false;
    memcpy(out, value, n);
    out[n] = '\0';
    return true;
}

static const char *check_metadata(const char *record, size_t length, struct install_file_report *report)
{
    char expected[METADATA_LIMIT + 1];
    if (strlen(record) != length || !metadata_field(record, "\"os\":\"", report->os, sizeof(report->os)) ||
        !metadata_field(record, "\"controller\":\"", report->controller, sizeof(report->controller)))
        return "invalid update metadata";
    const char *reason = install_file_metadata(report->os, report->controller, expected, sizeof(expected));
    if (reason)
        return reason;
    return strcmp(expected, record) ? "invalid update metadata" : NULL;
}

/* Minimal reader for the compact fwtool record. It skips one value and
 * finds a member that occurs exactly once at the top of an object. */
static const char *skip_string(const char *p, const char *end)
{
    bool escaped = false;
    for (++p; p < end; ++p) {
        if (escaped)
            escaped = false;
        else if (*p == '\\')
            escaped = true;
        else if (*p == '"')
            return p + 1;
    }
    return NULL;
}

static const char *skip_value(const char *p, const char *end, int depth)
{
    if (p >= end || depth > 8)
        return NULL;
    if (*p == '"')
        return skip_string(p, end);
    if (*p == '{' || *p == '[') {
        char close = *p == '{' ? '}' : ']';
        ++p;
        if (p < end && *p == close)
            return p + 1;
        for (;;) {
            if (close == '}') {
                if (p >= end || *p != '"' || !(p = skip_string(p, end)) || p >= end || *p++ != ':')
                    return NULL;
            }
            if (!(p = skip_value(p, end, depth + 1)) || p >= end)
                return NULL;
            if (*p == close)
                return p + 1;
            if (*p++ != ',')
                return NULL;
        }
    }
    const char *start = p;
    while (p < end && *p != ',' && *p != '}' && *p != ']')
        ++p;
    return p > start ? p : NULL;
}

/* object points at '{' of a value already known to be well formed. Find
 * a member that occurs exactly once at the top of that object. */
static bool member(const char *object, const char *end, const char *key, const char **value,
                   const char **value_end)
{
    size_t key_length = strlen(key), found = 0;
    for (const char *p = object + 1; p < end && *p != '}';) {
        const char *name_end = skip_string(p, end);
        const char *start = name_end + 1, *stop = skip_value(start, end, 1);
        if ((size_t)(name_end - p) == key_length + 2 && !memcmp(p + 1, key, key_length)) {
            ++found;
            *value = start;
            *value_end = stop;
        }
        p = *stop == ',' ? stop + 1 : stop;
    }
    return found == 1;
}

static bool member_is(const char *object, const char *end, const char *key, const char *expected)
{
    const char *value, *value_end;
    return member(object, end, key, &value, &value_end) &&
           (size_t)(value_end - value) == strlen(expected) && !memcmp(value, expected, strlen(expected));
}

static bool profile_valid(int fd, uint64_t offset, size_t length)
{
    if (!length || length > INFO_LIMIT)
        return false;
    char *json = malloc(length + 1);
    if (!json || !install_read_at(fd, json, length, offset)) {
        free(json);
        return false;
    }
    /* Remove whitespace outside strings, in place. */
    size_t out = 0;
    bool string = false, escaped = false, valid = true;
    for (size_t i = 0; i < length; ++i) {
        char c = json[i];
        if (!c) {
            valid = false;
            break;
        }
        if (string) {
            if (escaped)
                escaped = false;
            else if (c == '\\')
                escaped = true;
            else if (c == '"')
                string = false;
        } else if (c == '"') {
            string = true;
        } else if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
            continue;
        }
        json[out++] = c;
    }
    json[out] = '\0';
    const char *end = json + out, *version, *version_end;
    valid = valid && !string && out && *json == '{' && skip_value(json, end, 0) == end &&
            member_is(json, end, "metadata_version", "\"1.1\"") &&
            member_is(json, end, "compat_version", "\"1.0\"") &&
            member_is(json, end, "supported_devices", "[\"ultimaker,um2-connect\"]") &&
            member(json, end, "version", &version, &version_end) && *version == '{' &&
            member_is(version, version_end, "target", "\"ramips/mt76x8\"") &&
            member_is(version, version_end, "board", "\"ultimaker_um2-connect\"");
    free(json);
    return valid;
}

/* Same order and messages as the earlier host verify_layout: framing of
 * bytes [0, size), then the printer profile. */
const char *install_file_check_layout(int fd, uint64_t size, uint64_t *kernel_size)
{
    unsigned char header[64], trailer[16], info_header[8], fs[48];
    if (size <= 64 + 96 + 24 || size > FIRMWARE_LIMIT)
        return "outside firmware extent";
    if (!install_uimage_header(fd, size, header) || install_be32(header + 16) != 0x80000000U ||
        install_be32(header + 20) != 0x80000000U || install_be32(header + 28) != 0x05050203U)
        return "expected Linux MIPS LZMA uImage";
    if (!install_uimage_header_crc(header))
        return "uImage header CRC";
    if (!install_fwtool_trailer(fd, size, trailer))
        return "missing OpenWrt information trailer";
    uint64_t end = size - 16, info_length = install_be32(trailer + 12);
    if (info_length > size)
        return "invalid information size";
    uint64_t info = size - info_length;
    if (info <= 64 + 96 || info + 8 >= end || end - info > INFO_LIMIT)
        return "invalid information size";
    if (!install_read_at(fd, info_header, sizeof(info_header), info) ||
        memcmp(info_header, "\0\0\0\0\0\0\0\0", 8))
        return "unsupported information header";
    uint32_t crc;
    if (!crc_range(fd, 0, end, &crc) || crc != install_be32(trailer + 4))
        return "fwtool CRC";
    uint64_t kernel = install_be32(header + 12), start = 64 + kernel;
    if (!kernel || start + 96 > info)
        return "kernel extent";
    if (!crc_range(fd, 64, kernel, &crc) || (crc ^ 0xffffffffU) != install_be32(header + 24))
        return "kernel CRC";
    if (!install_read_at(fd, fs, sizeof(fs), start) || install_be32(fs) != 0x68737173U ||
        install_be32(fs + 28) != 0x04000000U)
        return "expected SquashFS 4 directly after kernel";
    uint64_t used = le32(fs + 40);
    if (install_be32(fs + 44) || used < 96 || used > info - start)
        return "filesystem extent";
    if (!profile_valid(fd, info + 8, (size_t)(end - info - 8)))
        return "printer profile required";
    if (kernel_size)
        *kernel_size = kernel;
    return NULL;
}

static enum install_file_kind refuse(struct install_file_report *report, enum install_file_kind kind,
                                     const char *reason)
{
    report->reason = reason;
    return kind;
}

static enum install_file_kind verify_deneb(int fd, uint64_t size, const struct install_file_verifier *verifier,
                                           struct install_file_report *report)
{
    uint8_t signature[64];
    char digits[17];
    if (size <= ENVELOPE || size > FIRMWARE_LIMIT)
        return refuse(report, INSTALL_FILE_WRONG_BOARD_OR_LAYOUT, "invalid update size");
    /* Authenticate before reading any supplied length, version or layout. */
    if (!verifier || !verifier->verify ||
        !install_read_at(fd, signature, sizeof(signature), size - 64) ||
        !verifier->verify(verifier->context, fd, size - 64, signature))
        return refuse(report, INSTALL_FILE_DENEB_BAD_SIGNATURE, unsigned_reason);
    if (!install_read_at(fd, digits, 16, size - ENVELOPE) || memcmp(digits + 8, "DENEB002", 8))
        return refuse(report, INSTALL_FILE_UNKNOWN, "unsupported format");
    uint64_t length = 0;
    for (int i = 0; i < 8; ++i) {
        if (digits[i] < '0' || digits[i] > '9')
            return refuse(report, INSTALL_FILE_WRONG_BOARD_OR_LAYOUT, "invalid metadata length");
        length = length * 10 + (uint64_t)(digits[i] - '0');
    }
    if (!length || length > METADATA_LIMIT || length >= size - ENVELOPE)
        return refuse(report, INSTALL_FILE_WRONG_BOARD_OR_LAYOUT, "invalid metadata extent");
    uint64_t payload = size - ENVELOPE - length;
    char metadata[METADATA_LIMIT + 1];
    if (!install_read_at(fd, metadata, (size_t)length, payload))
        return refuse(report, INSTALL_FILE_UNKNOWN, "unreadable metadata");
    metadata[length] = '\0';
    const char *reason = check_metadata(metadata, (size_t)length, report);
    if (!reason)
        reason = install_file_check_layout(fd, payload, &report->kernel_size);
    if (reason)
        return refuse(report, INSTALL_FILE_WRONG_BOARD_OR_LAYOUT, reason);
    report->payload_size = payload;
    return INSTALL_FILE_DENEB_SIGNED_VALID;
}

enum install_file_kind install_file_classify(int fd, const struct install_file_verifier *verifier,
                                             struct install_file_report *report)
{
    struct install_file_report ignored;
    if (!report)
        report = &ignored;
    memset(report, 0, sizeof(*report));
    struct stat before, after;
    if (fstat(fd, &before) || !S_ISREG(before.st_mode) || before.st_size <= 0)
        return refuse(report, INSTALL_FILE_UNKNOWN, "expected a regular file");
    uint64_t size = (uint64_t)before.st_size;
    enum install_file_kind kind = install_file_identify(fd, size);
    switch (kind) {
    case INSTALL_FILE_DENEB_UNVERIFIED:
        kind = verify_deneb(fd, size, verifier, report);
        break;
    case INSTALL_FILE_STOCK_ULTIMAKER:
        report->reason = "UltiMaker firmware identified. Return to stock requires separate confirmation.";
        break;
    case INSTALL_FILE_READ_ERROR:
        report->reason = "cannot read the file";
        break;
    default:
        report->reason = size <= ENVELOPE || size > FIRMWARE_LIMIT ? "invalid update size" : unsigned_reason;
        break;
    }
    if (fstat(fd, &after) || after.st_dev != before.st_dev || after.st_ino != before.st_ino ||
        after.st_size != before.st_size || after.st_mtim.tv_sec != before.st_mtim.tv_sec ||
        after.st_mtim.tv_nsec != before.st_mtim.tv_nsec) {
        memset(report, 0, sizeof(*report));
        return refuse(report, INSTALL_FILE_UNKNOWN, "file changed during the check");
    }
    return kind;
}
