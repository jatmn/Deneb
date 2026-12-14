/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_USB_MEDIA_H
#define DENEB_USB_MEDIA_H
#include <stdbool.h>
#include <stddef.h>

/* Called serially by the interactive RAM settings worker. */
/* A stale volume still belongs to us. Only normal eject is permitted. */
enum usb_status { USB_UNAVAILABLE, USB_CLOSED, USB_OPEN, USB_STALE, USB_DRAINING };
enum usb_status usb_media_status(void);
/* Zero unless the current drive is open and matches fd when supplied. */
unsigned long long usb_media_id(int fd);
/* False while settings owns the lock. Retry without changing pages. */
bool usb_media_try_current(unsigned long long *id);
bool usb_media_root(unsigned long long expected, char *path, size_t size);
bool usb_media_set(bool open_drive);
int usb_scan_child(const char *drive, const char *offset, const char *name);
#endif
