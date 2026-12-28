/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FIXTURE_FILE_H
#define DENEB_TEST_FIXTURE_FILE_H

#include "fixture_host.h"
#include <stdarg.h>

static inline void put_text(const char *path, const char *mode, const char *text)
{
    FIXTURE_RESULT(FILE *file, fixture_stream(path, mode), fputs(text, file) >= 0 && !fclose(file));
}

static inline void put(const char *path, const char *text)
{
    put_text(path, "w", text);
}

static inline void __attribute__((format(printf, 3, 4)))
put_format(const char *path, const char *mode, const char *format, ...)
{
    FILE *f = fixture_stream(path, mode);
    va_list args;
    va_start(args, format);
    int written = vfprintf(f, format, args);
    va_end(args);
    assert(written > 0);
    assert(fclose(f) == 0);
}

/* Scan to EOF even on a match so a torn later line cannot escape detection. */
static inline bool fixture_contains(const char *path, const char *marker, bool require_newline)
{
    FILE *file = fixture_stream(path, "r");
    char line[2048];
    bool found = false;
    while (fgets(line, sizeof(line), file)) {
        EXPECT_WHEN(require_newline, line[0] && line[strlen(line) - 1] == '\n');
        found |= strstr(line, marker) != NULL;
    }
    return CHECKED_VALUE(!ferror(file) && !fclose(file), found);
}

#endif
