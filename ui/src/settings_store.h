/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_SETTINGS_STORE_H
#define DENEB_SETTINGS_STORE_H

#define DENEB_SAVE_UNCONFIRMED (-2)
static inline const char *deneb_save_error_key(int result)
{
    return result == DENEB_SAVE_UNCONFIRMED ? "settings.save_unconfirmed" : "settings.save_failed";
}

/* Supply the expected key and a validated assignment. Every save uses
 * its own delta directory, including on the legacy overlay. */
int deneb_settings_save(char *option, char *assignment);

#ifdef DENEB_IMAGE_BOOT
/* Null-terminated list of validated Deneb assignments for one commit. */
int deneb_settings_save_group(char *const assignments[]);
#endif

#endif
