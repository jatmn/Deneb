/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "tls_fingerprint.h"
#include "sha256.h"
#include "tls_fixture.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint8_t fixture_digest[32];

/* read and close are wrapped. While watching, reads can be interrupted,
 * cut short or failed, and the read buffer is checked when its descriptor
 * closes, which is after the wipe. */
ssize_t __real_read(int, void *, size_t);
int __real_close(int);
static bool watch, closed_seen, closed_wiped;
static int read_fd = -1, read_error, eintr_reads;
static size_t read_budget, watched_len;
static const char *watched_buf;

ssize_t __wrap_read(int fd, void *buf, size_t count)
{
    if (!watch)
        return __real_read(fd, buf, count);
    if (eintr_reads > 0) {
        eintr_reads--;
        errno = EINTR;
        return -1;
    }
    if (!watched_buf)
        watched_buf = buf;
    read_fd = fd;
    if (read_budget == 0) {
        if (!read_error)
            return 0;
        errno = read_error;
        return -1;
    }
    ssize_t n = __real_read(fd, buf, count < read_budget ? count : read_budget);
    if (n > 0) {
        read_budget -= (size_t)n;
        watched_len = (size_t)((const char *)buf + n - watched_buf);
    }
    return n;
}

int __wrap_close(int fd)
{
    if (watch && fd == read_fd) {
        closed_seen = true;
        closed_wiped = true;
        for (size_t i = 0; i < watched_len; i++)
            if (watched_buf[i])
                closed_wiped = false;
    }
    return __real_close(fd);
}

static void watch_reads(size_t budget, int error, int interruptions)
{
    watch = true;
    closed_seen = closed_wiped = false;
    read_fd = -1;
    read_error = error;
    eintr_reads = interruptions;
    read_budget = budget;
    watched_len = 0;
    watched_buf = NULL;
}

static tls_fingerprint_result_t from_text(const char *pem, uint8_t digest[32])
{
    return tls_fingerprint_from_pem(pem, strlen(pem), digest);
}

static void write_file(const char *path, const char *data, size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0);
    assert(write(fd, data, len) == (ssize_t)len);
    assert(close(fd) == 0);
}

/* Replace the first occurrence of from with to in the tls_fixture. */
static char *edited(const char *from, const char *to)
{
    const char *at = strstr(tls_fixture, from);
    assert(at);
    size_t head = (size_t)(at - tls_fixture), from_len = strlen(from), to_len = strlen(to);
    char *out = malloc(sizeof(tls_fixture) - from_len + to_len);
    assert(out);
    memcpy(out, tls_fixture, head);
    memcpy(out + head, to, to_len);
    strcpy(out + head + to_len, at + from_len);
    return out;
}

static void expect_edit_invalid(const char *from, const char *to)
{
    char *pem = edited(from, to);
    uint8_t digest[32];
    if (from_text(pem, digest) != TLS_FINGERPRINT_INVALID) {
        fprintf(stderr, "accepted edit %s -> %s\n", from, to);
        abort();
    }
    free(pem);
}

/* Hash a fixture and compare it with OpenSSL's recorded fingerprint and,
 * when the host has OpenSSL, with a fresh one. Returns the display text. */
static void check_fixture(const char *pem, const char *openssl, uint8_t digest[32],
                          char text[TLS_FINGERPRINT_TEXT_SIZE])
{
    assert(from_text(pem, digest) == TLS_FINGERPRINT_OK);
    tls_fingerprint_format(digest, text);
    /* The display differs from OpenSSL's text only at the line breaks. */
    char joined[TLS_FINGERPRINT_TEXT_SIZE];
    strcpy(joined, text);
    for (char *p = joined; *p; p++)
        if (*p == '\n')
            *p = ':';
    assert(strcmp(joined, openssl) == 0);

    char dir[] = "./tls-openssl-XXXXXX";
    assert(mkdtemp(dir));
    char path[64], command[160], line[160];
    snprintf(path, sizeof(path), "%s/cert", dir);
    write_file(path, pem, strlen(pem));
    snprintf(command, sizeof(command),
             "openssl x509 -noout -fingerprint -sha256 -in %s 2>/dev/null", path);
    FILE *pipe = popen(command, "r");
    assert(pipe);
    bool got = fgets(line, sizeof(line), pipe) != NULL;
    int status = pclose(pipe);
    if (got && status == 0) {
        line[strcspn(line, "\n")] = '\0';
        const char *value = strchr(line, '=');
        assert(value && strcmp(value + 1, openssl) == 0);
        printf("host openssl agrees\n");
    } else {
        printf("host openssl not available; compared with the recorded value\n");
    }
    assert(unlink(path) == 0 && rmdir(dir) == 0);
}

