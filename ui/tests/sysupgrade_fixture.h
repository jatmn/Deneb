/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_SYSUPGRADE_FIXTURE_H
#define DENEB_TEST_SYSUPGRADE_FIXTURE_H

#include "../../common/tests/fixture_fd.h"
#include "binary_fixture.h"

/* The verifier and the installer must receive exactly the intended bytes.
 * Check the stored size and ask for one extra byte to catch a growing file. */
FIXTURE_MEASUREMENT(bool same_bytes(const char *name, const void *bytes, size_t length),
    int fd = checked_fd(open(name, O_RDONLY | O_CLOEXEC)),
    EXPECT_FD_INFO(fd, st, st.st_size >= 0 && (uintmax_t)st.st_size == length && length < SSIZE_MAX);
    unsigned char *copy = fixture_alloc(length + 1);
    bool same = read(fd, copy, length + 1) == (ssize_t)length && !memcmp(copy, bytes, length);
    free(copy),
    FIXTURE_REPLY(!close(fd), same))

/* The sysupgrade profile uses an underscore. Signed metadata uses a comma. */
static const char printer_profile[] = "ultimaker_um2-connect";

/* Fail reads on one descriptor that reach past fail_from, to model a stick
 * that stops answering partway through a file. */
static int fail_fd = -1;
static off_t fail_from;
FIXTURE_READING(ssize_t test_pread(int fd, void *buffer, size_t length, off_t offset),
    FAIL_SYSCALL_WHEN(fd == fail_fd && offset + (off_t)length > fail_from, EIO),
    pread(fd, buffer, length, offset))

/* A private buffer in each test executable, also used to damage individual
 * fields after building an otherwise valid image. */
static fixture_buffer_t blob;

static void reset(void) { blob.size = 0; }

/* Both signers cover the metadata, eight length bytes and marker.
 * A bad length can be deliberate, but it must still fill the field. */
FIXTURE_SEQUENCE(void append_envelope(const char *metadata, const char *digits),
    metadata && (!digits || strlen(digits) == 8),
    append_text(&blob, metadata),
    append_text(&blob, digits ? digits : fixture_text(9, "%08zu", strlen(metadata)));
    append_text(&blob, "DENEB002"))

/* Same layout as fixture() in tools/rehearse-install-selftest.sh, with the
 * given fwtool information record. */
static size_t payload_profile(const char *json, unsigned filesystem_padding)
{
    static const unsigned char kernel[] = "fake";
    reset();
    /* uImage magic, header CRC placeholder, timestamp and size,
     * load and entry addresses, data CRC and type. */
    FOR_FIXTURE_ROWS(i, header, (const uint32_t),
        0x27051956U, 0, 0, sizeof(kernel) - 1,
        0x80000000U, 0x80000000U, crc32_ieee(kernel, sizeof(kernel) - 1), 0x05050203U)
        append_be32(&blob, header[i]);
    static const unsigned char name[32];
    append_bytes(&blob, name, sizeof(name));
    store_be32(blob.data + 4, crc32_ieee(blob.data, 64));
    append_bytes(&blob, kernel, sizeof(kernel) - 1);
    unsigned char fs[96] = "hsqs";
    fs[28] = 4;
    /* SquashFS bytes_used, little-endian. */
    uint32_t bytes = sizeof(fs) + filesystem_padding;
    for (int i = 0; i < 4; ++i)
        fs[40 + i] = bytes >> (8 * i);
    append_bytes(&blob, fs, sizeof(fs));
    FIXTURE_OUTPUT(static const unsigned char block[4096], !(filesystem_padding % sizeof(block)));
    for (unsigned i = 0; i < filesystem_padding; i += sizeof(block))
        append_bytes(&blob, block, sizeof(block));
    SNAPSHOT_BEFORE(info, blob.size, append_bytes(&blob, "\0\0\0\0\0\0\0\0", 8));
    append_text(&blob, json);
    size_t record = blob.size - info;
    append_bytes(&blob, "FWx0", 4);
    append_be32(&blob, 0);
    append_be32(&blob, 0x01000000U);
    append_be32(&blob, (uint32_t)record + 16);
    store_be32(blob.data + blob.size - 12, crc32_ieee(blob.data, blob.size - 16) ^ 0xffffffffU);
    return blob.size;
}

#endif
