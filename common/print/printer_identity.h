/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_PRINTER_IDENTITY_H
#define DENEB_COMMON_PRINTER_IDENTITY_H

#include <stddef.h>

#define DENEB_PRINTER_DEFAULT_HOSTNAME "deneb"
#define DENEB_PRINTER_DEFAULT_GUID "00000000-0000-0000-0000-000000000000"
#define DENEB_PRINTER_UNAVAILABLE_ID "Unavailable"

void deneb_printer_identity_copy_line_or_default(const char *value,
                                                 const char *fallback,
                                                 char *out,
                                                 size_t out_sz);
void deneb_printer_identity_hostname(char *out, size_t out_sz);
void deneb_printer_identity_friendly_name(char *out, size_t out_sz);
/* Save what is staged in the UCI packages "system" and "network", and in
 * other_package unless it is NULL. A name that is not empty must be a valid
 * hostname. It becomes the printer name and is used at once. dhcp_option is
 * the UCI option with the name one network interface sends to DHCP.
 * Returns 0 when everything is saved and in use. On -1 the running name is
 * the old one, nothing stays staged, and the packages saved before the
 * failure get their previous settings back. If that cannot be written
 * either, they keep the new ones. "network" is saved last, so it never does. */
int deneb_printer_identity_save(const char *name, const char *dhcp_option,
                                const char *other_package);
void deneb_printer_identity_normalize_guid(const char *value,
                                            char *out, size_t out_sz);
void deneb_printer_identity_guid(char *out, size_t out_sz);
void deneb_printer_identity_display_id(char *out, size_t out_sz);

#endif