static void test_fixture(void)
{
    char text[TLS_FINGERPRINT_TEXT_SIZE];
    check_fixture(tls_fixture, tls_fixture_openssl, fixture_digest, text);
    assert(strcmp(text, tls_fixture_display) == 0);
    /* The production writer: px5g with Mbed TLS. */
    uint8_t px5g_digest[32];
    check_fixture(tls_fixture_px5g, tls_fixture_px5g_openssl, px5g_digest, text);
    assert(memcmp(px5g_digest, fixture_digest, 32) != 0);

    /* Lowercase and uppercase nibbles at both ends. */
    uint8_t edge[32];
    memset(edge, 0, sizeof(edge));
    edge[0] = 0x0a;
    edge[31] = 0xf0;
    tls_fingerprint_format(edge, text);
    assert(strlen(text) == TLS_FINGERPRINT_TEXT_SIZE - 1);
    assert(!strncmp(text, "0A:00", 5) && !strcmp(text + strlen(text) - 5, "00:F0"));
    assert(text[23] == '\n' && text[47] == '\n' && text[71] == '\n' && text[22] != ':');
}

static void base64_encode(const uint8_t *in, size_t len, char *out)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t n = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < len)
            v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < len)
            v |= in[i + 2];
        out[n++] = alphabet[v >> 18 & 63];
        out[n++] = alphabet[v >> 12 & 63];
        out[n++] = i + 1 < len ? alphabet[v >> 6 & 63] : '=';
        out[n++] = i + 2 < len ? alphabet[v & 63] : '=';
    }
    out[n] = '\0';
}

/* Wrap DER as PEM with lines of the given width. */
static char *pem_wrapped(const uint8_t *der, size_t len, size_t width)
{
    char *b64 = malloc(len / 3 * 4 + 8);
    assert(b64);
    base64_encode(der, len, b64);
    size_t b64_len = strlen(b64);
    char *pem = malloc(b64_len + b64_len / width + 64);
    assert(pem);
    strcpy(pem, "-----BEGIN CERTIFICATE-----\n");
    for (size_t i = 0; i < b64_len; i += width) {
        strncat(pem, b64 + i, width);
        strcat(pem, "\n");
    }
    strcat(pem, "-----END CERTIFICATE-----\n");
    free(b64);
    return pem;
}

static char *pem_of(const uint8_t *der, size_t len)
{
    return pem_wrapped(der, len, 64);
}

/* Every DER length form, padding and final line length agrees with a
 * direct hash of the DER. */
