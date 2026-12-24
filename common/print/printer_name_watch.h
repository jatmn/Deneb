/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_PRINTER_NAME_WATCH_H
#define DENEB_COMMON_PRINTER_NAME_WATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

/* What the last read of the printer name was based on. Zero it first. */
typedef struct {
    char hostname[128];
    struct timespec saved;
} deneb_printer_name_watch_t;

/* Write the printer name to name and return true, at first and each time
 * it may have changed. Other calls leave name alone. They only read the
 * running hostname and stat one file, so a service can poll this. */
bool deneb_printer_name_watch(deneb_printer_name_watch_t *watch,
                              char *name, size_t size);

#endif
