/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_SCREEN_IMAGE_INSTALL_H
#define DENEB_SCREEN_IMAGE_INSTALL_H

#include "install_file.h"

#include <stdbool.h>
#include <string.h>

/* OpenWrt's usign and the trusted key the image build installs. */
#ifndef DENEB_USIGN
#define DENEB_USIGN "/usr/bin/usign"
#endif
#ifndef DENEB_UPDATE_KEY
#define DENEB_UPDATE_KEY "/usr/share/deneb/update-key.pub"
#endif

/* A file the update scan found that may be offered for installation: a
 * Deneb image with a valid signature or UltiMaker firmware. The scan's
 * verdict only selects it. The install screen copies it and decides again
 * on the copy. root is NULL for the detached USB mount. */
enum { INSTALL_CHOICES = 3, INSTALL_NAME = 64 };
struct install_choice {
    int kind;
    const char *root;
    unsigned long long drive;
    char name[INSTALL_NAME];
};

static inline bool install_choice_kind(int kind)
{
    return kind == INSTALL_FILE_DENEB_SIGNED_VALID || kind == INSTALL_FILE_STOCK_ULTIMAKER;
}

/* A name the copy child can open: one entry of the scanned directory. */
static inline bool install_choice_name(const char *name)
{
    size_t n = 0;
    for (; name[n]; ++n)
        if (n >= INSTALL_NAME - 1 || name[n] == '/' || (unsigned char)name[n] < 0x20 || name[n] == 0x7f)
            return false;
    return n && strcmp(name, ".") && strcmp(name, "..");
}

/* The updating state, which cannot be left. Nothing may cover it. */
struct screen_ops;
extern const struct screen_ops screen_image_installing;

/* UI thread. Open the installer for the files of the last complete scan. */
void image_install_offer(const struct install_choice *choices, int count);

/* The copy child: copy NAME from the detached USB mount of DRIVE into the
 * private file whose "device:inode" is IDENTITY. */
int usb_install_copy_child(const char *drive, const char *name, const char *identity);

#endif