static void test_synthetic_sequences(void)
{
    static uint8_t der[TLS_FINGERPRINT_MAX_DER + 8];
    for (size_t len = 2; len <= sizeof(der); len++) {
        /* Lengths 130 and 259 have no minimal encoding and are skipped. */
        size_t header;
        if (len - 2 < 0x80) {
            header = 2;
            der[1] = (uint8_t)(len - 2);
        } else if (len - 3 >= 0x80 && len - 3 < 0x100) {
            header = 3;
            der[1] = 0x81;
            der[2] = (uint8_t)(len - 3);
        } else if (len >= 4 + 0x100) {
            header = 4;
            der[1] = 0x82;
            der[2] = (uint8_t)((len - 4) >> 8);
            der[3] = (uint8_t)(len - 4);
        } else {
            continue;
        }
        der[0] = 0x30;
        for (size_t i = header; i < len; i++)
            der[i] = (uint8_t)(i * 7 + len);
        char *pem = pem_of(der, len);
        uint8_t digest[32], expected[32];
        tls_fingerprint_result_t result = from_text(pem, digest);
        if (len > TLS_FINGERPRINT_MAX_DER) {
            assert(result == TLS_FINGERPRINT_INVALID);
        } else {
            assert(result == TLS_FINGERPRINT_OK);
            deneb_sha256_t ctx;
            deneb_sha256_init(&ctx);
            deneb_sha256_update(&ctx, der, len);
            deneb_sha256_final(&ctx, expected);
            assert(memcmp(digest, expected, 32) == 0);
        }
        free(pem);
    }

    /* Not one minimal SEQUENCE: wrong tag, long length forms that fit a
     * shorter one, an indefinite length, and a length that does not match. */
    static const uint8_t bad[][6] = {
        {0x31, 0x04, 1, 2, 3, 4},
        {0x30, 0x81, 0x03, 1, 2, 3},
        {0x30, 0x82, 0x00, 0x02, 1, 2},
        {0x30, 0x80, 1, 2, 0, 0},
        {0x30, 0x05, 1, 2, 3, 4},
        {0x30, 0x03, 1, 2, 3, 4},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        char *pem = pem_of(bad[i], sizeof(bad[i]));
        uint8_t digest[32];
        assert(from_text(pem, digest) == TLS_FINGERPRINT_INVALID);
        free(pem);
    }

    /* Valid base64 and DER wrapped at another width, as MIME's 76. */
    der[1] = 0x82;
    der[2] = 0x01;
    der[3] = 0x28;
    static const struct { size_t width; tls_fingerprint_result_t result; } widths[] = {
        {64, TLS_FINGERPRINT_OK}, {65, TLS_FINGERPRINT_INVALID},
        {76, TLS_FINGERPRINT_INVALID}, {63, TLS_FINGERPRINT_INVALID},
    };
    for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
        char *pem = pem_wrapped(der, 4 + 0x128, widths[i].width);
        uint8_t digest[32];
        assert(from_text(pem, digest) == widths[i].result);
        free(pem);
    }

    /* A blank line after a last line of exactly 64 characters. */
    const uint8_t full[48] = {0x30, 46};
    char *pem = pem_of(full, sizeof(full));
    uint8_t digest[32];
    assert(from_text(pem, digest) == TLS_FINGERPRINT_OK);
    char *end = strstr(pem, "-----END");
    assert(end && end[-1] == '\n' && end[-2] != '\n');
    memmove(end + 1, end, strlen(end) + 1);
    *end = '\n';
    assert(from_text(pem, digest) == TLS_FINGERPRINT_INVALID);
    free(pem);
}

