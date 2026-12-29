/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_BINARY_FIXTURE_H
#define DENEB_TEST_BINARY_FIXTURE_H

#include "../../common/tests/fixture_host.h"
#include <stddef.h>
#include <arpa/inet.h>

/* The update screens and the classifier use stand-ins for usign.
 * tools/check-image-update-selftest.sh verifies signatures with OpenSSL
 * and compares with real usign when DENEB_USIGN names its executable. */
static const char trusted_key[] = "untrusted comment: test key\n"
                                  "RWQxMjM0NTY3OGtra2tra2tra2tra2tra2tra2tra2tra2tra2tra2tr\n";

/* PNG chunks and firmware records are built independently of the readers.
 * Reallocation must preserve earlier bytes referenced by offset. */
typedef struct {
    unsigned char *data;
    size_t size, cap;
} fixture_buffer_t;

static inline void append_bytes(fixture_buffer_t *b, const void *p, size_t n)
{
    if (!n)
        return;
    assert(n <= SIZE_MAX / 2 && b->size <= SIZE_MAX / 2 - n);
    if (b->size + n > b->cap) {
        EXPECT_INPUT(b->cap, (b->size + n) * 2, b->data = realloc(b->data, b->cap), b->data);
    }
    memcpy(b->data + b->size, p, n);
    b->size += n;
}

FIXTURE_SEQUENCE(inline void store_be32(unsigned char *out, uint32_t value), out,
    uint32_t encoded = htonl(value),
    memcpy(out, &encoded, sizeof(encoded)))

FIXTURE_SEQUENCE(inline void append_be32(fixture_buffer_t *b, uint32_t value), b,
    uint32_t encoded = htonl(value),
    append_bytes(b, &encoded, sizeof(encoded)))

FIXTURE_ACTION(inline void add_entry(const char *path), path,
    assert(!close(open(path, O_CREAT | O_EXCL | O_WRONLY, 0600))))

/* Fill [first, limit) with identical jobs or update candidates. Use the
 * same pattern with mode 0 to remove the files this test owns. */
FIXTURE_SEQUENCE(inline void numbered_files(const char *pattern, int first, int limit,
        mode_t mode, const void *bytes, size_t size), pattern && first <= limit && (bytes || !size),
    char path[160],
    for (int i = first; i < limit; ++i) {
        fixture_length(path, pattern, i);
        if (mode) {
            fixture_write_fd(open(path, O_CREAT | O_EXCL | O_WRONLY, mode), bytes, size);
        } else {
            assert(!unlink(path));
        }
    })

FIXTURE_READING(inline bool on_usb_mount(int fd, const char *mismatch),
    EXPECT_FD_INFO(fd, st, S_ISREG(st.st_mode)), access(mismatch, F_OK) != 0)

/* A small header and an optional second write model even oversized USB files. */
FIXTURE_SEQUENCE(inline void store_sparse(const char *name, uint64_t size, const void *head, size_t head_length,
                                const void *tail, size_t tail_length, uint64_t tail_offset),
    name && (head || !head_length) && (tail || !tail_length),
    assert(head_length <= size && tail_offset <= size && tail_length <= size - tail_offset),
    int fd = open(name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    EXPECT_GIVEN(fd >= 0 && write(fd, head, head_length) == (ssize_t)head_length, !ftruncate(fd, (off_t)size));
    EXPECT_WHEN(tail, pwrite(fd, tail, tail_length, (off_t)tail_offset) == (ssize_t)tail_length);
    assert(!close(fd)))

/* Both the one-script UI archive and the classifier's multi-member tar
 * use these fields. Never let a name or size spill into the next field. */
FIXTURE_SEQUENCE(inline void tar_fields(unsigned char header[512], const char *name, char type, size_t size, bool gnu),
    header && name,
    CHECK_THEN(strlen(name) <= 100, memcpy(header, name, strlen(name))),
    checked_text((char *)header + 100, 8, "%07o", 0644);
    checked_text((char *)header + 124, 12, "%011zo", size);
    header[156] = (unsigned char)type;
    memcpy(header + 257, gnu ? "ustar  " : "ustar\00000", 8))

FIXTURE_SEQUENCE(inline void tar_checksum(unsigned char *header, unsigned error), header,
    memset(header + 148, ' ', 8),
    unsigned sum = 0;
    for (size_t i = 0; i < 512; ++i)
        sum += header[i];
    checked_text((char *)header + 148, 8, "%06o", sum + error))

/* Independent bitwise CRC-32, so the classifier's table is checked too. */
FIXTURE_MEASUREMENT(inline uint32_t crc32_ieee(const unsigned char *p, size_t length),
    uint32_t crc = 0xffffffffU,
    for (size_t i = 0; i < length; ++i) {
        crc ^= p[i];
        RUN_STEPS(8, crc = crc >> 1 ^ (crc & 1 ? 0xedb88320U : 0));
    },
    crc ^ 0xffffffffU)

FIXTURE_ACTION(inline void append_text(fixture_buffer_t *b, const char *text), b && text,
    append_bytes(b, text, strlen(text)))

/* Thumbnail comments and PEM allow different prefixes, wraps and line endings.
 * An intentionally invalid width may even split an encoded quartet. */
static inline void append_base64(fixture_buffer_t *b, const unsigned char *p, size_t n,
                                 size_t width, const char *prefix, const char *eol)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t length = FIXTURE_REPLY(width && n <= (SIZE_MAX / 4) * 3, (n + 2) / 3 * 4);
    char *out = fixture_alloc(length + 1), *o = out;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) |
                     (i + 2 < n ? p[i + 2] : 0);
        *o++ = alphabet[v >> 18 & 63];
        *o++ = alphabet[v >> 12 & 63];
        *o++ = i + 1 < n ? alphabet[v >> 6 & 63] : '=';
        *o++ = i + 2 < n ? alphabet[v & 63] : '=';
    }
    DRIVE_VALUE(*o, '\0', assert(strlen(out) == length));
    for (size_t i = 0; i < length; i += width) {
        append_text(b, prefix);
        append_bytes(b, out + i, length - i < width ? length - i : width);
        append_text(b, eol);
    }
    free(out);
}

#endif
