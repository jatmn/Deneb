/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_SETTINGS_STORE_H
#define DENEB_SETTINGS_STORE_H

/* The caller supplies a validated UCI assignment and the corresponding
 * option to revert if commit fails. Return zero only on a saved setting. */
int deneb_settings_save(char *option, char *assignment);

#endif
