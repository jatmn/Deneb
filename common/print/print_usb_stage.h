/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINT_USB_STAGE_H
#define DENEB_PRINT_USB_STAGE_H

#include <errno.h>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

/* Touchscreen and Web USB copies stage one plain file in this card folder,
 * beside the spool, and only while they hold the spool lock. Every job is
 * published in the spool, so no job or other writer uses this name. */
#define DENEB_PRINT_JOB_USB_STAGE_NAME ".deneb-usb-import"
#define DENEB_PRINT_JOB_USB_STAGE_FILE "job"

/* Open the staging folder on a card volume and remove a staging file left
 * by a copy that was forced to stop. Only a plain file under the staging
 * name counts. Anything else in the folder stays. The caller holds the
 * spool lock or keeps every card user out. Returns the folder once no
 * staging file is left, or -1 with errno set: ENOENT means no folder.
 * A failed lookup or removal never passes for an absent file. */
static inline int deneb_print_job_usb_stage_reclaim(int volume)
{
    struct open_how how = {
        .flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW,
        .resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_XDEV
    };
    int folder = (int)syscall(SYS_openat2, volume, DENEB_PRINT_JOB_USB_STAGE_NAME, &how, sizeof(how));
    if (folder < 0)
        return -1;
    struct stat st;
    if (fstatat(folder, DENEB_PRINT_JOB_USB_STAGE_FILE, &st, AT_SYMLINK_NOFOLLOW)) {
        if (errno == ENOENT)
            return folder;
    } else if (!S_ISREG(st.st_mode) || !unlinkat(folder, DENEB_PRINT_JOB_USB_STAGE_FILE, 0) ||
               errno == ENOENT) {
        return folder;
    }
    int error = errno;
    close(folder);
    errno = error;
    return -1;
}

#endif
