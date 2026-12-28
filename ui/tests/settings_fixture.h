/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_SETTINGS_FIXTURE_H
#define DENEB_TEST_SETTINGS_FIXTURE_H

#include "../../common/tests/fixture_file.h"
#include <sys/stat.h>

/* Unlike the exclusive flags and UCI executable, settings inputs are
 * replaced between actions in the same temporary directory. */
static inline void write_setting(const char *path, const char *value)
{
    put(path, value);
}

static inline void create_flag(const char *name)
{
    put_text(name, "wx", "");
}

/* Each settings test supplies its own UCI command and commit policy. */
static inline void install_uci(const char *script)
{
    put_text("uci", "wx", script);
    assert(!chmod("uci", 0700));
}

#endif
