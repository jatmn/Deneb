/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINT_IMPORT_H
#define DENEB_PRINT_IMPORT_H

#include "print_preview.h"
#include "sd_card.h"
#include "usb_media.h"
#include <unistd.h>

static inline bool print_saved_leaf(const char *name)
{
    const unsigned char *p = (const unsigned char *)name;
    while (*p >= 32 && *p != 127 && *p != '\\' && *p != '/')
        ++p;
    return !*p && *name && *name != '.';
}

static inline bool print_card_current(const deneb_sd_lease_t *lease, const struct stat *approval)
{
    int pin = deneb_sd_pin_approval();
    if (pin < 0)
        return false;
    bool current = deneb_print_job_identity_current(pin, approval) && deneb_sd_lease_current(lease);
    close(pin);
    return current;
}

/* Copy all request data before starting the worker. It owns the duplicate
 * USB descriptor and hands off a pinned saved review or an error. */
typedef struct {
    int source;
    char relative[128];
    usb_print_mount_t mount;
    struct stat listed, approval;
    atomic_bool cancel, handoff, done;
    const char *error;
    deneb_print_job_upload_storage_plan_t saved;
    struct stat published;
    deneb_sd_lease_t card;
    int reader;
    print_preview_t review; /* USB token on entry, saved review on success. */
    unsigned char *pixels;
} print_import_t;

/* Also the exit codes of the installed Web Jobs child. */
typedef enum {
    PRINT_SAVE_OK, PRINT_SAVE_FAILED, PRINT_SAVE_NO_USB, PRINT_SAVE_BUSY,
    PRINT_SAVE_CHANGED, PRINT_SAVE_EXISTS, PRINT_SAVE_NO_SPACE
} print_save_result_t;

bool print_import_plan(const char *leaf, deneb_print_job_upload_storage_plan_t *plan);
/* The caller owns the source descriptor and ready card lease. The Web child
 * supplies a private root and a live idle check to run under the queue lock.
 * The touchscreen worker uses its published USB mount with -1 and NULL. */
print_save_result_t print_import_save(print_import_t *job, int private_root,
                                      bool (*confirm_idle)(void));
void *print_import_worker(void *request);
void print_import_cancel(print_import_t *job);
#endif
