/* SPDX-License-Identifier: MPL-2.0
 * Synthetic fixtures only. No UltiMaker content: the stock identity build
 * substitutes a made-up size and digest for the recorded release values.
 */
#undef NDEBUG
#include <errno.h>
#include <sys/types.h>
#include <unistd.h>

/* Fail reads on one descriptor that reach past fail_from, to model a stick
 * that stops answering partway through a file. */
static int fail_fd = -1;
static off_t fail_from;
static ssize_t test_pread(int fd, void *buffer, size_t length, off_t offset)
{
    if (fd == fail_fd && offset + (off_t)length > fail_from) {
        errno = EIO;
        return -1;
    }
    return pread(fd, buffer, length, offset);
}
#define pread test_pread
#include "../../common/print/install_file.c"
#include "../../common/print/install_file_verify.c"
#include "../../common/print/install_file_usign.c"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>

static unsigned char *data;
static size_t used, capacity;

static void reset(void) { used = 0; }

static void put(const void *bytes, size_t length)
{
    if (used + length > capacity) {
        capacity = (used + length) * 2;
        data = realloc(data, capacity);
        assert(data);
    }
    memcpy(data + used, bytes, length);
    used += length;
}

static void put_be32(uint32_t value)
{
    unsigned char b[4] = {value >> 24, value >> 16, value >> 8, value};
    put(b, 4);
}

static void set_be32(size_t offset, uint32_t value)
{
    unsigned char b[4] = {value >> 24, value >> 16, value >> 8, value};
    memcpy(data + offset, b, 4);
}

/* Independent bitwise CRC-32, so the classifier's table is checked too. */
static uint32_t crc32_ieee(const unsigned char *p, size_t length)
{
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0; i < length; ++i) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = crc >> 1 ^ (crc & 1 ? 0xedb88320U : 0);
    }
    return crc ^ 0xffffffffU;
}

/* Same layout as fixture() in tools/rehearse-install-selftest.sh, with the
 * given fwtool information record. */
