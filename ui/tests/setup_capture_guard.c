/* SPDX-License-Identifier: MPL-2.0 */
/* Linked into a copy of the installed catalog renderer. Capturing a setup
 * example, startup included, must not inspect or prepare real media, start
 * the wizard or save its completion marker: each such call aborts. */
#define SETUP_CAPTURE_WRAPPERS
#include "setup_guard.h"

FORBID_SETUP(bool, deneb_setup_begin, void)
