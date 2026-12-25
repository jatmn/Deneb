/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_PRINT_PROFILE_H
#define DENEB_COMMON_PRINT_PROFILE_H

#include "material_catalog.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <strings.h>

#define DENEB_PRINT_PROFILE_MACHINE_FAMILY "ultimaker2_plus_connect"
#define DENEB_PRINT_PROFILE_MACHINE_VARIANT "Ultimaker 2+ Connect"
#define DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID "506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9"
#define DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_BRAND "Generic"
#define DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_TYPE "PLA"
#define DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_COLOR "Generic"
#define DENEB_PRINT_PROFILE_BUILTIN_COUNT 83
#define DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_SIZE "0.4"
#define DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_ID "0.4 mm"

#ifdef DENEB_IMAGE_STORAGE
#define DENEB_PROFILE_CONFIG "deneb"
#define DENEB_PROFILE_SHOW "deneb.system"
#else
#define DENEB_PROFILE_CONFIG "ultimaker"
#define DENEB_PROFILE_SHOW "ultimaker.option"
#endif
#define DENEB_PROFILE_SECTION DENEB_PROFILE_SHOW "."
#define DENEB_PROFILE_MATERIAL_KEY DENEB_PROFILE_SECTION "material_guid"
/* What can still be in the nozzle. Set from the time that another material is
 * selected, or that the selected one is unloaded, until a person confirms that
 * the selected one is loaded */
#define DENEB_PROFILE_NOZZLE_MATERIAL_KEY DENEB_PROFILE_SECTION "nozzle_material_guid"

typedef struct {
    const char *label;
    const char *guid;
    const char *brand;
    const char *type;
    const char *color;
    int version;
    int print_temp_c;
} deneb_print_profile_material_choice_t;

typedef struct {
    const char *size;
    const char *label;
} deneb_print_profile_nozzle_choice_t;

size_t deneb_print_profile_material_choice_count(void);
const deneb_print_profile_material_choice_t *
deneb_print_profile_material_choice(size_t index);
const deneb_print_profile_material_choice_t *
deneb_print_profile_builtin_from_guid(const char *guid);
const char *deneb_print_profile_material_label_from_guid(const char *guid);
int deneb_print_profile_material_assignment(const char *guid, char *out, size_t out_sz);
size_t deneb_print_profile_nozzle_choice_count(void);
const deneb_print_profile_nozzle_choice_t *
deneb_print_profile_nozzle_choice(size_t index);
const char *deneb_print_profile_nozzle_label_from_size(const char *size);
int deneb_print_profile_format_set_nozzle_command(const char *size,
                                                  char *out,
                                                  size_t out_sz);
/* Files, profiles and settings can write one GUID in different cases. */
static inline bool deneb_print_profile_same_material(const char *a, const char *b)
{
    return !strcasecmp(a, b);
}

void deneb_print_profile_read_loaded_material_guid(char *out, size_t out_sz);
/* All from one read, so a selection that is saved meanwhile cannot mix */
typedef struct {
    char selected[64];  /* the default one before the first selection */
    char older[64];     /* can still be in the nozzle, empty if there is none.
                         * The selected one after it was unloaded */
    /* What a print may count on: the selected material once it is confirmed as
     * loaded. Empty until then, so that it matches no job. */
    char confirmed[64];
    char nozzle[64];    /* its size, empty if none is set */
} deneb_print_profile_materials_t;
/* -1 if the settings cannot be read. Then nothing is confirmed. */
int deneb_print_profile_read_materials(deneb_print_profile_materials_t *out);
/* The same from an answer of "uci show DENEB_PROFILE_SHOW", or NULL if there
 * is none. */
int deneb_print_profile_parse_materials(FILE *shown, deneb_print_profile_materials_t *out);
void deneb_print_profile_read_loaded_cluster_material_guid(char *out,
                                                           size_t out_sz);
void deneb_print_profile_read_loaded_nozzle_size(char *out, size_t out_sz);
/* Width of the set nozzle relative to 0.4 mm. UltiMaker scales the speed of
 * loading and priming with it, not with the area of the opening. */
float deneb_print_profile_nozzle_ratio(void);
/* The same for a size that was read before. The default if it is not valid. */
float deneb_print_profile_nozzle_size_ratio(const char *size);
int deneb_print_profile_normalize_nozzle_size(const char *value,
                                              char *out,
                                              size_t out_sz);
void deneb_print_profile_read_loaded_nozzle_id(char *out, size_t out_sz);
void deneb_print_profile_normalize_nozzle_id(const char *value,
                                             char *out,
                                             size_t out_sz);
void deneb_print_profile_material_details(const char *guid, deneb_material_record_t *out);
/* Brand, type and color, for a person who has to tell two profiles apart. -1 and
 * an empty text without a profile. DENEB_PRINT_PROFILE_FULL_NAME holds them all. */
#define DENEB_PRINT_PROFILE_FULL_NAME 128
int deneb_print_profile_material_full_name(const char *guid, char *out, size_t out_sz);
/* Print temperature of a built-in material. A newer version of it on the card,
 * from Cura or USB, brings its own. One known by its GUID only has none. */
int deneb_print_profile_builtin_print_temp(const deneb_print_profile_material_choice_t *choice,
                                           const deneb_material_record_t *saved);
/* The same for a built-in or imported material, or 0 when the printer does not
 * know it. An imported one is read from the card, and -1 means that the card
 * cannot be read now, for example while Cura saves a profile. */
int deneb_print_profile_material_print_temp(const char *guid);
void deneb_print_profile_material_name_from_guid(const char *guid,
                                                 char *out,
                                                 size_t out_sz);
void deneb_print_profile_material_type_from_guid(const char *guid,
                                                 char *out,
                                                 size_t out_sz);
void deneb_print_profile_material_color_from_guid(const char *guid,
                                                  char *out,
                                                  size_t out_sz);

#endif