static void test_malformed(void)
{
    uint8_t digest[32];
    assert(tls_fingerprint_from_pem(NULL, 0, digest) == TLS_FINGERPRINT_INVALID);
    assert(tls_fingerprint_from_pem(tls_fixture, 0, digest) == TLS_FINGERPRINT_INVALID);
    /* Cut anywhere before the END line's newline. */
    for (size_t len = 0; len < sizeof(tls_fixture) - 1; len++)
        assert(tls_fingerprint_from_pem(tls_fixture, len, digest) == TLS_FINGERPRINT_INVALID);

    expect_edit_invalid("-----BEGIN CERTIFICATE-----\n", "");
    expect_edit_invalid("-----BEGIN CERTIFICATE-----\n", " -----BEGIN CERTIFICATE-----\n");
    expect_edit_invalid("-----BEGIN CERTIFICATE-----\n", "\xef\xbb\xbf-----BEGIN CERTIFICATE-----\n");
    expect_edit_invalid("-----BEGIN CERTIFICATE-----\n", "-----BEGIN X509 CRL-----\n");
    expect_edit_invalid("-----BEGIN CERTIFICATE-----\n", "-----BEGIN CERTIFICATX-----\n");
    expect_edit_invalid("-----BEGIN CERTIFICATE-----\n", "-----BEGIN CERTIFICATE-----\r\n");
    expect_edit_invalid("-----END CERTIFICATE-----\n", "-----END CERTIFICATE-----");
    expect_edit_invalid("-----END CERTIFICATE-----\n", "-----END CERTIFICATE----\n");
    expect_edit_invalid("-----END CERTIFICATE-----\n", "-----END PRIVATE KEY-----\n");
    /* Carriage returns, blank lines, spaces and over-long lines. */
    expect_edit_invalid("zj0EAwIw\n", "zj0EAwIw\r\n");
    expect_edit_invalid("zj0EAwIw\n", "zj0EAwIw\n\n");
    expect_edit_invalid("XU8=\n", "XU8=\n\n");
    expect_edit_invalid("zj0EAwIw\nFjEU", "zj0EAwIwFjEU\n");
    expect_edit_invalid("zj0EAwIw\nFjEU", "zj0EAwIw\n FjEU");
    expect_edit_invalid("MIIB", "MII B");
    /* Inside the signature the DER shape alone would not notice. */
    static const char *const foreign[] = {"Us B", "Us\rB", "Us*B", "Us-B", "Us=B", "Us\xc3\x9f"};
    for (size_t i = 0; i < sizeof(foreign) / sizeof(foreign[0]); i++)
        expect_edit_invalid("UscB", foreign[i]);
    /* A short line before the last one, even when the total is aligned. */
    expect_edit_invalid("iTRvEq9q\n", "iTRv\nEq9q\n");
    /* A missing line, a foreign character and misplaced padding. */
    expect_edit_invalid("FjEUMBIGA1UEAwwLZGVuZWIubG9jYWwwHhcNMjYxMjE1MTYwNDE1WhcNMzYxMjEy\n", "");
    expect_edit_invalid("MIIB", "MII*");
    expect_edit_invalid("MIIB", "MII=");
    expect_edit_invalid("XU8=\n", "XU8\n");
    expect_edit_invalid("XU8=\n", "XU8==\n");
    expect_edit_invalid("XU8=\n", "XU8=AAAA\n");
    /* Non-zero bits under the padding decode to the same bytes elsewhere. */
    expect_edit_invalid("XU8=\n", "XU9=\n");
    /* An empty body. */
    char empty[] = "-----BEGIN CERTIFICATE-----\n-----END CERTIFICATE-----\n";
    assert(from_text(empty, digest) == TLS_FINGERPRINT_INVALID);

    /* Whatever follows the END line is never parsed. */
    char followed[sizeof(tls_fixture) + 64];
    snprintf(followed, sizeof(followed), "%s%s", tls_fixture, TLS_FIXTURE_TRAILER);
    assert(from_text(followed, digest) == TLS_FINGERPRINT_OK);
    assert(memcmp(digest, fixture_digest, 32) == 0);
}

