/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_SETUP_GUARD_H
#define DENEB_TEST_SETUP_GUARD_H

#include "../../common/tests/fixture_host.h"
#include "sd_card_prompt.h"

/* The home test supplies doubles directly. The catalog links the same
 * guards as --wrap overrides alongside the real UI startup code. */
#ifdef SETUP_CAPTURE_WRAPPERS
#define SETUP_SYMBOL(name) __wrap_##name
#define SETUP_CONTEXT "setup capture"
#else
#define SETUP_SYMBOL(name) name
#define SETUP_CONTEXT "setup example"
#endif

#define FORBID_SETUP(result, name, ...) \
    result SETUP_SYMBOL(name)(__VA_ARGS__) \
    { \
        fprintf(stderr, SETUP_CONTEXT " called %s\n", #name); \
        abort(); \
    }

FORBID_SETUP(deneb_sd_state_t, deneb_sd_prepare, void)
FORBID_SETUP(deneb_sd_state_t, deneb_sd_inspect, deneb_sd_info_t *out STUB_UNUSED, bool check_empty STUB_UNUSED)
FORBID_SETUP(uint64_t, deneb_sd_replacement_choices, uint64_t *reformat STUB_UNUSED)
FORBID_SETUP(uint64_t, deneb_sd_offer_replacement, void)
FORBID_SETUP(deneb_sd_state_t, deneb_sd_accept_replacement, uint64_t token STUB_UNUSED)
FORBID_SETUP(void, deneb_reset_button_init, void)
FORBID_SETUP(int, deneb_background_action_share, const char *lock_path STUB_UNUSED)

#endif
