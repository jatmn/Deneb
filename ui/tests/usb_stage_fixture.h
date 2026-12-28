/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_USB_STAGE_FIXTURE_H
#define DENEB_TEST_USB_STAGE_FIXTURE_H

#include "print_usb_stage.h"
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/* One failed lookup of the USB staging file, as a card read error. */
static bool stage_lookup_fails;
int __real_fstatat(int fd, const char *name, struct stat *st, int flags);
int __wrap_fstatat(int fd, const char *name, struct stat *st, int flags)
{
    if (stage_lookup_fails && !strcmp(name, DENEB_PRINT_JOB_USB_STAGE_FILE)) {
        stage_lookup_fails = false;
        errno = EIO;
        return -1;
    }
    return __real_fstatat(fd, name, st, flags);
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}

#endif
