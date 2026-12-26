/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_USB_IMPORT_H
#define DENEB_USB_IMPORT_H
#include "material_catalog.h"
#include <stddef.h>

/* Installed image only. Each import runs in one short child with its own
 * private read-only mount of the drive (see usb_media.c). The child reads
 * and checks the files, unmounts and exits before the caller gets a reply,
 * so the caller never holds the mount. Worker threads only: a call can
 * wait up to the USB child timeout. */
typedef enum {
    USB_IMPORT_OK,
    USB_IMPORT_NO_DRIVE,    /* Absent, not FAT, or replaced while mounting */
    USB_IMPORT_BUSY,        /* Already mounted, for example by Print from USB */
    USB_IMPORT_NO_FILE,
    USB_IMPORT_INVALID,     /* A link, device or other non-regular file, or too large */
    USB_IMPORT_FAILED,      /* Timeout, read error or a drive replaced while reading */
} usb_import_result_t;

/* One regular file in the root of the drive. text receives at most
 * USB_IMPORT_TEXT_MAX bytes and a terminating NUL, so size must be larger. */
#define USB_IMPORT_TEXT_MAX 4096
usb_import_result_t usb_import_text(const char *name, char *text, size_t size, size_t *length);
int usb_text_child(const char *name);

/* Material profiles anywhere within DENEB_MATERIAL_IMPORT_MAX_DEPTH folders
 * of the root, parsed with the catalog's own limits, as files or in the .umm
 * and .ufp archives of Cura. One record per GUID. refused counts profiles and
 * archives that could not be read or parsed, links and other non-regular files
 * with such a name, profile files for filament that does not fit this printer,
 * and anything past the entry or profile limits. An entry is a name in a folder
 * or in an archive. In an archive, profiles for other filament and those that
 * are built in at this version or a newer one are skipped without counting.
 * The reply has to fit in one datagram. */
#define USB_IMPORT_MATERIAL_ENTRIES 4096
#define USB_IMPORT_MATERIAL_LIMIT 256
typedef struct {
    int status;
    unsigned refused;
    unsigned count;
    deneb_material_record_t records[USB_IMPORT_MATERIAL_LIMIT];
} usb_material_import_t;
usb_import_result_t usb_import_materials(usb_material_import_t *result);
int usb_materials_child(void);
#ifdef DENEB_IMAGE_ADMIN
int usb_jobs_child(int argc, char *argv[]);
#endif
#endif
