/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_CURA_IDENTITY_H
#define DENEB_CURA_IDENTITY_H

/* What Cura reads to recognize the printer. deneb-mdns announces both values.
 * GET /api/v1/system returns them when a person adds the printer by address.
 * The Deneb plugin maps this machine to Cura's UltiMaker 2+ Connect. Cura
 * refuses a version below 4.0.0, so this is not the version of Deneb. */
#define DENEB_CURA_MACHINE "deneb_um2c"
#define DENEB_CURA_CONNECT_VERSION "4.0.0"

#endif
