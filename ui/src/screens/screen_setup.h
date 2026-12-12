/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_SCREEN_SETUP_H
#define DENEB_SCREEN_SETUP_H
#include <stdbool.h>

/* Run only on an interactive image with an initialized screen manager. */
bool deneb_setup_begin(void);
bool deneb_setup_active(void);
#endif
