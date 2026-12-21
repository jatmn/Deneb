/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_PLATE_H
#define DENEB_PRINTSVC_PLATE_H

#include "service.h"

/* The settings path must remain valid for the lifetime of the service.
 * Restore at startup, before accepting any requests. Failure blocks all
 * claims until a successful retry, even if the marker disappears. */
bool deneb_plate_restore(deneb_print_service_t *svc, const char *directory);
bool deneb_plate_claim(deneb_print_service_t *svc);
bool deneb_plate_clear(deneb_print_service_t *svc, uint64_t token);

#endif
