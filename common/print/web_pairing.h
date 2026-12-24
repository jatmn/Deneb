/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_WEB_PAIRING_H
#define DENEB_WEB_PAIRING_H

/* The one-use code for Web setup and for credential changes in Open Access.
 * The console and the touchscreen create it. The Web API consumes it. */
#if defined(DENEB_IMAGE_STORAGE) && !defined(DENEB_WEB_PAIR_PATH)
#define DENEB_WEB_PAIR_PATH "/var/run/deneb-web-pair"
#endif
#define DENEB_WEB_PAIR_DIGITS 16
#define DENEB_WEB_PAIR_SECONDS 300

/* Replace any earlier code. Returns 0, or -1 with an empty code. */
int web_pair_create(char code[DENEB_WEB_PAIR_DIGITS + 1]);
/* Seconds for which this code is still accepted. 0 once it is used,
 * replaced or expired. */
int web_pair_remaining(const char *code);
int web_pair_consume(const char *code);
#endif