static void payload_profile(const char *json)
{
    static const unsigned char kernel[] = "fake";
    reset();
    put_be32(0x27051956U);
    put_be32(0);
    put_be32(0);
    put_be32(4);
    put_be32(0x80000000U);
    put_be32(0x80000000U);
    put_be32(crc32_ieee(kernel, 4));
    put_be32(0x05050203U);
    put("\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 32);
    set_be32(4, crc32_ieee(data, 64));
    put(kernel, 4);
    unsigned char fs[96] = "hsqs";
    fs[28] = 4;
    fs[40] = 96;
    put(fs, sizeof(fs));
    size_t info = used;
    put("\0\0\0\0\0\0\0\0", 8);
    put(json, strlen(json));
    size_t record = used - info;
    put("FWx0", 4);
    put_be32(0);
    put_be32(0x01000000U);
    put_be32((uint32_t)record + 16);
    set_be32(used - 12, crc32_ieee(data, used - 16) ^ 0xffffffffU);
}

static void payload(const char *board)
{
    char json[256];
    snprintf(json, sizeof(json),
             "{ \"metadata_version\": \"1.1\", \"compat_version\": \"1.0\",\n"
             "  \"supported_devices\": [ \"ultimaker,um2-connect\" ],\n"
             "  \"version\": { \"target\": \"ramips/mt76x8\", \"board\": \"%s\" } }\n", board);
    payload_profile(json);
}

static const char key[] = "test-key";

/* The fake signature binds the signed bytes and a key label. It stands in
 * for Ed25519 only to check that the classifier asks before parsing. */
static void sign_bytes(const unsigned char *bytes, size_t length, const char *label, uint8_t out[64])
{
    deneb_sha256_t sha;
    deneb_sha256_init(&sha);
    deneb_sha256_update(&sha, bytes, length);
    deneb_sha256_final(&sha, out);
    memset(out + 32, 0, 32);
    memcpy(out + 32, label, strlen(label));
}

static int verify_calls;
static bool verify_fake(void *context, int fd, uint64_t length, const uint8_t signature[64])
{
    ++verify_calls;
    unsigned char *copy = malloc(length ? length : 1);
    assert(copy);
    bool ok = install_read_at(fd, copy, length, 0);
    uint8_t expected[64];
    sign_bytes(copy, length, context, expected);
    free(copy);
    return ok && !memcmp(expected, signature, 64);
}
static const struct install_file_verifier trusted = {verify_fake, (void *)key};
static const struct install_file_verifier other_key = {verify_fake, (void *)"other-key"};

static void envelope_with(const char *metadata, const char *digits)
{
    put(metadata, strlen(metadata));
    char length[21];
    snprintf(length, sizeof(length), "%08zu", strlen(metadata));
    put(digits ? digits : length, 8);
    put("DENEB002", 8);
    uint8_t signature[64];
    sign_bytes(data, used, key, signature);
    put(signature, 64);
}

static const char *metadata_for(const char *board, const char *os, const char *controller)
{
    static char text[512];
    snprintf(text, sizeof(text),
             "{\"board\":\"%s\",\"controller\":\"%s\",\"controller_sha256\":"
             "\"84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5\","
             "\"firmware_offset\":327680,\"firmware_size\":32702464,\"os\":\"%s\"}\n",
             board, controller, os);
    return text;
}

static void signed_update(const char *fw_board, const char *board, const char *os, const char *controller)
{
    payload(fw_board);
    envelope_with(metadata_for(board, os, controller), NULL);
}

static int write_file(const char *name, const unsigned char *bytes, size_t length)
{
    int fd = open(name, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    assert(fd >= 0 && write(fd, bytes, length) == (ssize_t)length);
    return fd;
}

static enum install_file_kind identify_named(const char *name)
{
    int fd = open(name, O_RDONLY | O_CLOEXEC);
    struct stat st;
    assert(fd >= 0 && !fstat(fd, &st));
    enum install_file_kind kind = install_file_identify(fd, (uint64_t)st.st_size);
    assert(!close(fd));
    return kind;
}

static enum install_file_kind classify_named(const char *name, const struct install_file_verifier *verifier)
{
    int fd = open(name, O_RDONLY | O_CLOEXEC);
    assert(fd >= 0);
    enum install_file_kind kind = install_file_classify(fd, verifier, NULL);
    assert(!close(fd));
    return kind;
}

static void expect(const char *name, enum install_file_kind identified, enum install_file_kind final)
{
    enum install_file_kind kind = identify_named(name);
    if (kind != identified)
        fprintf(stderr, "%s: identified %s\n", name, install_file_kind_name(kind));
    assert(kind == identified);
    kind = classify_named(name, &trusted);
    if (kind != final)
        fprintf(stderr, "%s: classified %s\n", name, install_file_kind_name(kind));
    assert(kind == final);
}

static void store(const char *name)
{
    assert(!close(write_file(name, data, used)));
}

/* Sparse file: the content beyond the written bytes reads as zeros. */
static void store_sparse(const char *name, uint64_t size, const void *head, size_t head_length,
                         const void *tail, size_t tail_length, uint64_t tail_offset)
{
    int fd = write_file(name, head, head_length);
    assert(!ftruncate(fd, (off_t)size));
    if (tail)
        assert(pwrite(fd, tail, tail_length, (off_t)tail_offset) == (ssize_t)tail_length);
    assert(!close(fd));
}

static void tar_member(const char *name, char type, size_t size, bool gnu, bool corrupt)
{
    unsigned char header[512] = {0};
    memcpy(header, name, strlen(name));
    snprintf((char *)header + 100, 8, "%07o", 0644);
    snprintf((char *)header + 108, 8, "%07o", 0);
    snprintf((char *)header + 116, 8, "%07o", 0);
    snprintf((char *)header + 124, 12, "%011zo", size);
    snprintf((char *)header + 136, 12, "%011o", 0);
    header[156] = (unsigned char)type;
    memcpy(header + 257, gnu ? "ustar  " : "ustar\00000", 8);
    memset(header + 148, ' ', 8);
    unsigned sum = 0;
    for (size_t i = 0; i < sizeof(header); ++i)
        sum += header[i];
    snprintf((char *)header + 148, 8, "%06o", corrupt ? sum + 1 : sum);
    put(header, sizeof(header));
    unsigned char block[512] = {0};
    for (size_t left = size; left; left -= left < 512 ? left : 512)
        put(block, 512);
}

static void tar_end(void)
{
    static const unsigned char zero[1024];
    put(zero, sizeof(zero));
}

static void check_crc(void)
{
    assert((install_crc_update(0xffffffffU, (const unsigned char *)"123456789", 9) ^ 0xffffffffU) == 0xcbf43926U);
}

static void check_deneb(void)
{
    signed_update("ultimaker_um2-connect", "ultimaker,um2-connect", "1.10.0", "2022.4.4");
    store("update.deneb");
    expect("update.deneb", INSTALL_FILE_DENEB_UNVERIFIED, INSTALL_FILE_DENEB_SIGNED_VALID);
    /* A correct file with an unrelated name. */
    store("holiday-photos.jpg");
    expect("holiday-photos.jpg", INSTALL_FILE_DENEB_UNVERIFIED, INSTALL_FILE_DENEB_SIGNED_VALID);
    assert(classify_named("update.deneb", NULL) == INSTALL_FILE_DENEB_BAD_SIGNATURE);
    assert(classify_named("update.deneb", &other_key) == INSTALL_FILE_DENEB_BAD_SIGNATURE);

    /* The identification pass never asks for a signature. */
    verify_calls = 0;
    assert(identify_named("update.deneb") == INSTALL_FILE_DENEB_UNVERIFIED && !verify_calls);

    /* Damage anywhere in the signed bytes, including metadata digits. */
    size_t offsets[] = {0, 40, 64, 100, used - 81, used - 76, used - 72, used - 1};
    unsigned char *original = malloc(used);
    assert(original);
    memcpy(original, data, used);
    for (size_t i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i) {
        data[offsets[i]] ^= 1;
        store("damaged.deneb");
        assert(classify_named("damaged.deneb", &trusted) ==
               (offsets[i] == used - 72 ? INSTALL_FILE_UNKNOWN : INSTALL_FILE_DENEB_BAD_SIGNATURE));
        memcpy(data, original, used);
    }
    free(original);

    /* An unsigned envelope with an absurd length still fails on its
     * signature first. Nothing else is parsed. */
    payload("ultimaker_um2-connect");
    envelope_with(metadata_for("ultimaker,um2-connect", "1.10.0", "2022.4.4"), "99999999");
    data[used - 1] ^= 1;
    store("bad-length.deneb");
    verify_calls = 0;
    assert(classify_named("bad-length.deneb", &trusted) == INSTALL_FILE_DENEB_BAD_SIGNATURE);
    assert(verify_calls == 1);
    data[used - 1] ^= 1;
    store("bad-length.deneb");
    expect("bad-length.deneb", INSTALL_FILE_DENEB_UNVERIFIED, INSTALL_FILE_WRONG_BOARD_OR_LAYOUT);

    /* Signed, but not for this printer, version format or controller. */
    const char *wrong[][4] = {
        {"ultimaker_um2-connect", "onion,omega2p", "1.10.0", "2022.4.4"},
        {"onion_omega2p", "ultimaker,um2-connect", "1.10.0", "2022.4.4"},
        {"ultimaker_um2-connect", "ultimaker,um2-connect", "01.2.3", "2022.4.4"},
        {"ultimaker_um2-connect", "ultimaker,um2-connect", "1.2", "2022.4.4"},
        {"ultimaker_um2-connect", "ultimaker,um2-connect", "1.10.0", "2022.4.5"},
    };
    for (size_t i = 0; i < sizeof(wrong) / sizeof(*wrong); ++i) {
        signed_update(wrong[i][0], wrong[i][1], wrong[i][2], wrong[i][3]);
        store("wrong.deneb");
        expect("wrong.deneb", INSTALL_FILE_DENEB_UNVERIFIED, INSTALL_FILE_WRONG_BOARD_OR_LAYOUT);
    }

    /* Signed payload damage, each resealed so that only one check fails:
     * header CRC, kernel CRC, the fwtool CRC itself, SquashFS magic,
     * version and size, and a kernel extent past the filesystem. */
    const struct { size_t offset; bool header, fwtool; } damage[] = {
        {35, false, true}, {64, true, true}, {0, true, false}, {68, true, true},
        {68 + 28, true, true}, {68 + 44, true, true}, {15, true, true},
    };
    for (size_t i = 0; i < sizeof(damage) / sizeof(*damage); ++i) {
        payload("ultimaker_um2-connect");
        if (damage[i].fwtool)
            data[damage[i].offset] ^= damage[i].offset == 15 ? 0x40 : 1;
        else
            data[used - 12] ^= 1;
        if (damage[i].header) {
            memset(data + 4, 0, 4);
            set_be32(4, crc32_ieee(data, 64));
        }
        if (damage[i].fwtool)
            set_be32(used - 12, crc32_ieee(data, used - 16) ^ 0xffffffffU);
        envelope_with(metadata_for("ultimaker,um2-connect", "1.10.0", "2022.4.4"), NULL);
        store("layout.deneb");
        expect("layout.deneb", INSTALL_FILE_DENEB_UNVERIFIED, INSTALL_FILE_WRONG_BOARD_OR_LAYOUT);
    }

    /* Truncated: the envelope is gone and so is the fwtool trailer. */
    signed_update("ultimaker_um2-connect", "ultimaker,um2-connect", "1.10.0", "2022.4.4");
    used -= 10;
    store("truncated.deneb");
    expect("truncated.deneb", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);
    used = 79;
    store("short.deneb");
    expect("short.deneb", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);

    /* Oversized: larger than the firmware partition. Only the trailer is read. */
    signed_update("ultimaker_um2-connect", "ultimaker,um2-connect", "1.10.0", "2022.4.4");
    store_sparse("oversized.deneb", FIRMWARE_LIMIT + 1, data, 64, data + used - 80, 80,
                 FIRMWARE_LIMIT + 1 - 80);
    verify_calls = 0;
    expect("oversized.deneb", INSTALL_FILE_WRONG_BOARD_OR_LAYOUT, INSTALL_FILE_WRONG_BOARD_OR_LAYOUT);
    assert(!verify_calls);
}

static const char *classify_reason(const char *name, struct install_file_report *report)
{
    int fd = open(name, O_RDONLY | O_CLOEXEC);
    assert(fd >= 0);
    install_file_classify(fd, &trusted, report);
    assert(!close(fd));
    return report->reason ? report->reason : "";
}

/* The host shell checkers print these reasons and their selftests match
 * them, so keep them stable. */
static void check_report(void)
{
    struct install_file_report report;
    signed_update("ultimaker_um2-connect", "ultimaker,um2-connect", "1.10.0", "2022.4.4");
    size_t signed_payload = used - 80 - strlen(metadata_for("ultimaker,um2-connect", "1.10.0", "2022.4.4"));
    store("update.deneb");
    assert(!*classify_reason("update.deneb", &report));
    assert(report.payload_size == signed_payload && report.kernel_size == 4);
    assert(!strcmp(report.os, "1.10.0") && !strcmp(report.controller, "2022.4.4"));

    data[0] ^= 1;
    store("update.deneb");
    assert(strstr(classify_reason("update.deneb", &report), "invalid signature"));
    assert(!report.payload_size && !*report.os);

    const struct { const char *fw, *board, *os, *controller, *reason; } wrong[] = {
        {"ultimaker_um2-connect", "onion,omega2p", "1.10.0", "2022.4.4", "invalid update metadata"},
        {"ultimaker_um2-connect", "ultimaker,um2-connect", "01.2.3", "2022.4.4", "version components"},
        {"ultimaker_um2-connect", "ultimaker,um2-connect", "1.10.0", "2022.4.5", "controller package version"},
        {"onion_omega2p", "ultimaker,um2-connect", "1.10.0", "2022.4.4", "printer profile required"},
    };
    for (size_t i = 0; i < sizeof(wrong) / sizeof(*wrong); ++i) {
        signed_update(wrong[i].fw, wrong[i].board, wrong[i].os, wrong[i].controller);
        store("wrong.deneb");
        assert(strstr(classify_reason("wrong.deneb", &report), wrong[i].reason));
    }
    /* A second "os" member ahead of the real one is not the canonical record. */
    payload("ultimaker_um2-connect");
    char duplicate[512] = "{\"os\":\"1.0.0\",";
    strcat(duplicate, metadata_for("ultimaker,um2-connect", "1.10.0", "2022.4.4") + 1);
    envelope_with(duplicate, NULL);
    store("duplicate.deneb");
    assert(!strcmp(classify_reason("duplicate.deneb", &report), "invalid update metadata"));

    reset();
    put("x", 1);
    store("tiny.bin");
    assert(!strcmp(classify_reason("tiny.bin", &report), "invalid update size"));

    char record[512];
    assert(!install_file_metadata("1.10.0", "2022.4.4", record, sizeof(record)));
    assert(!strcmp(record, metadata_for("ultimaker,um2-connect", "1.10.0", "2022.4.4")));
    assert(strstr(install_file_metadata("1.2", "2022.4.4", record, sizeof(record)), "version components"));
    assert(strstr(install_file_metadata("1.0.0", "2022.04.4", record, sizeof(record)), "version components"));
    assert(strstr(install_file_metadata("1.0.0", "2022.4.5", record, sizeof(record)), "controller package"));
    assert(install_file_metadata("1.0.0", "2022.4.4", record, 10));
}

static const char *profile_reason(const char *json)
{
    payload_profile(json);
    store("profile.bin");
    int fd = open("profile.bin", O_RDONLY | O_CLOEXEC);
    assert(fd >= 0);
    const char *reason = install_file_check_layout(fd, used, NULL);
    assert(!close(fd));
    return reason;
}

/* The fwtool record is read as JSON: whitespace inside strings, escaped
 * quotes and backslashes, member order and extra members are all valid. */
static void check_profile(void)
{
    static const char *const valid[] = {
        "{\"metadata_version\":\"1.1\",\"compat_version\":\"1.0\",\"supported_devices\":"
        "[\"ultimaker,um2-connect\"],\"version\":{\"target\":\"ramips/mt76x8\",\"board\":\"ultimaker_um2-connect\"}}",
        /* An escaped quote, then spaced members that must still be found. */
        "{ \"note\": \"a \\\" b , \\\"x\\\" : 1\",\n  \"metadata_version\": \"1.1\", \"compat_version\": \"1.0\",\n"
        "  \"supported_devices\": [ \"ultimaker,um2-connect\" ],\n"
        "  \"version\": { \"target\": \"ramips/mt76x8\", \"board\": \"ultimaker_um2-connect\" } }\n",
        /* A string ending in an escaped backslash closes normally. */
        "{\"note\":\"dir\\\\\", \"version\":{\"dist\":\"OpenWrt\", \"board\":\"ultimaker_um2-connect\","
        " \"target\":\"ramips/mt76x8\"}, \"supported_devices\":[\"ultimaker,um2-connect\"],"
        " \"compat_version\":\"1.0\", \"metadata_version\":\"1.1\", \"n\": [1, {\"a\": null}]}",
    };
    for (size_t i = 0; i < sizeof(valid) / sizeof(*valid); ++i) {
        const char *reason = profile_reason(valid[i]);
        if (reason)
            fprintf(stderr, "profile %zu: %s\n", i, reason);
        assert(!reason);
    }
    static const char *const refused[] = {
        /* Required members only inside a string or a nested object. */
        "{\"note\":\"\\\"metadata_version\\\": \\\"1.1\\\"\",\"compat_version\":\"1.0\",\"supported_devices\":"
        "[\"ultimaker,um2-connect\"],\"version\":{\"target\":\"ramips/mt76x8\",\"board\":\"ultimaker_um2-connect\"}}",
        "{\"x\":{\"metadata_version\":\"1.1\"},\"compat_version\":\"1.0\",\"supported_devices\":"
        "[\"ultimaker,um2-connect\"],\"version\":{\"target\":\"ramips/mt76x8\",\"board\":\"ultimaker_um2-connect\"}}",
        /* A duplicate member, whichever value comes last. */
        "{\"metadata_version\":\"1.0\",\"metadata_version\":\"1.1\",\"compat_version\":\"1.0\",\"supported_devices\":"
        "[\"ultimaker,um2-connect\"],\"version\":{\"target\":\"ramips/mt76x8\",\"board\":\"ultimaker_um2-connect\"}}",
        /* An unescaped quote ends the string early; an open string never ends. */
        "{\"note\":\"a \" b\",\"metadata_version\":\"1.1\",\"compat_version\":\"1.0\",\"supported_devices\":"
        "[\"ultimaker,um2-connect\"],\"version\":{\"target\":\"ramips/mt76x8\",\"board\":\"ultimaker_um2-connect\"}}",
        "{\"note\":\"a \\\"}",
        /* Two values, or trailing text. */
        "{\"metadata_version\":\"1.1\",\"compat_version\":\"1.0\",\"supported_devices\":"
        "[\"ultimaker,um2-connect\"],\"version\":{\"target\":\"ramips/mt76x8\",\"board\":\"ultimaker_um2-connect\"}}{}",
        "[]",
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i) {
        const char *reason = profile_reason(refused[i]);
        if (!reason || strcmp(reason, "printer profile required"))
            fprintf(stderr, "refused profile %zu: %s\n", i, reason ? reason : "accepted");
        assert(reason && !strcmp(reason, "printer profile required"));
    }
}

static void check_openwrt(void)
{
    payload("ultimaker_um2-connect");
    store("raw.bin");
    expect("raw.bin", INSTALL_FILE_RAW_OPENWRT, INSTALL_FILE_RAW_OPENWRT);
    /* A wrong file with the expected update name. */
    payload("onion_omega2p");
    store("Deneb.deneb");
    expect("Deneb.deneb", INSTALL_FILE_RAW_OPENWRT, INSTALL_FILE_RAW_OPENWRT);
    data[35] ^= 1;
    store("damaged-header.bin");
    expect("damaged-header.bin", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);
    payload("onion_omega2p");
    used -= 1;
    store("truncated.bin");
    expect("truncated.bin", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);
    payload("onion_omega2p");
    store_sparse("oversized.bin", FIRMWARE_LIMIT + 1, data, 64, data + used - 16, 16, FIRMWARE_LIMIT + 1 - 16);
    expect("oversized.bin", INSTALL_FILE_WRONG_BOARD_OR_LAYOUT, INSTALL_FILE_WRONG_BOARD_OR_LAYOUT);
}

static enum install_file_kind identify_failing(const char *name, off_t from)
{
    int fd = open(name, O_RDONLY | O_CLOEXEC);
    struct stat st;
    assert(fd >= 0 && !fstat(fd, &st));
    fail_fd = fd;
    fail_from = from;
    enum install_file_kind kind = install_file_identify(fd, (uint64_t)st.st_size);
    fail_fd = -1;
    assert(!close(fd));
    return kind;
}

static void check_stock(void)
{
    static const unsigned char gzip[] = {0x1f, 0x8b, 0x08};
    static const unsigned char uimage[] = {0x27, 0x05, 0x19, 0x56};
    /* Right size and magic. Even the official file name does not help. */
    store_sparse("UM2C_00100503.img", STOCK_ARCHIVE_SIZE, gzip, sizeof(gzip), NULL, 0, 0);
    store_sparse("omega2.bin", STOCK_PAYLOAD_SIZE, uimage, sizeof(uimage), NULL, 0, 0);
    /* A read error partway through the hash, or on the header, is a read
     * error. It is never taken as another file, which would hide the
     * UltiMaker warning. */
    assert(identify_failing("UM2C_00100503.img", (off_t)STOCK_ARCHIVE_SIZE / 2) == INSTALL_FILE_READ_ERROR);
    assert(identify_failing("omega2.bin", (off_t)STOCK_PAYLOAD_SIZE / 2) == INSTALL_FILE_READ_ERROR);
    assert(identify_failing("omega2.bin", 0) == INSTALL_FILE_READ_ERROR);
    assert(!strcmp(install_file_kind_name(INSTALL_FILE_READ_ERROR), "read-error"));
#ifdef SYNTHETIC_STOCK
    expect("UM2C_00100503.img", INSTALL_FILE_STOCK_ULTIMAKER, INSTALL_FILE_STOCK_ULTIMAKER);
    expect("omega2.bin", INSTALL_FILE_STOCK_ULTIMAKER, INSTALL_FILE_STOCK_ULTIMAKER);
    /* A renamed copy is still recognized. */
    store_sparse("firmware.dat", STOCK_ARCHIVE_SIZE, gzip, sizeof(gzip), NULL, 0, 0);
    expect("firmware.dat", INSTALL_FILE_STOCK_ULTIMAKER, INSTALL_FILE_STOCK_ULTIMAKER);
    /* One changed byte: same size and magic, a different digest. Neither
     * pass calls it UltiMaker firmware. */
    store_sparse("UM2C_00100503.img", STOCK_ARCHIVE_SIZE, gzip, sizeof(gzip), "x", 1, 100);
    expect("UM2C_00100503.img", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);
    store_sparse("omega2.bin", STOCK_PAYLOAD_SIZE, uimage, sizeof(uimage), "x", 1, STOCK_PAYLOAD_SIZE - 1);
    expect("omega2.bin", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);
    struct install_file_report report;
    assert(strstr(classify_reason("firmware.dat", &report), "UltiMaker firmware identified"));
#else
    /* Real size and magic, wrong content: the full digest decides, so
     * these zero-filled files are not UltiMaker firmware. */
    expect("UM2C_00100503.img", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);
    expect("omega2.bin", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);
#endif
    /* Off by one byte, or another gzip file, is not stock. */
    store_sparse("UM2C_short.img", STOCK_ARCHIVE_SIZE - 1, gzip, sizeof(gzip), NULL, 0, 0);
    expect("UM2C_short.img", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);
    store_sparse("other.img", 4097, gzip, sizeof(gzip), NULL, 0, 0);
    expect("other.img", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);
    /* At any other size an unreadable file is only unknown. */
    assert(identify_failing("other.img", 0) == INSTALL_FILE_UNKNOWN);
}

static void check_packages(void)
{
    /* Old .deneb update package: GNU tar, sorted, update.sh inside. */
    reset();
    tar_member("./a.json", '0', 10, true, false);
    tar_member("deneb-ui", '0', 1500, true, false);
    tar_member("update.sh", '0', 20, true, false);
    tar_end();
    store("Deneb_Update_1.0.deneb");
    expect("Deneb_Update_1.0.deneb", INSTALL_FILE_LEGACY_DENEB_PACKAGE, INSTALL_FILE_LEGACY_DENEB_PACKAGE);
    store("renamed.bin");
    expect("renamed.bin", INSTALL_FILE_LEGACY_DENEB_PACKAGE, INSTALL_FILE_LEGACY_DENEB_PACKAGE);
    /* Stock-menu first-install archive: ustar with update.sh first. */
    reset();
    tar_member("update.sh", '0', 20, false, false);
    tar_member("firmware.bin", '0', 600, false, false);
    tar_end();
    store("Deneb_verify_only.img");
    expect("Deneb_verify_only.img", INSTALL_FILE_LEGACY_DENEB_PACKAGE, INSTALL_FILE_LEGACY_DENEB_PACKAGE);
    /* No script, a nested script, a directory, a bad checksum, an old tar
     * without the ustar magic or a member running past the end are not
     * packages Deneb names. */
    struct { const char *name; char type; size_t size; bool corrupt, v7; } other[] = {
        {"readme.txt", '0', 10, false, false}, {"dir/update.sh", '0', 10, false, false},
        {"update.sh", '5', 0, false, false}, {"update.sh", '0', 10, true, false},
        {"update.sh", '0', 10, false, true},
    };
    for (size_t i = 0; i < sizeof(other) / sizeof(*other); ++i) {
        reset();
        tar_member(other[i].name, other[i].type, other[i].size, false, other[i].corrupt);
        if (other[i].v7) {
            memset(data + 257, 0, 8);
            memset(data + 148, ' ', 8);
            unsigned sum = 0;
            for (size_t j = 0; j < 512; ++j)
                sum += data[j];
            snprintf((char *)data + 148, 8, "%06o", sum);
        }
        tar_end();
        store("other.deneb");
        expect("other.deneb", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);
    }
    reset();
    tar_member("big.bin", '0', 4096, false, false);
    tar_member("update.sh", '0', 10, false, false);
    tar_end();
    used = 1024;
    store("truncated.deneb");
    expect("truncated.deneb", INSTALL_FILE_UNKNOWN, INSTALL_FILE_UNKNOWN);
}

static void check_unknown(void)
{
    const char *texts[] = {"", "G28\nG1 X10\n", "DENEB002"};
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i) {
        reset();
        put(texts[i], strlen(texts[i]));
        store("file.gcode");
        int fd = open("file.gcode", O_RDONLY | O_CLOEXEC);
        assert(fd >= 0);
        assert(install_file_classify(fd, &trusted, NULL) == INSTALL_FILE_UNKNOWN);
        assert(!close(fd));
    }
    assert(install_file_classify(-1, &trusted, NULL) == INSTALL_FILE_UNKNOWN);
    int dir = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(dir >= 0 && install_file_classify(dir, &trusted, NULL) == INSTALL_FILE_UNKNOWN && !close(dir));
    assert(!strcmp(install_file_kind_name(INSTALL_FILE_KINDS), "unknown"));
}

/* A file that changes while it is checked is never trusted. */
static int grow_fd = -1;
static bool verify_then_grow(void *context, int fd, uint64_t length, const uint8_t signature[64])
{
    bool ok = verify_fake(context, fd, length, signature);
    assert(pwrite(grow_fd, "x", 1, (off_t)length + 64) == 1);
    return ok;
}

static void check_change(void)
{
    signed_update("ultimaker_um2-connect", "ultimaker,um2-connect", "1.10.0", "2022.4.4");
    grow_fd = write_file("changing.deneb", data, used);
    const struct install_file_verifier changing = {verify_then_grow, (void *)key};
    int fd = open("changing.deneb", O_RDONLY | O_CLOEXEC);
    assert(fd >= 0);
    assert(install_file_classify(fd, &changing, NULL) == INSTALL_FILE_UNKNOWN);
    assert(!close(fd) && !close(grow_fd));
}

static char *slurp(const char *name, size_t *length)
{
    int fd = open(name, O_RDONLY | O_CLOEXEC);
    struct stat st;
    assert(fd >= 0 && !fstat(fd, &st));
    char *text = malloc((size_t)st.st_size + 1);
    assert(text && read(fd, text, (size_t)st.st_size) == st.st_size && !close(fd));
    text[st.st_size] = '\0';
    if (length)
        *length = (size_t)st.st_size;
    return text;
}

static void write_text(const char *name, const char *text)
{
    assert(!close(write_file(name, (const unsigned char *)text, strlen(text))));
}

/* The printer's usign verifier against a stand-in usign that records its
 * arguments, the signature file and the bytes it receives. Real
 * signatures are checked against real usign in check-image-update-selftest.sh. */
static bool usign_run(const char *status, const uint8_t signature[64], bool *error)
{
    write_text("usign-status", status);
    unlink("usign-message");
    struct install_file_usign usign = {"./usign", "usign.pub", false};
    int fd = open("signed.bin", O_RDONLY | O_CLOEXEC);
    assert(fd >= 0);
    bool ok = install_file_usign_verify(&usign, fd, 100000, signature);
    assert(!close(fd));
    *error = usign.error;
    return ok;
}

static void check_usign(void)
{
    write_text("usign", "#!/bin/sh\n"
                        "printf '%s\\n' \"$@\" > usign-args\n"
                        "cat \"$6\" > usign-signature\n"
                        "status=$(cat usign-status)\n"
                        "[ \"$status\" = early ] && exit 1\n"
                        "cat > usign-message\n"
                        "[ \"$status\" = signal ] && kill -9 $$\n"
                        "exit \"$status\"\n");
    assert(!chmod("usign", 0700));
    write_text("usign.pub", "untrusted comment: test key\n"
                            "RWQxMjM0NTY3OGtra2tra2tra2tra2tra2tra2tra2tra2tra2tra2tr\n");
    /* 100000 signed bytes and 64 bytes after them that usign never sees. */
    reset();
    for (int i = 0; i < 100064; ++i) {
        unsigned char byte = (unsigned char)(i * 7);
        put(&byte, 1);
    }
    store("signed.bin");
    uint8_t signature[64];
    memset(signature, 'r', 32);
    memset(signature + 32, 1, 32);
    bool error;
    assert(usign_run("0", signature, &error) && !error);
    size_t length;
    char *text = slurp("usign-args", NULL);
    assert(!strcmp(text, "-V\n-q\n-p\nusign.pub\n-x\n/proc/self/fd/3\n-m\n-\n"));
    free(text);
    text = slurp("usign-signature", NULL);
    assert(!strcmp(text, "untrusted comment: deneb\n"
                         "RWQxMjM0NTY3OHJycnJycnJycnJycnJycnJycnJycnJycnJycnJycnJyAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQE=\n"));
    free(text);
    text = slurp("usign-message", &length);
    assert(length == 100000 && !memcmp(text, data, length));
    free(text);
    /* usign's refusal, before or after reading the message, is a verdict. */
    assert(!usign_run("1", signature, &error) && !error);
    assert(!usign_run("early", signature, &error) && !error);
    /* Anything else means the check did not run. */
    assert(!usign_run("2", signature, &error) && error);
    assert(!usign_run("signal", signature, &error) && error);
    /* S at or above the group order is refused before usign starts. */
    uint8_t high[64];
    memcpy(high, signature, 64);
    memcpy(high + 32, group_order, 32);
    assert(!usign_run("0", high, &error) && !error && access("usign-message", F_OK));
    high[32] = 0xec;
    assert(usign_run("0", high, &error) && !error);
    memset(high + 32, 0xff, 32);
    assert(!usign_run("0", high, &error) && !error && access("usign-message", F_OK));
    /* A read error while the message is sent. */
    int fd = open("signed.bin", O_RDONLY | O_CLOEXEC);
    assert(fd >= 0);
    struct install_file_usign usign = {"./usign", "usign.pub", false};
    write_text("usign-status", "0");
    fail_fd = fd;
    fail_from = 50000;
    assert(!install_file_usign_verify(&usign, fd, 100000, signature) && usign.error);
    fail_fd = -1;
    assert(!close(fd));
    /* A missing program or a missing or malformed key. */
    const char *const keys[] = {
        "missing.pub",
        "RWQxMjM0NTY3OGtra2tra2tra2tra2tra2tra2tra2tra2tra2tra2tr\n",
        "untrusted comment: test key\nRWQxMjM0NTY3OGtra2tra2tra2tra2tra2tra2tra2tra2tra2tra2t\n",
        "untrusted comment: test key\nRWQxMjM0NTY3OGtra2tra2tra2tra2tra2tra2tra2tra2tra2tra2tr\nx",
        "untrusted comment: test key\nUlcxMjM0NTY3OGtra2tra2tra2tra2tra2tra2tra2tra2tra2tra2tr\n",
        "untrusted comment: test key\nRWQxMjM0NTY3OGtra2tra2tra2tra2tra2tra2tra2tra2tra2tra2t=\n",
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        if (i)
            write_text("bad.pub", keys[i]);
        struct install_file_usign broken = {"./usign", i ? "bad.pub" : keys[0], false};
        fd = open("signed.bin", O_RDONLY | O_CLOEXEC);
        assert(fd >= 0 && !install_file_usign_verify(&broken, fd, 100000, signature) && broken.error);
        assert(!close(fd));
    }
    struct install_file_usign absent = {"./no-usign", "usign.pub", false};
    fd = open("signed.bin", O_RDONLY | O_CLOEXEC);
    assert(fd >= 0 && !install_file_usign_verify(&absent, fd, 100000, signature) && absent.error);
    assert(!close(fd));

    /* Through the classifier: the verdict comes from usign, and a check
     * that did not run is reported to the caller. */
    signed_update("ultimaker_um2-connect", "ultimaker,um2-connect", "1.10.0", "2022.4.4");
    memcpy(data + used - 64, signature, 64);
    store("usign.deneb");
    struct install_file_usign through = {"./usign", "usign.pub", false};
    const struct install_file_verifier verifier = {install_file_usign_verify, &through};
    write_text("usign-status", "0");
    assert(classify_named("usign.deneb", &verifier) == INSTALL_FILE_DENEB_SIGNED_VALID && !through.error);
    text = slurp("usign-message", &length);
    assert(length == used - 64 && !memcmp(text, data, length));
    free(text);
    write_text("usign-status", "1");
    assert(classify_named("usign.deneb", &verifier) == INSTALL_FILE_DENEB_BAD_SIGNATURE && !through.error);
    write_text("usign-status", "2");
    assert(classify_named("usign.deneb", &verifier) == INSTALL_FILE_DENEB_BAD_SIGNATURE && through.error);
}

int main(void)
{
    char directory[] = "./install-file-XXXXXX";
    assert(mkdtemp(directory) && !chdir(directory));
    check_crc();
    check_deneb();
    check_openwrt();
    check_stock();
    check_packages();
    check_unknown();
    check_change();
    check_report();
    check_profile();
    check_usign();
    free(data);
    assert(!system("rm -rf -- \"$PWD\""));
    printf("PASS: install file classifier\n");
    return 0;
}
