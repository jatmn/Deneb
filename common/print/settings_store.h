/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_SETTINGS_STORE_H
#define DENEB_SETTINGS_STORE_H

#include "print_profile.h"

#define DENEB_SAVE_UNCONFIRMED (-2)
static inline const char *deneb_save_error_key(int result)
{
    return result == DENEB_SAVE_UNCONFIRMED ? "settings.save_unconfirmed" : "settings.save_failed";
}

/* deneb_print_profile_read_materials with the time limit of a save, for a
 * caller that has other work to do. */
int deneb_settings_read_materials(deneb_print_profile_materials_t *out);

/* Supply the expected key and a validated assignment. Every save uses
 * its own delta directory, including on the legacy overlay. */
int deneb_settings_save(char *option, char *assignment);

/* Null-terminated list of validated assignments for one commit. */
int deneb_settings_save_group(char *const assignments[]);

/* For a save that depends on the stored materials. `plan` gets them and
 * completes the assignments while no other client can save. It returns 1 to
 * save them, 0 if nothing has to change, or a negative result to refuse. The
 * read shares the time limit of the save, and a failed one refuses. */
typedef int (*deneb_settings_plan_t)(const deneb_print_profile_materials_t *now, void *context);
int deneb_settings_save_planned(deneb_settings_plan_t plan, void *context,
                                char *const assignments[]);

/* A person answered the question about the material of a print: this one is
 * loaded. If it is the selected one, nothing older is left in the nozzle. */
void deneb_settings_confirm_material(const char *guid);

/* A person has seen the new material come out, so nothing older is left in
 * the nozzle. Returns zero if that is saved, or was already. */
int deneb_settings_confirm_load(void);

/* The filament is about to leave the nozzle, or another one to go in. No print
 * may count on the selected material until a person confirms that it is
 * loaded. The print service refuses a load or an unload without this record. */
int deneb_settings_unconfirm_material(void);

#endif
