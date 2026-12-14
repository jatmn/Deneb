/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_USB_MEDIA_H
#define DENEB_USB_MEDIA_H
#include <stdbool.h>
#include <stddef.h>

/* A completed lookup returns true, with zero for an absent drive.
 * A missed reply returns false and clears the output. */
bool usb_media_lookup(unsigned long long *drive);

/* A new operation always requires a fresh, positive identity. */
static inline unsigned long long usb_media_current(void)
{
    unsigned long long drive;
    return usb_media_lookup(&drive) ? drive : 0;
}
/* Scanner only. Verify a descriptor against the child's private mount. */
unsigned long long usb_media_id(int fd);
/* One call per short-lived scanner. The root is valid only in that child. */
bool usb_media_root(unsigned long long expected, char *path, size_t size);
int usb_scan_child(const char *drive, const char *offset, const char *name);
#endif
