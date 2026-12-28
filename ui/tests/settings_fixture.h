/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_SETTINGS_FIXTURE_H
#define DENEB_TEST_SETTINGS_FIXTURE_H

#include <assert.h>
#include <stdio.h>
#include <sys/stat.h>

/* Unlike the exclusive flags and UCI executable, settings inputs are
 * replaced between actions in the same temporary directory. */
static inline void write_setting(const char *path, const char *value)
{
    FILE *file = fopen(path, "w");
    assert(file && fputs(value, file) >= 0 && !fclose(file));
}

static inline void create_flag(const char *name)
{
    FILE *flag = fopen(name, "wx");
    assert(flag && !fclose(flag));
}

/* Each settings test supplies its own UCI command and commit policy. */
static inline void install_uci(const char *script)
{
    FILE *f = fopen("uci", "wx");
    assert(f && fputs(script, f) >= 0 && !fclose(f));
    assert(!chmod("uci", 0700));
}

#endif
