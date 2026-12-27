/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_SYSUPGRADE_FIXTURE_H
#define DENEB_TEST_SYSUPGRADE_FIXTURE_H

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* A private buffer in each test executable, also used to damage individual
 * fields after building an otherwise valid image. */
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
static size_t payload_profile(const char *json, unsigned filesystem_padding)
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
    static const unsigned char name[32];
    put(name, sizeof(name));
    set_be32(4, crc32_ieee(data, 64));
    put(kernel, 4);
    unsigned char fs[96] = "hsqs";
    fs[28] = 4;
    /* SquashFS bytes_used, little-endian. */
    uint32_t bytes = sizeof(fs) + filesystem_padding;
    for (int i = 0; i < 4; ++i)
        fs[40 + i] = bytes >> (8 * i);
    put(fs, sizeof(fs));
    static const unsigned char block[4096];
    assert(!(filesystem_padding % sizeof(block)));
    for (unsigned i = 0; i < filesystem_padding; i += sizeof(block))
        put(block, sizeof(block));
    size_t info = used;
    put("\0\0\0\0\0\0\0\0", 8);
    put(json, strlen(json));
    size_t record = used - info;
    put("FWx0", 4);
    put_be32(0);
    put_be32(0x01000000U);
    put_be32((uint32_t)record + 16);
    set_be32(used - 12, crc32_ieee(data, used - 16) ^ 0xffffffffU);
    return used;
}

#endif
