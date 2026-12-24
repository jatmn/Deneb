/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_SAVED_JOB_H
#define DENEB_SAVED_JOB_H

#include <stdbool.h>
#include <sys/stat.h>

/* A selection identifies the file and the card approval at listing time.
 * The receipt is replaced when a different card is accepted. Never send
 * its contents, or trust a directory offset as authority to delete.
 * False when the entry is not one ordinary, linked-once print file. */
bool deneb_saved_job_id(const struct stat *approval, const char *name,
                        const struct stat *entry, char id[65]);

typedef enum {
    DENEB_SAVED_DELETE_DONE,
    DENEB_SAVED_DELETE_UNKNOWN, /* Removed, but the card did not confirm it. */
    DENEB_SAVED_DELETE_BUSY,    /* A print, an upload or a reader uses the card. */
    DENEB_SAVED_DELETE_CHANGED, /* Not the listed file, or not its card. */
    DENEB_SAVED_DELETE_FAILED
} deneb_saved_delete_t;

/* The only code that deletes a saved job, for the Web API and the
 * touchscreen. Call it on a worker with the leaf name and id from a
 * listing. The caller reserves the empty print queue, asks the print
 * service whether it is idle, and keeps the reservation until this
 * returns. The caller must not hold a card lease of its own. */
deneb_saved_delete_t deneb_saved_job_delete(const char *name, const char id[65]);

#endif
