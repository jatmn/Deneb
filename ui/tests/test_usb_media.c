/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <sys/sysmacros.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

#define ROOT "1 0 0:1 / / rw - rootfs rootfs rw\n"
#define MOUNTED ROOT "2 1 8:1 / /mnt/sda1 ro,nodev,noexec,nosuid - vfat /dev/sda1 ro\n"
static const char *mounts = ROOT;
static const char *sys_path = "/sys/devices/platform/usb1/1-1/host0/target0/block/sda/sda1";
static unsigned opened, closed;
static int busy;
static FILE *mock_info(const char *path, const char *mode)
{
    assert(!strcmp(path, "/proc/self/mountinfo") && !strcmp(mode, "re"));
    return fmemopen((void *)mounts, strlen(mounts), "r");
}
static char *mock_path(const char *path, char *out)
{
    assert(!strcmp(path, "/sys/dev/block/8:1"));
    assert(snprintf(out, PATH_MAX, "%s", sys_path) < PATH_MAX);
    return out;
}
static int mock_stat(const char *path, struct stat *st)
{
    if (!strcmp(path, "/dev/sda1"))
        *st = (struct stat){.st_mode=S_IFBLK, .st_rdev=makedev(8, 1)};
    else {
        assert(!strcmp(path, "/mnt") || !strcmp(path, "/mnt/sda1"));
        *st = (struct stat){.st_mode=S_IFDIR | 0755};
    }
    return 0;
}
static int mock_mkdir(const char *path, mode_t mode)
{
    assert(!strcmp(path, "/mnt/sda1") && mode == 0700);
    errno = EEXIST;
    return -1;
}
static DIR *mock_dir(const char *path)
{
    assert(!strcmp(path, "/mnt/sda1"));
    return opendir(".");
}
static int mock_mount(const char *src, const char *dst, const char *fs, unsigned long flags, const void *opts)
{
    assert(!strcmp(src, "/dev/sda1") && !strcmp(dst, "/mnt/sda1") && !strcmp(fs, "vfat"));
    assert(flags == (MS_RDONLY | MS_NODEV | MS_NOSUID | MS_NOEXEC));
    assert(!strcmp(opts, "utf8=1,umask=077"));
    ++opened;
    mounts = MOUNTED;
    return 0;
}
static int mock_unmount(const char *dst, int flags)
{
    assert(!strcmp(dst, "/mnt/sda1") && flags == UMOUNT_NOFOLLOW);
    ++closed;
    if (busy)
        return -1;
    mounts = ROOT;
    return 0;
}
#define DENEB_USB_FIXTURE
#define fopen mock_info
#define realpath mock_path
#define lstat mock_stat
#define mkdir mock_mkdir
#define opendir mock_dir
#define mount mock_mount
#define umount2 mock_unmount
#include "../src/usb_media.c"

int main(void)
{
    char tmp[] = "media-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    assert(!usb_media_set(false));
    const char *valid = sys_path;
    sys_path = "/sys/devices/platform/mmc/block/sda/sda1";
    assert(!usb_media_set(true));
    sys_path = valid;
    assert(!mkdirat(AT_FDCWD, "occupied", 0700));
    assert(!usb_media_set(true) && !rmdir("occupied"));
    const char *conflicts[] = {
        ROOT "2 1 8:1 / /mnt/sda1 rw,nodev,noexec,nosuid - vfat /dev/sda1 rw\n",
        ROOT "2 1 8:1 / /mnt/sda1 ro,nodev,nosuid - vfat /dev/sda1 ro\n",
        ROOT "2 1 8:1 / /other ro,nodev,noexec,nosuid - vfat /dev/sda1 ro\n",
        ROOT "2 1 8:2 / /mnt/sda1 ro,nodev,noexec,nosuid - vfat /dev/sda2 ro\n",
        MOUNTED MOUNTED, "incomplete"
    };
    for (size_t i = 0; i < sizeof(conflicts)/sizeof(*conflicts); ++i) {
        mounts = conflicts[i];
        assert(usb_media_status() == USB_UNAVAILABLE);
        assert(!usb_media_set(false) && !usb_media_set(true));
    }
    assert(!opened && !closed);
    mounts = ROOT;
    assert(usb_media_set(true) && usb_media_status() == USB_OPEN);
    assert(!usb_media_set(true));
    busy = 1;
    assert(!usb_media_set(false) && usb_media_status() == USB_OPEN);
    busy = 0;
    assert(usb_media_set(false) && usb_media_status() == USB_CLOSED);
    assert(opened == 1 && closed == 2);
    assert(!chdir("..") && !rmdir(tmp));
}
