/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_SYSUPGRADE_FIXTURE_H
#define DENEB_TEST_SYSUPGRADE_FIXTURE_H

#include "../../common/tests/fixture_fd.h"
#include "binary_fixture.h"

/* The sysupgrade profile uses an underscore. Signed metadata uses a comma. */
static const char printer_profile[] = "ultimaker_um2-connect";

/* Fail reads on one descriptor that reach past fail_from, to model a stick
 * that stops answering partway through a file. */
static int fail_fd = -1;
static off_t fail_from;
static ssize_t test_pread(int fd, void *buffer, size_t length, off_t offset)
{
    FAIL_SYSCALL_WHEN(fd == fail_fd && offset + (off_t)length > fail_from, EIO);
    return pread(fd, buffer, length, offset);
}

/* A private buffer in each test executable, also used to damage individual
 * fields after building an otherwise valid image. */
static fixture_buffer_t blob;

static void reset(void) { blob.size = 0; }

static void set_be32(size_t offset, uint32_t value)
{
    unsigned char b[4] = {value >> 24, value >> 16, value >> 8, value};
    memcpy(blob.data + offset, b, 4);
}

/* Same layout as fixture() in tools/rehearse-install-selftest.sh, with the
 * given fwtool information record. */
static size_t payload_profile(const char *json, unsigned filesystem_padding)
{
    static const unsigned char kernel[] = "fake";
    reset();
    append_be32(&blob, 0x27051956U);
    append_be32(&blob, 0);
    append_be32(&blob, 0);
    append_be32(&blob, 4);
    append_be32(&blob, 0x80000000U);
    append_be32(&blob, 0x80000000U);
    append_be32(&blob, crc32_ieee(kernel, 4));
    append_be32(&blob, 0x05050203U);
    static const unsigned char name[32];
    append_bytes(&blob, name, sizeof(name));
    set_be32(4, crc32_ieee(blob.data, 64));
    append_bytes(&blob, kernel, 4);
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
    size_t info = blob.size;
    append_bytes(&blob, "\0\0\0\0\0\0\0\0", 8);
    append_bytes(&blob, json, strlen(json));
    size_t record = blob.size - info;
    append_bytes(&blob, "FWx0", 4);
    append_be32(&blob, 0);
    append_be32(&blob, 0x01000000U);
    append_be32(&blob, (uint32_t)record + 16);
    set_be32(blob.size - 12, crc32_ieee(blob.data, blob.size - 16) ^ 0xffffffffU);
    return blob.size;
}

#endif
