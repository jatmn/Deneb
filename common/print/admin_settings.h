/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_ADMIN_SETTINGS_H
#define DENEB_ADMIN_SETTINGS_H
#include <stdbool.h>

/* Installed image only. Queries return 1 on, 0 off, -1 unavailable. */
int deneb_ssh_running(void);
bool deneb_ssh_set(bool enabled);
bool deneb_ssh_password_valid(const char *password);
bool deneb_ssh_password_set(const char *password);
int deneb_web_pages_enabled(void);
bool deneb_web_pages_set(bool enabled);

#endif
