/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_SETTINGS_FIXTURE_H
#define DENEB_TEST_SETTINGS_FIXTURE_H

#include "../../common/tests/fixture_file.h"

FIXTURE_ACTION(inline void create_flag(const char *name), name, put_text(name, "wx", ""))

/* Each settings test supplies its own UCI command and commit policy. */
FIXTURE_ACTION(inline void install_uci(const char *script), script,
    EXPECT_AFTER(put_text("uci", "wx", script), !chmod("uci", 0700)))

/* Track each acceptance attempt against the token visible when tapped.
 * Setup rejects a missing token even when there is no inserted card. */
#define REPLACEMENT_CARD(state, offered, attempts, require_token) \
    STUB_RESPONSE(deneb_sd_state_t, deneb_sd_prepare, (void), state) \
    STUB_RESPONSE(uint64_t, deneb_sd_offer_replacement, (void), offered) \
    GUARDED_STUB(deneb_sd_state_t, deneb_sd_accept_replacement, (uint64_t token), \
        COUNT_EVENT(attempts, STEP_WHEN(((require_token) && !token) || token != (offered), return DENEB_SD_UNKNOWN)), \
        CHECK_SAMPLE(state, DENEB_SD_READY, "accept card"), return (state))

/* The browser rewrites rows. The preview must never replace an existing profile. */
FIXTURE_SEQUENCE(inline void write_profile(const char *mode, const char *guid, int version,
                                 const char *brand, const char *type, const char *color),
    mode && guid && brand && type && color,
    char *path = fixture_text(100, "profiles/%s.json", guid),
    put_format(path, mode, "{\"guid\":\"%s\",\"version\":%d,\"brand\":\"%s\","
               "\"type\":\"%s\",\"color\":\"%s\"}", guid, version, brand, type, color))

#endif
