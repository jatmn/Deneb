/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * SHA-256 fingerprint of the Web UI certificate, for the touchscreen.
 * Read-only: no network access and no write path.
 */

#ifndef TLS_FINGERPRINT_H
#define TLS_FINGERPRINT_H

#include <stddef.h>
#include <stdint.h>

#ifndef DENEB_WEB_TLS_DIR
#define DENEB_WEB_TLS_DIR "/etc/deneb/tls"
#endif
#define DENEB_WEB_TLS_FILE "server.pem"

/* The P-256 certificate and key are under 1 KiB. Larger files are refused. */
#define TLS_FINGERPRINT_MAX_FILE 8192
#define TLS_FINGERPRINT_MAX_DER 4096
/* 32 hex pairs, 31 separators and the terminator. */
#define TLS_FINGERPRINT_TEXT_SIZE 96

typedef enum {
    TLS_FINGERPRINT_OK = 0,
    TLS_FINGERPRINT_ABSENT,   /* No certificate has been made yet */
    TLS_FINGERPRINT_INVALID,  /* A link, not a regular file, too large or malformed */
} tls_fingerprint_result_t;

/* Hash the DER of the PEM certificate that starts the buffer. Lines end in
 * LF, every body line but the last has 64 characters, the base64 is
 * canonical and the DER is one SEQUENCE. What follows the END line, such as
 * the private key, is never parsed. */
tls_fingerprint_result_t tls_fingerprint_from_pem(const char *pem, size_t len,
                                                  uint8_t digest[32]);

/* Open dir and then name inside it, both without following a link, and hash
 * the certificate of a regular file of at most TLS_FINGERPRINT_MAX_FILE
 * bytes. The copy of the file, which holds the private key, is wiped. */
tls_fingerprint_result_t tls_fingerprint_read(const char *dir, const char *name,
                                              uint8_t digest[32]);

/* Uppercase hex pairs as `openssl x509 -fingerprint -sha256` prints them,
 * with a line break instead of the colon after every eighth pair. */
void tls_fingerprint_format(const uint8_t digest[32],
                            char out[TLS_FINGERPRINT_TEXT_SIZE]);

#endif
