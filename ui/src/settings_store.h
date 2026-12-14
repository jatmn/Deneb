/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_SETTINGS_STORE_H
#define DENEB_SETTINGS_STORE_H

/* Supply a validated assignment. Legacy overlays need the option for
 * revert, while image builds use a private delta directory. */
int deneb_settings_save(char *option, char *assignment);

#ifdef DENEB_IMAGE_BOOT
/* Null-terminated list of validated Deneb assignments for one commit. */
int deneb_settings_save_group(char *const assignments[]);
#endif

#endif
