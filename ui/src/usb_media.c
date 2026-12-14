/* SPDX-License-Identifier: MPL-2.0 */
#include "usb_media.h"

#if defined(BACKEND_COMM_STUB) && !defined(DENEB_USB_FIXTURE)
enum usb_status usb_media_status(void) { return USB_UNAVAILABLE; }
bool usb_media_set(bool open_drive) { (void)open_drive; return false; }
#else
#include "print_job_file.h"
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define DEVICE "/dev/sda1"
#define TARGET DENEB_PRINT_JOB_USB_SCAN_DIR
#define FLAGS (MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC)

/* Only the fixed first partition on a USB disk. Never probe the internal
 * flash, the card, or a filesystem selected by a filename on the medium. */
static bool usb_partition(void)
{
    struct stat st;
    char path[PATH_MAX];
    if (lstat(DEVICE, &st) || !S_ISBLK(st.st_mode) || st.st_rdev != makedev(8, 1) ||
        !realpath("/sys/dev/block/8:1", path))
        return false;
    const char *disk = strstr(path, "/block/sda/sda1");
    if (!disk || strcmp(disk, "/block/sda/sda1"))
        return false;
    for (const char *bus = path; (bus = strstr(bus, "/usb")); ) {
        bus += 4;
        if (*bus >= '1' && *bus <= '9' && bus[strspn(bus, "0123456789")] == '/')
            return true;
    }
    return false;
}

static bool protected_mount(char *options)
{
    unsigned flags = 0;
    char *save;
    for (char *s = strtok_r(options, ",", &save); s; s = strtok_r(NULL, ",", &save)) {
        if (!strcmp(s, "ro")) flags |= MS_RDONLY;
        if (!strcmp(s, "nosuid")) flags |= MS_NOSUID;
        if (!strcmp(s, "nodev")) flags |= MS_NODEV;
        if (!strcmp(s, "noexec")) flags |= MS_NOEXEC;
    }
    return flags == FLAGS;
}

/* Reject a different mount at the destination or this partition mounted
 * elsewhere. A busy drive stays mounted until normal unmount succeeds. */
static enum usb_status inspect(FILE *file)
{
    enum usb_status found = USB_CLOSED;
    bool root = false;
    char line[4096];
    while (fgets(line, sizeof(line), file)) {
        if (!strchr(line, '\n'))
            return USB_UNAVAILABLE;
        char *save, *fields[6];
        for (int i = 0; i < 6; ++i) {
            fields[i] = strtok_r(i ? NULL : line, " ", &save);
            if (!fields[i])
                return USB_UNAVAILABLE;
        }
        bool disk = !strcmp(fields[2], "8:1");
        bool target = !strcmp(fields[4], TARGET);
        if (!strcmp(fields[4], "/"))
            root = true;
        if (!disk && !target)
            continue;
        if (found != USB_CLOSED || !disk || !target || strcmp(fields[3], "/") ||
            !protected_mount(fields[5]) || !strstr(save, "- vfat " DEVICE " "))
            return USB_UNAVAILABLE;
        found = USB_OPEN;
    }
    return !root || ferror(file) ? USB_UNAVAILABLE : found;
}

enum usb_status usb_media_status(void)
{
    FILE *file = fopen("/proc/self/mountinfo", "re");
    if (!file)
        return USB_UNAVAILABLE;
    enum usb_status found = inspect(file);
    fclose(file);
    return found;
}

static bool empty_target(void)
{
    struct stat st;
    if (lstat("/mnt", &st) || !S_ISDIR(st.st_mode) || st.st_uid || (st.st_mode & 0022))
        return false;
    if (mkdir(TARGET, 0700) && errno != EEXIST)
        return false;
    if (lstat(TARGET, &st) || !S_ISDIR(st.st_mode) || st.st_uid || (st.st_mode & 0022))
        return false;
    DIR *dir = opendir(TARGET);
    if (!dir)
        return false;
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(dir)))
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
            break;
    bool empty = !entry && !errno;
    closedir(dir);
    return empty;
}

bool usb_media_set(bool open_drive)
{
    enum usb_status before = usb_media_status();
    if (!open_drive)
        return before == USB_OPEN && !umount2(TARGET, UMOUNT_NOFOLLOW) &&
               usb_media_status() == USB_CLOSED;
    if (before != USB_CLOSED || !usb_partition() || !empty_target())
        return false;
    return !mount(DEVICE, TARGET, "vfat", FLAGS, "utf8=1,umask=077") &&
           usb_media_status() == USB_OPEN;
}
#endif
