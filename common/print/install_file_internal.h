/* SPDX-License-Identifier: MPL-2.0
 * Shared by install_file.c (identification), install_file_verify.c
 * (verification) and install_file_usign.c (the printer's verifier). Not
 * part of the public interface.
 */
#ifndef DENEB_COMMON_INSTALL_FILE_INTERNAL_H
#define DENEB_COMMON_INSTALL_FILE_INTERNAL_H

#include "crc32.h"
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#define FIRMWARE_LIMIT 0x1f30000ULL /* firmware partition size */
#define ENVELOPE 80U                /* length digits, marker, signature */

static inline bool install_read_at(int fd, void *buffer, size_t length, uint64_t offset)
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

static inline uint32_t install_be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline bool install_deneb_marker(int fd, uint64_t size)
{
    char marker[8];
    return size > ENVELOPE && install_read_at(fd, marker, sizeof(marker), size - 72) &&
           !memcmp(marker, "DENEB002", sizeof(marker));
}

static inline bool install_uimage_header(int fd, uint64_t size, unsigned char header[64])
{
    return size >= 64 && install_read_at(fd, header, 64, 0) && install_be32(header) == 0x27051956U;
}

static inline bool install_uimage_header_crc(const unsigned char header[64])
{
    unsigned char copy[64];
    memcpy(copy, header, sizeof(copy));
    memset(copy + 4, 0, 4);
    return deneb_crc32(copy, sizeof(copy)) == install_be32(header + 4);
}

static inline bool install_fwtool_trailer(int fd, uint64_t size, unsigned char trailer[16])
{
    return size >= 64 + 16 && install_read_at(fd, trailer, 16, size - 16) &&
           install_be32(trailer) == 0x46577830U && install_be32(trailer + 8) == 0x01000000U;
}

#endif
