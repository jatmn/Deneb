/* SPDX-License-Identifier: MPL-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "printer_name_watch.h"

#include "printer_identity.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifndef DENEB_PRINTER_NAME_CONFIG
#define DENEB_PRINTER_NAME_CONFIG "/etc/config/ultimaker"
#endif

bool deneb_printer_name_watch(deneb_printer_name_watch_t *watch,
                              char *name, size_t size)
{
    char hostname[sizeof(watch->hostname)];
    struct stat st;

    /* Look at both before reading the name. A rename during the read then
     * shows up on the next call. */
    deneb_printer_identity_hostname(hostname, sizeof(hostname));
    struct timespec saved = stat(DENEB_PRINTER_NAME_CONFIG, &st) ?
                            (struct timespec){0} : st.st_ctim;
    if (strcmp(watch->hostname, hostname) == 0 &&
        watch->saved.tv_sec == saved.tv_sec &&
        watch->saved.tv_nsec == saved.tv_nsec)
        return false;

    deneb_printer_identity_friendly_name(name, size);
    snprintf(watch->hostname, sizeof(watch->hostname), "%s", hostname);
    watch->saved = saved;
    return true;
}
