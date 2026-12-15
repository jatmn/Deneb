/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_DIGITAL_FACTORY_SERVICE_H
#define DENEB_DIGITAL_FACTORY_SERVICE_H

/* All three image packages set DENEB_IMAGE_STORAGE. The legacy updater
 * replaces the stock init script in place and retains its original name. */
#ifdef DENEB_IMAGE_STORAGE
#define DENEB_DF_INIT "/etc/init.d/deneb-dfsvc"
#else
#define DENEB_DF_INIT "/etc/init.d/digitalfactory"
#endif

#endif
