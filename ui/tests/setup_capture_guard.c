/* SPDX-License-Identifier: MPL-2.0 */
/* Linked into a copy of the installed catalog renderer. Capturing a setup
 * example, startup included, must not inspect or prepare real media, start
 * the wizard or save its completion marker: each such call aborts. */
#include "sd_card_prompt.h"

#include <stdio.h>
#include <stdlib.h>

static _Noreturn void forbidden(const char *call)
{
    fprintf(stderr, "setup capture called %s\n", call);
    abort();
}

deneb_sd_state_t __wrap_deneb_sd_prepare(void) { forbidden("deneb_sd_prepare"); }
deneb_sd_state_t __wrap_deneb_sd_inspect(deneb_sd_info_t *out, bool check_empty)
{
    (void)out;
    (void)check_empty;
    forbidden("deneb_sd_inspect");
}
uint64_t __wrap_deneb_sd_replacement_choices(uint64_t *reformat)
{
    (void)reformat;
    forbidden("deneb_sd_replacement_choices");
}
uint64_t __wrap_deneb_sd_offer_replacement(void) { forbidden("deneb_sd_offer_replacement"); }
deneb_sd_state_t __wrap_deneb_sd_accept_replacement(uint64_t token)
{
    (void)token;
    forbidden("deneb_sd_accept_replacement");
}
bool __wrap_deneb_setup_begin(void) { forbidden("deneb_setup_begin"); }
void __wrap_deneb_reset_button_init(void) { forbidden("deneb_reset_button_init"); }
int __wrap_deneb_background_action_share(const char *lock_path)
{
    (void)lock_path;
    forbidden("deneb_background_action_share");
}
