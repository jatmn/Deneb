/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_RECORD_FILE_H
#define DENEB_COMMON_RECORD_FILE_H

#include <stddef.h>

/* Small line records: "key=value" lines after a fixed first line. Values
 * hold no control characters, so a key can never appear inside a value. */
#define DENEB_RECORD_FILE_MAX 1024

/* Results of deneb_record_file_read. */
#define DENEB_RECORD_FILE_ABSENT 0
#define DENEB_RECORD_FILE_IO (-1)
#define DENEB_RECORD_FILE_INVALID (-2)

/* Write through ".<name>.tmp": create, write, fsync, rename over the name,
 * then fsync the directory. A crash leaves the old record or the new one,
 * never a mix. 0 on success, IO before replacement, UNCONFIRMED if
 * the replacement is visible but syncing the directory failed. */
#define DENEB_RECORD_FILE_UNCONFIRMED (-3)
int deneb_record_file_write(int dir, const char *name, const char *text, size_t len);
/* Positive length of a NUL-terminated regular file, ABSENT, IO or INVALID. */
int deneb_record_file_read(int dir, const char *name, char *out, size_t out_sz);
/* Remove the record if present, then fsync the directory. 0 when gone. */
int deneb_record_file_remove(int dir, const char *name);
/* Remove an abandoned staging file. Its content is never read. */
void deneb_record_file_discard_staging(int dir, const char *name);

/* Find "key=" at the start of a line after the header. */
int deneb_record_file_field(const char *text, const char *key, char *out, size_t out_sz);
int deneb_record_file_ll(const char *text, const char *key, long long *out);
/* Append "key=value\n", replacing control characters in value with '?'. */
int deneb_record_file_put(char *out, size_t out_sz, size_t *used,
                          const char *key, const char *value);

#endif
