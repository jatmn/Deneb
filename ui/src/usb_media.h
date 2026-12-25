/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_USB_MEDIA_H
#define DENEB_USB_MEDIA_H
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>

/* The oldest request whose answer a lookup still accepts. Keep it above
 * the slowest refresh period of a screen that polls, now 1000 ms, or a
 * helper that is late on every reply never answers that screen. */
#define USB_LOOKUP_FRESH_MS 2000

/* UI thread only. It waits at most 10 ms for the helper. READY sets the
 * drive, zero when none is present. PENDING means the helper has not
 * answered yet: ask again on a later tick. FAILED means it has been late
 * for DENEB_USB_TIMEOUT_MS, has exited or cannot start, and the next lookup
 * starts another one. PENDING and FAILED clear the output.
 *
 * Pass the drive that the screen shows, so that it stays the answer while
 * it is there, whatever else is plugged in. Pass zero to find any drive.
 *
 * Freshness: the helper reads the drive only after it receives a request.
 * READY reports a reading whose request a lookup sent no more than
 * USB_LOOKUP_FRESH_MS before this call and after the last
 * usb_media_lookup_fresh() or usb_media_lookup_end(). An answer to any
 * other request is discarded and asked again. So a helper that needs more
 * than 10 ms for every reply answers on a later tick, yet no reading is
 * older than that limit, was requested before the operator's tap or was
 * requested by a screen that has closed. After READY no request is open:
 * the next answer belongs to a request sent later. Without one of those
 * two calls the reading can predate the lookup, and the drive can change
 * after any reading, so whatever opens the drive must check it again. */
typedef enum { USB_LOOKUP_READY, USB_LOOKUP_PENDING, USB_LOOKUP_FAILED } usb_lookup_t;
usb_lookup_t usb_media_lookup(unsigned long long *drive);
/* Call before the first lookup of a scan that the operator asked for. A
 * refresh may have left a request open from before the tap; its answer is
 * not used. The time already spent waiting still counts, so repeated taps
 * cannot keep a hung helper. */
void usb_media_lookup_fresh(void);
/* A screen that polls calls this when it closes. The next screen never
 * receives the answer to a request of this one, nor its time spent waiting. */
void usb_media_lookup_end(void);
int usb_identity_child(void);

/* Scanner only. Verify a descriptor against the child's private mount. */
unsigned long long usb_media_id(int fd);
/* For files between two live directory checks, verify just the mount ID. */
bool usb_media_on_mount(int fd);
/* Never on the UI thread. An entry of a FAT drive can be hidden whatever
 * its name is: Windows marks System Volume Information this way. Returns
 * 1 for a hidden entry, 0 for a visible one and -1 when the attributes
 * cannot be read. USB lists skip a hidden entry. */
int usb_media_hidden(int fd);
/* One call per scanner. Return the verified disk sequence or zero. */
unsigned long long usb_media_root(const char *drive, char *path, size_t size);
int usb_scan_child(const char *drive, const char *offset, const char *folder, const char *name);
int usb_update_child(const char *drive);

/* Installed image only. Worker threads may wait up to the child timeout.
 * Export one redacted summary through a short writable mount. Returns a
 * deneb_export_result_t only after the child has unmounted and exited. */
#ifndef DENEB_RAM_PREVIEW
/* Not declared in the read-only RAM preview. deneb-ui builds with
 * -Werror=implicit-function-declaration, so a call there fails to compile
 * on every compiler instead of failing to link only in unoptimised builds. */
int usb_media_export(const char *summary);
int usb_export_child(const char *summary);
int usb_web_updates_child(bool versions);
#endif
/* Import child only. Open the root of a private read-only mount of the
 * drive present now. usb_media_id(root) names that drive. Returns
 * USB_MEDIA_ABSENT when no FAT drive can be mounted and USB_MEDIA_BUSY when
 * the partition is already mounted. Release the root before replying. */
enum { USB_MEDIA_ABSENT = -1, USB_MEDIA_BUSY = -2 };
int usb_media_import_root(void);
void usb_media_import_done(int root);
/* The print service opens a USB job by path and streams it from that
 * descriptor, so Print from USB names one read-only mount while it is open.
 * A failed refresh leaves the path untrusted. Do not scan it. */
typedef struct {
    unsigned long long disk, mount;
} usb_print_mount_t;
bool usb_media_publish(const atomic_bool *cancel, usb_print_mount_t *receipt);
/* Worker only. Match both the published mount and the live USB disk. */
bool usb_media_print_current(const usb_print_mount_t *receipt, int fd);
int usb_publish_child(void);
/* Never blocks on the drive. An open print descriptor keeps its volume. */
void usb_media_unpublish(void);
#endif
