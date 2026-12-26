/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_CRC32_H
#define DENEB_COMMON_CRC32_H

#include <stddef.h>
#include <stdint.h>

/* IEEE CRC-32 register, without the final inversion. */
static inline uint32_t deneb_crc32_update(uint32_t crc, const unsigned char *data, size_t length)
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

/* The checksum of a whole block, as ZIP archives and uImage headers store it. */
static inline uint32_t deneb_crc32(const unsigned char *data, size_t length)
{
    return deneb_crc32_update(0xffffffffU, data, length) ^ 0xffffffffU;
}

#endif
