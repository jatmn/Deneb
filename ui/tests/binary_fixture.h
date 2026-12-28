/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_BINARY_FIXTURE_H
#define DENEB_TEST_BINARY_FIXTURE_H

#include <assert.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <stdlib.h>

/* Fill [first, limit) with identical jobs or update candidates. Use the
 * same pattern with mode 0 to remove the files this test owns. */
static inline void numbered_files(const char *pattern, int first, int limit,
                                  mode_t mode, const void *bytes, size_t size)
{
    char path[160];
    for (int i = first; i < limit; ++i) {
        int n = snprintf(path, sizeof(path), pattern, i);
        assert(n > 0 && (size_t)n < sizeof(path));
        if (mode) {
            int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, mode);
            assert(fd >= 0 && write(fd, bytes, size) == (ssize_t)size && !close(fd));
        } else {
            assert(!unlink(path));
        }
    }
}

/* A small header and an optional second write model even oversized USB files. */
static inline void store_sparse(const char *name, uint64_t size, const void *head, size_t head_length,
                                const void *tail, size_t tail_length, uint64_t tail_offset)
{
    int fd = open(name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    assert(fd >= 0 && write(fd, head, head_length) == (ssize_t)head_length);
    assert(!ftruncate(fd, (off_t)size));
    if (tail)
        assert(pwrite(fd, tail, tail_length, (off_t)tail_offset) == (ssize_t)tail_length);
    assert(!close(fd));
}

static inline void tar_checksum(unsigned char *header, unsigned error)
{
    memset(header + 148, ' ', 8);
    unsigned sum = 0;
    for (size_t i = 0; i < 512; ++i)
        sum += header[i];
    snprintf((char *)header + 148, 8, "%06o", sum + error);
}

/* Independent bitwise CRC-32, so the classifier's table is checked too. */
static inline uint32_t crc32_ieee(const unsigned char *p, size_t length)
{
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0; i < length; ++i) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = crc >> 1 ^ (crc & 1 ? 0xedb88320U : 0);
    }
    return crc ^ 0xffffffffU;
}

static inline char *fixture_base64(const unsigned char *p, size_t n)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *out = malloc((n + 2) / 3 * 4 + 1), *o = out;
    assert(out);
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) |
                     (i + 2 < n ? p[i + 2] : 0);
        *o++ = alphabet[v >> 18 & 63];
        *o++ = alphabet[v >> 12 & 63];
        *o++ = i + 1 < n ? alphabet[v >> 6 & 63] : '=';
        *o++ = i + 2 < n ? alphabet[v & 63] : '=';
    }
    *o = '\0';
    return out;
}

#endif