static void test_read(void)
{
    char dir[] = "./tls-read-XXXXXX";
    assert(mkdtemp(dir));
    assert(chdir(dir) == 0);
    uint8_t digest[32];

    assert(tls_fingerprint_read("tls", "server.pem", digest) == TLS_FINGERPRINT_ABSENT);
    assert(mkdir("tls", 0700) == 0);
    assert(tls_fingerprint_read("tls", "server.pem", digest) == TLS_FINGERPRINT_ABSENT);

    /* The installed layout: the certificate, then the key. */
    char combined[sizeof(tls_fixture) + 64];
    int len = snprintf(combined, sizeof(combined), "%s%s", tls_fixture, TLS_FIXTURE_TRAILER);
    write_file("tls/server.pem", combined, (size_t)len);
    memset(digest, 0, sizeof(digest));
    assert(tls_fingerprint_read("tls", "server.pem", digest) == TLS_FINGERPRINT_OK);
    assert(memcmp(digest, fixture_digest, 32) == 0);

    /* The copy of the file, key included, is zero when the file closes,
     * also after interrupted reads. */
    watch_reads(SIZE_MAX, 0, 2);
    assert(tls_fingerprint_read("tls", "server.pem", digest) == TLS_FINGERPRINT_OK);
    assert(closed_seen && closed_wiped && watched_len == (size_t)len && eintr_reads == 0);
    /* A file that ends early, here just after the certificate, is refused. */
    watch_reads(sizeof(tls_fixture) - 1, 0, 0);
    assert(tls_fingerprint_read("tls", "server.pem", digest) == TLS_FINGERPRINT_INVALID);
    assert(closed_seen && closed_wiped && watched_len == sizeof(tls_fixture) - 1);
    /* A read error after part of the file. */
    watch_reads(100, EIO, 0);
    assert(tls_fingerprint_read("tls", "server.pem", digest) == TLS_FINGERPRINT_INVALID);
    assert(closed_seen && closed_wiped && watched_len == 100);
    watch = false;

    assert(tls_fingerprint_read("tls", "", digest) == TLS_FINGERPRINT_INVALID);
    assert(tls_fingerprint_read("tls", "../tls/server.pem", digest) == TLS_FINGERPRINT_INVALID);
    assert(tls_fingerprint_read(NULL, "server.pem", digest) == TLS_FINGERPRINT_INVALID);

    /* Links: the file and the directory. */
    assert(symlink("server.pem", "tls/linked.pem") == 0);
    assert(tls_fingerprint_read("tls", "linked.pem", digest) == TLS_FINGERPRINT_INVALID);
    assert(symlink("tls", "tls-link") == 0);
    assert(tls_fingerprint_read("tls-link", "server.pem", digest) == TLS_FINGERPRINT_INVALID);
    assert(symlink("missing.pem", "tls/dangling.pem") == 0);
    assert(tls_fingerprint_read("tls", "dangling.pem", digest) == TLS_FINGERPRINT_INVALID);

    /* Not a regular file. The FIFO must not block. */
    assert(mkdir("tls/dir.pem", 0700) == 0);
    assert(tls_fingerprint_read("tls", "dir.pem", digest) == TLS_FINGERPRINT_INVALID);
    assert(mkfifo("tls/fifo.pem", 0600) == 0);
    assert(tls_fingerprint_read("tls", "fifo.pem", digest) == TLS_FINGERPRINT_INVALID);
    write_file("plain", "x", 1);
    assert(tls_fingerprint_read("plain", "server.pem", digest) == TLS_FINGERPRINT_INVALID);

    /* Empty, at the size limit and one byte over it. */
    write_file("tls/empty.pem", "", 0);
    assert(tls_fingerprint_read("tls", "empty.pem", digest) == TLS_FINGERPRINT_INVALID);
    static char big[TLS_FINGERPRINT_MAX_FILE + 1];
    memset(big, 'x', sizeof(big));
    memcpy(big, tls_fixture, sizeof(tls_fixture) - 1);
    write_file("tls/limit.pem", big, TLS_FINGERPRINT_MAX_FILE);
    assert(tls_fingerprint_read("tls", "limit.pem", digest) == TLS_FINGERPRINT_OK);
    write_file("tls/over.pem", big, sizeof(big));
    assert(tls_fingerprint_read("tls", "over.pem", digest) == TLS_FINGERPRINT_INVALID);

    /* A malformed file is refused, and so is an unreadable directory
     * for anyone but root. */
    write_file("tls/bad.pem", tls_fixture, sizeof(tls_fixture) - 3);
    assert(tls_fingerprint_read("tls", "bad.pem", digest) == TLS_FINGERPRINT_INVALID);
    if (geteuid() != 0) {
        assert(chmod("tls", 0) == 0);
        assert(tls_fingerprint_read("tls", "server.pem", digest) == TLS_FINGERPRINT_INVALID);
        assert(chmod("tls", 0700) == 0);
    }

    const char *files[] = {"tls/server.pem", "tls/linked.pem", "tls-link", "tls/dangling.pem",
                           "tls/fifo.pem", "plain", "tls/empty.pem", "tls/limit.pem",
                           "tls/over.pem", "tls/bad.pem"};
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
        assert(unlink(files[i]) == 0);
    assert(rmdir("tls/dir.pem") == 0 && rmdir("tls") == 0);
    assert(chdir("..") == 0 && rmdir(dir) == 0);
}

int main(void)
{
    test_fixture();
    test_synthetic_sequences();
    test_malformed();
    test_read();
    printf("tls fingerprint tests passed\n");
    return 0;
}
