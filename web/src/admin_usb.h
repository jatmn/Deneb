/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_ADMIN_USB_H
#define DENEB_ADMIN_USB_H

#include "api_http.h"
#include <stdbool.h>

bool admin_usb_available(enum admin_action action);
bool admin_usb_valid(bool save, const char *request);
/* Only the single administration worker runs the bounded media child. */
void admin_usb_execute(http_response_t *resp);

#endif
