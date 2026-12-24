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
/* Save a valid hostname as the printer name and use it at once. dhcp_option
 * is the UCI option with the name one network interface sends to DHCP.
 * Returns 0 when the name is saved and in use. On -1 the running name is
 * the old one. */
int deneb_printer_identity_set_name(const char *name, const char *dhcp_option);
void deneb_printer_identity_normalize_guid(const char *value,
                                            char *out, size_t out_sz);
void deneb_printer_identity_guid(char *out, size_t out_sz);
void deneb_printer_identity_display_id(char *out, size_t out_sz);

#endif
