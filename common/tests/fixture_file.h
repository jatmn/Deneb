/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FIXTURE_FILE_H
#define DENEB_TEST_FIXTURE_FILE_H

#include "fixture_host.h"

/* Read one complete text fixture. A NUL or a truncated read could
 * otherwise hide extra bytes after the expected text. */
static inline char *read_fixture_text(const char *path, char *text, size_t limit)
{
    FILE *file = fixture_stream(path, "r");
    size_t n = fread(text, 1, limit, file);
    FINISH_HANDLE(file, n < limit && feof(file) && !ferror(file));
    FAIL_FIXTURE_IF(memchr(text, '\0', n), "embedded NUL in %s\n", path);
    text[n] = '\0';
    return text;
}

#define EXPECT_FILE_TEXT(path, capacity, expected) \
    EXPECT_TEXT_EQ(read_fixture_text(path, (char[capacity]){0}, capacity), expected)

FIXTURE_ACTION(inline void put_text(const char *path, const char *mode, const char *text), path && mode && text,
    FIXTURE_RESULT(FILE *file, fixture_stream(path, mode), fputs(text, file) >= 0 && !fclose(file)))

FIXTURE_ACTION(inline void put(const char *path, const char *text), path && text, put_text(path, "w", text))

static inline void __attribute__((format(printf, 3, 4)))
put_format(const char *path, const char *mode, const char *format, ...)
{
    FILE *f = fixture_stream(path, mode);
    va_list args;
    va_start(args, format);
    int written = vfprintf(f, format, args);
    va_end(args);
    FINISH_HANDLE(f, written > 0);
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
    return FIXTURE_REPLY(!ferror(file) && !fclose(file), found);
}

#endif
