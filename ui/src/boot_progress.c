/* SPDX-License-Identifier: MPL-2.0 */
/* One synchronous update per OpenWrt boot hook. No LVGL, IPC or timers. */
#include "boot_frame.h"

#include <fcntl.h>
#include <linux/fb.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static int advance(int fd, deneb_boot_stage_t stage)
{
    struct fb_fix_screeninfo fix;
    struct fb_var_screeninfo var;
    const size_t bytes = DENEB_FB_WIDTH * DENEB_FB_HEIGHT * 2;
    if (ioctl(fd, FBIOGET_FSCREENINFO, &fix) < 0 ||
        ioctl(fd, FBIOGET_VSCREENINFO, &var) < 0 ||
        strncmp(fix.id, "fb_ili9341", sizeof(fix.id)) ||
        fix.smem_len != bytes || fix.line_length != DENEB_FB_WIDTH * 2 ||
        var.xres != DENEB_FB_WIDTH || var.yres != DENEB_FB_HEIGHT ||
        var.xoffset || var.yoffset || var.bits_per_pixel != 16 ||
        var.red.offset != 11 || var.red.length != 5 ||
        var.green.offset != 5 || var.green.length != 6 ||
        var.blue.offset != 0 || var.blue.length != 5)
        return 1;

    unsigned short *fb = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fb == MAP_FAILED)
        return 1;

    deneb_boot_advance(fb, stage);
    return munmap(fb, bytes) != 0;
}

int main(int argc, char **argv)
{
    deneb_boot_stage_t stage;
    if (argc == 2 && !strcmp(argv[1], "preinit"))
        stage = DENEB_BOOT_PREINIT;
    else if (argc == 2 && !strcmp(argv[1], "services"))
        stage = DENEB_BOOT_SERVICES;
    else
        return 2;

    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return 1;
    int rc = advance(fd, stage);
    close(fd);
    return rc;
}
