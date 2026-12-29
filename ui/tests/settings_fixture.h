/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_SETTINGS_FIXTURE_H
#define DENEB_TEST_SETTINGS_FIXTURE_H

#include "../../common/tests/fixture_file.h"

FIXTURE_ACTION(inline void create_flag(const char *name), name, put_text(name, "wx", ""))

/* Each settings test supplies its own UCI command and commit policy. */
FIXTURE_ACTION(inline void install_uci(const char *script), script,
    EXPECT_AFTER(put_text("uci", "wx", script), !chmod("uci", 0700)))

/* A catalog entry can have only an identity. The browser rewrites rows,
 * while the preview must never replace an existing profile. */
static inline void write_profile(const char *mode, const char *guid, int version,
                                 const char *brand, const char *type, const char *color)
{
    char *path = fixture_text(100, "profiles/%s.json", guid);
    if (brand)
        put_format(path, mode, "{\"guid\":\"%s\",\"version\":%d,\"brand\":\"%s\","
                   "\"type\":\"%s\",\"color\":\"%s\"}", guid, version, brand, type, color);
    else
        put_format(path, mode, "{\"guid\":\"%s\",\"version\":%d}", guid, version);
}

#endif
