/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_USB_MEDIA_H
#define DENEB_USB_MEDIA_H
#include <stdbool.h>
#include <stddef.h>

/* UI thread only. A completed lookup returns true, with zero for an absent drive.
 * A missed reply returns false and clears the output. */
bool usb_media_lookup(unsigned long long *drive);
int usb_identity_child(void);

/* Scanner only. Verify a descriptor against the child's private mount. */
unsigned long long usb_media_id(int fd);
/* For files between two live directory checks, verify just the mount ID. */
bool usb_media_on_mount(int fd);
/* One call per scanner. Return the verified disk sequence or zero. */
unsigned long long usb_media_root(const char *drive, char *path, size_t size);
int usb_scan_child(const char *drive, const char *offset, const char *name);
int usb_update_child(const char *drive);
#endif
