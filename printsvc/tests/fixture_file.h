/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FIXTURE_FILE_H
#define DENEB_TEST_FIXTURE_FILE_H

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static inline void put_text(const char *path, const char *mode, const char *text)
{
    FILE *file = fopen(path, mode);
    assert(file && fputs(text, file) >= 0 && !fclose(file));
}

static inline void put(const char *path, const char *text)
{
    put_text(path, "w", text);
}

/* Scan to EOF even on a match so a torn later line cannot escape detection. */
static inline bool fixture_contains(const char *path, const char *marker, bool require_newline)
{
    FILE *file = fopen(path, "r");
    assert(file);
    char line[2048];
    bool found = false;
    while (fgets(line, sizeof(line), file)) {
        if (require_newline)
            assert(line[0] && line[strlen(line) - 1] == '\n');
        found |= strstr(line, marker) != NULL;
    }
    assert(!ferror(file) && !fclose(file));
    return found;
}

#endif
