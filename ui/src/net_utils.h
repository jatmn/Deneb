/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Shared network utility functions for wifi_setup and eth_setup.
 * Keep this file minimal — only functions used by both modules.
 */

#ifndef NET_UTILS_H
#define NET_UTILS_H

#include <stdbool.h>
#include <stddef.h>

/* The installed image reads each file through a short child with its own
 * read-only mount. Other builds read an already mounted drive. */
#if defined(DENEB_USB_MEDIA) && !defined(DENEB_RAM_PREVIEW)
#define NET_USB_IMPORT_CHILD 1
#define NET_NO_USB_KEY "preview.no_usb"
#else
#define NET_NO_USB_KEY "network.no_usb"
#endif

typedef enum {
    NET_USB_CONFIG_FOUND = 0,
    NET_USB_CONFIG_NO_USB,
    NET_USB_CONFIG_NO_FILE,
    NET_USB_CONFIG_BUSY,        /* The drive is mounted for Print from USB */
    NET_USB_CONFIG_INVALID,     /* A link or other non-regular file, or too large */
    NET_USB_CONFIG_FAILED,      /* Timeout, read error or a replaced drive */
} net_usb_config_result_t;

/* Exact bounds for wifi.txt and eth.txt. Longer files and lines are
 * refused, never truncated or split. */
#define NET_CONFIG_MAX_FILE 4096
#define NET_CONFIG_MAX_LINE 256

/**
 * Remove trailing CR/LF characters in-place.
 */
void net_chomp(char *s);

/**
 * Trim leading and trailing whitespace in-place.
 */
void net_trim(char *s);

/** Apply one UCI option using a literal key=value argument. */
int net_uci_option(char *operation, const char *key, const char *value);

/** Run a UCI command, optionally saving changes in a private directory. */
int net_uci_run(char *stage, char *operation, char *argument);

/**
 * Lowercase a string in-place.
 */
void net_str_lower(char *s);

/**
 * Run a command and capture stdout into dst with trailing CR/LF removed.
 */
void net_read_command(char *dst, size_t dst_size, const char *cmd);

/**
 * USB mount points to check, NULL-terminated.
 */
extern const char *net_usb_mount_points[];

/**
 * Scan USB mount points for a config file.
 */
net_usb_config_result_t net_find_usb_config(const char *filename,
                                            char *path_out,
                                            int path_size);

/**
 * Read one network file from the USB drive. text must hold more than
 * NET_CONFIG_MAX_FILE bytes and is NUL-terminated. Clear it after use.
 */
net_usb_config_result_t net_read_usb_config(const char *filename, char *text,
                                            size_t size, size_t *length);

/** Builds without the USB owner: read one already mounted file with the same limits. */
net_usb_config_result_t net_read_config_file(const char *path, char *text,
                                             size_t size, size_t *length);

/** Locale key for a failed read. */
const char *net_usb_config_error(net_usb_config_result_t result,
                                 const char *missing_key, const char *invalid_key);

/**
 * Return the next setting of a file read by net_read_usb_config: 1 with a
 * lowercased key and a trimmed value, 0 at the end, -1 for a malformed
 * file. Blank lines and lines starting with # or ; are skipped. Lines must
 * fit in line_size including the terminator, with an optional CR before
 * LF. Control characters and lines without = are malformed.
 */
int net_next_setting(const char **cursor, const char *end, char *line,
                     size_t line_size, char **key, char **value);
/** Skip a leading UTF-8 byte order mark. */
const char *net_skip_bom(const char *text, size_t *length);
/** Copy a setting once. A repeated setting or a longer value fails. */
bool net_take(char *field, size_t size, const char *value,
              unsigned *seen, unsigned bit);
bool net_valid_ipv4(const char *text);
/** One or more IPv4 or IPv6 addresses separated by spaces, commas or semicolons. */
bool net_valid_address_list(const char *text);
/** A host name of letters, digits, hyphens and dots, at most 63 bytes. */
bool net_valid_hostname(const char *text);
/** One or more host names or addresses, separated as above. */
bool net_valid_server_list(const char *text);
/** Clear credentials and file contents so they do not outlive their use. */
void net_forget(void *data, size_t size);

#endif /* NET_UTILS_H */
