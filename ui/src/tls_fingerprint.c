/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * SHA-256 fingerprint of the Web UI certificate. The file is untrusted:
 * every read and parse step is bounded and fails closed.
 */

#include "tls_fingerprint.h"
#include "sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PEM_BEGIN "-----BEGIN CERTIFICATE-----\n"
#define PEM_END "-----END CERTIFICATE-----\n"
#define PEM_LINE 64

static int base64_value(char c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+')
        return 62;
    if (c == '/')
        return 63;
    return -1;
}

/* Decode the body of one quad-aligned base64 text with no line breaks.
 * Padding may only end the text, and unused bits must be zero. */
static size_t base64_decode(const char *text, size_t len, uint8_t *out, size_t cap)
{
    if (len == 0 || len % 4 != 0)
        return 0;
    size_t pad = 0;
    if (text[len - 1] == '=')
        pad = text[len - 2] == '=' ? 2 : 1;
    size_t out_len = len / 4 * 3 - pad;
    if (out_len > cap)
        return 0;

    size_t n = 0;
    for (size_t i = 0; i < len; i += 4) {
        int v[4];
        for (size_t j = 0; j < 4; j++) {
            /* The padding positions hold '=', checked above. Any other
             * '=' is outside the alphabet. */
            v[j] = i + j >= len - pad ? 0 : base64_value(text[i + j]);
            if (v[j] < 0)
                return 0;
        }
        uint32_t quad = (uint32_t)v[0] << 18 | (uint32_t)v[1] << 12 |
                        (uint32_t)v[2] << 6 | (uint32_t)v[3];
        bool last = i + 4 == len;
        if (last && ((pad == 1 && (quad & 0xff)) || (pad == 2 && (quad & 0xffff))))
            return 0;
        size_t bytes = last ? 3 - pad : 3;
        for (size_t b = 0; b < bytes; b++)
            out[n++] = (uint8_t)(quad >> (16 - 8 * b));
    }
    return n;
}

/* One DER SEQUENCE with a minimal definite length that covers every byte. */
static bool der_is_one_sequence(const uint8_t *der, size_t len)
{
    if (len < 2 || der[0] != 0x30)
        return false;
    size_t header, body;
    if (der[1] < 0x80) {
        header = 2;
        body = der[1];
    } else if (der[1] == 0x81 && len >= 3) {
        header = 3;
        body = der[2];
        if (body < 0x80)
            return false;
    } else if (der[1] == 0x82 && len >= 4) {
        header = 4;
        body = (size_t)der[2] << 8 | der[3];
        if (body < 0x100)
            return false;
    } else {
        return false;
    }
    return header + body == len;
}

tls_fingerprint_result_t tls_fingerprint_from_pem(const char *pem, size_t len,
                                                  uint8_t digest[32])
{
    const size_t begin_len = sizeof(PEM_BEGIN) - 1;
    const size_t end_len = sizeof(PEM_END) - 1;
    /* The base64 of the largest accepted DER, without line breaks. */
    char body[(TLS_FINGERPRINT_MAX_DER + 2) / 3 * 4];
    size_t body_len = 0;

    if (!pem || len < begin_len || memcmp(pem, PEM_BEGIN, begin_len) != 0)
        return TLS_FINGERPRINT_INVALID;

    size_t pos = begin_len;
    bool short_line = false;
    for (;;) {
        if (pos >= len)
            return TLS_FINGERPRINT_INVALID;
        if (pem[pos] == '-') {
            if (len - pos < end_len || memcmp(pem + pos, PEM_END, end_len) != 0)
                return TLS_FINGERPRINT_INVALID;
            break;
        }
        /* Only the last body line may be shorter than 64 characters. The
         * decoder refuses any character outside the base64 alphabet. */
        if (short_line)
            return TLS_FINGERPRINT_INVALID;
        size_t line = 0;
        while (pos + line < len && pem[pos + line] != '\n') {
            if (line == PEM_LINE)
                return TLS_FINGERPRINT_INVALID;
            line++;
        }
        if (line == 0 || pos + line == len || body_len + line > sizeof(body))
            return TLS_FINGERPRINT_INVALID;
        memcpy(body + body_len, pem + pos, line);
        body_len += line;
        short_line = line < PEM_LINE;
        pos += line + 1;
    }

    uint8_t der[TLS_FINGERPRINT_MAX_DER];
    size_t der_len = base64_decode(body, body_len, der, sizeof(der));
    if (der_len == 0 || !der_is_one_sequence(der, der_len))
        return TLS_FINGERPRINT_INVALID;

    deneb_sha256_t ctx;
    deneb_sha256_init(&ctx);
    deneb_sha256_update(&ctx, der, der_len);
    deneb_sha256_final(&ctx, digest);
    return TLS_FINGERPRINT_OK;
}

static void wipe(void *buf, size_t len)
{
    volatile unsigned char *p = buf;
    while (len--)
        *p++ = 0;
}

tls_fingerprint_result_t tls_fingerprint_read(const char *dir, const char *name,
                                              uint8_t digest[32])
{
    if (!dir || !name || !name[0] || strchr(name, '/'))
        return TLS_FINGERPRINT_INVALID;

    int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0)
        return errno == ENOENT ? TLS_FINGERPRINT_ABSENT : TLS_FINGERPRINT_INVALID;
    /* O_NONBLOCK keeps a FIFO from blocking the screen; it is refused below. */
    int fd = openat(dfd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
    int open_errno = errno;
    close(dfd);
    if (fd < 0)
        return open_errno == ENOENT ? TLS_FINGERPRINT_ABSENT : TLS_FINGERPRINT_INVALID;

    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        st.st_size > TLS_FINGERPRINT_MAX_FILE) {
        close(fd);
        return TLS_FINGERPRINT_INVALID;
    }

    /* One byte more than the limit shows a file that grew after fstat. */
    char buf[TLS_FINGERPRINT_MAX_FILE + 1];
    size_t total = 0;
    tls_fingerprint_result_t result = TLS_FINGERPRINT_INVALID;
    while (total < sizeof(buf)) {
        ssize_t n = read(fd, buf + total, sizeof(buf) - total);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            goto out;
        if (n == 0)
            break;
        total += (size_t)n;
    }
    if (total == (size_t)st.st_size)
        result = tls_fingerprint_from_pem(buf, total, digest);
out:
    wipe(buf, total);
    close(fd);
    return result;
}

void tls_fingerprint_format(const uint8_t digest[32],
                            char out[TLS_FINGERPRINT_TEXT_SIZE])
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;
    for (size_t i = 0; i < 32; i++) {
        if (i)
            out[n++] = i % 8 ? ':' : '\n';
        out[n++] = hex[digest[i] >> 4];
        out[n++] = hex[digest[i] & 0x0f];
    }
    out[n] = '\0';
}
