/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_SETTINGS_FIXTURE_H
#define DENEB_TEST_SETTINGS_FIXTURE_H

#include "../../common/tests/fixture_file.h"
#include <sys/stat.h>

static inline void create_flag(const char *name)
{
    put_text(name, "wx", "");
}

/* Each settings test supplies its own UCI command and commit policy. */
static inline void install_uci(const char *script)
{
    EXPECT_AFTER(put_text("uci", "wx", script), !chmod("uci", 0700));
}

#endif
