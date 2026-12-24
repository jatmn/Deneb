/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_DIAGNOSTICS_LOG_EXTRACT_H
#define DENEB_DIAGNOSTICS_LOG_EXTRACT_H

#include <stdbool.h>
#include <stddef.h>

/* The print service writes these files on the accepted microSD card. */
#define DENEB_SD_LOG_DIR "deneb-logs"
#define DENEB_SD_LOG_NAME "deneb-printsvc.log"
#define DENEB_DIAG_PREVIOUS_SUFFIX ".deneb-previous"
#define DENEB_SD_LOG_HEADER "# Deneb printsvc microSD diagnostics v1\n"

#define DENEB_LOG_EXTRACT_LINES 50
#define DENEB_LOG_EXTRACT_LINE_SIZE 640

typedef struct {
    /* The newest fault and when it began. An empty key means none, an
     * empty time that its beginning is no longer in the log. */
    char fault_time[32];
    char fault_key[32];
    char fault_detail[128]; /* as the service recorded it */
    unsigned next, count;
    char lines[DENEB_LOG_EXTRACT_LINES][DENEB_LOG_EXTRACT_LINE_SIZE];
} deneb_log_extract_t;

/* Copy text up to the first character outside plain words and numbers.
 * The controller quotes a command it did not understand, so nothing that
 * a print file wrote is copied. The result needs no JSON escaping. */
void deneb_log_plain_text(char *out, size_t size, const char *text);

/* Read the log in an open directory. Only listed fields are kept, never a
 * file or macro name. False when there is no readable log. */
bool deneb_log_extract(int dir, deneb_log_extract_t *out);
/* The kept lines in order, 0 being the oldest. */
const char *deneb_log_extract_line(const deneb_log_extract_t *log, unsigned index);

#endif
