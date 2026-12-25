/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_SETTINGS_STORE_H
#define DENEB_SETTINGS_STORE_H

#define DENEB_SAVE_UNCONFIRMED (-2)
static inline const char *deneb_save_error_key(int result)
{
    return result == DENEB_SAVE_UNCONFIRMED ? "settings.save_unconfirmed" : "settings.save_failed";
}

/* Supply the expected key and a validated assignment. Every save uses
 * its own delta directory, including on the legacy overlay. */
int deneb_settings_save(char *option, char *assignment);

/* Null-terminated list of validated assignments for one commit. */
int deneb_settings_save_group(char *const assignments[]);

/* For a save that depends on what is stored. `plan` reads that and completes
 * the assignments while no other client can save. It returns 1 to save them,
 * 0 if nothing has to change, or a negative result to refuse. */
typedef int (*deneb_settings_plan_t)(void *context);
int deneb_settings_save_planned(deneb_settings_plan_t plan, void *context,
                                char *const assignments[]);

/* A person answered the question about the material of a print: this one is
 * loaded. If it is the selected one, nothing older is left in the nozzle. */
void deneb_settings_confirm_material(const char *guid);

#endif
