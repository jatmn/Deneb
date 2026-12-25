/* SPDX-License-Identifier: MPL-2.0 */
#include "print_profile.h"

#include "print_state_rules.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Imported profiles with similar names need their own temperature data. */
#define COLOR(brand, type, color, guid, version, temp) \
    {brand " " type " " color, guid, brand, type, color, version, temp},
#define ANY_COLOR(brand, type, guid, version, temp) \
    {brand " " type, guid, brand, type, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_COLOR, version, temp},
static const deneb_print_profile_material_choice_t material_choices[] = {
#include "builtin_materials.h"
};
#undef COLOR
#undef ANY_COLOR

_Static_assert(sizeof(material_choices) / sizeof(material_choices[0]) ==
               DENEB_PRINT_PROFILE_BUILTIN_COUNT, "Update the built-in material count");

static const deneb_print_profile_nozzle_choice_t nozzle_choices[] = {
    {"0.25", "0.25 mm"},
    {"0.4", "0.4 mm"},
    {"0.6", "0.6 mm"},
    {"0.8", "0.8 mm"},
};

static void read_line_command(const char *cmd,
                              char *out,
                              size_t out_sz,
                              const char *fallback)
{
    FILE *f;

    if (!out || out_sz == 0)
        return;
    out[0] = '\0';

    f = popen(cmd, "r");
    if (f) {
        if (fgets(out, out_sz, f) && out[0]) {
            char *nl = strchr(out, '\n');
            if (nl)
                *nl = '\0';
            if (out[0]) {
                pclose(f);
                return;
            }
        }
        pclose(f);
    }

    snprintf(out, out_sz, "%s", fallback ? fallback : "");
}

size_t deneb_print_profile_material_choice_count(void)
{
    return sizeof(material_choices) / sizeof(material_choices[0]);
}

const deneb_print_profile_material_choice_t *
deneb_print_profile_material_choice(size_t index)
{
    if (index >= deneb_print_profile_material_choice_count())
        return NULL;
    return &material_choices[index];
}

const deneb_print_profile_material_choice_t *
deneb_print_profile_builtin_from_guid(const char *guid)
{
    size_t i;

    if (!guid || !*guid)
        return NULL;

    for (i = 0; i < deneb_print_profile_material_choice_count(); i++) {
        if (strcasecmp(material_choices[i].guid, guid) == 0)
            return &material_choices[i];
    }

    return NULL;
}

const char *deneb_print_profile_material_label_from_guid(const char *guid)
{
    const deneb_print_profile_material_choice_t *choice = deneb_print_profile_builtin_from_guid(guid);
    return choice ? choice->label : NULL;
}

int deneb_print_profile_material_assignment(const char *guid, char *out, size_t out_sz)
{
    int n;

    if (!deneb_print_is_cluster_guid(guid) || !out || out_sz == 0)
        return -1;

    n = snprintf(out, out_sz, DENEB_PROFILE_MATERIAL_KEY "=%s", guid);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;

    return 0;
}

size_t deneb_print_profile_nozzle_choice_count(void)
{
    return sizeof(nozzle_choices) / sizeof(nozzle_choices[0]);
}

const deneb_print_profile_nozzle_choice_t *
deneb_print_profile_nozzle_choice(size_t index)
{
    if (index >= deneb_print_profile_nozzle_choice_count())
        return NULL;
    return &nozzle_choices[index];
}

const char *deneb_print_profile_nozzle_label_from_size(const char *size)
{
    size_t i;

    for (i = 0; i < deneb_print_profile_nozzle_choice_count(); i++) {
        if (size && strcmp(nozzle_choices[i].size, size) == 0)
            return nozzle_choices[i].label;
    }

    return DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_ID;
}

int deneb_print_profile_format_set_nozzle_command(const char *size,
                                                  char *out,
                                                  size_t out_sz)
{
    char normalized[16];
    int n;

    if (!out || out_sz == 0)
        return -1;
    if (deneb_print_profile_normalize_nozzle_size(size, normalized,
                                                  sizeof(normalized)) < 0)
        return -1;

    n = snprintf(out, out_sz,
                 "uci set " DENEB_PROFILE_SECTION "nozzle_size=%s && "
                 "uci commit " DENEB_PROFILE_CONFIG,
                 normalized);
    if (n < 0 || n >= (int)out_sz)
        return -1;

    return 0;
}

void deneb_print_profile_read_loaded_material_guid(char *out, size_t out_sz)
{
    read_line_command("uci -q get " DENEB_PROFILE_MATERIAL_KEY " 2>/dev/null",
                      out, out_sz,
                      DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
}

/* One line of "uci show": KEY='VALUE' */
static void copy_shown_value(const char *line, const char *key, char out[64])
{
    size_t length = strlen(key);

    if (!strncmp(line, key, length))
        sscanf(line + length, "='%63[^'\n]", out);
}

int deneb_print_profile_parse_materials(FILE *shown, deneb_print_profile_materials_t *out)
{
    char line[256];
    bool whole_line = true, any = false;

    memset(out, 0, sizeof(*out));
    while (shown && fgets(line, sizeof(line), shown)) {
        if (whole_line) {
            copy_shown_value(line, DENEB_PROFILE_MATERIAL_KEY, out->selected);
            copy_shown_value(line, DENEB_PROFILE_NOZZLE_MATERIAL_KEY, out->older);
            copy_shown_value(line, DENEB_PROFILE_SECTION "nozzle_size", out->nozzle);
        }
        whole_line = strchr(line, '\n');
        any = true;
    }
    /* The section is always there. The options only follow a selection. */
    bool read = shown && !ferror(shown) && any;
    if (!read || !out->selected[0])
        snprintf(out->selected, sizeof(out->selected), "%s", DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    if (!read)
        out->older[0] = '\0';
    else if (!out->older[0])
        snprintf(out->confirmed, sizeof(out->confirmed), "%s", out->selected);
    return read ? 0 : -1;
}

int deneb_print_profile_read_materials(deneb_print_profile_materials_t *out)
{
    FILE *f = popen("uci -q show " DENEB_PROFILE_SHOW " 2>/dev/null", "r");
    int rc = deneb_print_profile_parse_materials(f, out);
    if (f && pclose(f))
        rc = deneb_print_profile_parse_materials(NULL, out);
    return rc;
}

void deneb_print_profile_read_loaded_cluster_material_guid(char *out,
                                                           size_t out_sz)
{
    deneb_print_profile_read_loaded_material_guid(out, out_sz);
    if (out && out_sz > 0 && !deneb_print_is_cluster_guid(out))
        out[0] = '\0';
}

void deneb_print_profile_read_loaded_nozzle_size(char *out, size_t out_sz)
{
    read_line_command("uci -q get " DENEB_PROFILE_SECTION "nozzle_size 2>/dev/null",
                      out, out_sz,
                      DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_SIZE);
}

int deneb_print_profile_normalize_nozzle_size(const char *value,
                                              char *out,
                                              size_t out_sz)
{
    char tmp[24];
    size_t len;

    if (!out || out_sz == 0)
        return -1;

    snprintf(tmp, sizeof(tmp), "%s",
             value && *value ? value : DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_SIZE);
    len = strlen(tmp);
    while (len > 0 && isspace((unsigned char)tmp[len - 1]))
        tmp[--len] = '\0';
    while (tmp[0] && isspace((unsigned char)tmp[0]))
        memmove(tmp, tmp + 1, strlen(tmp));

    if (strcmp(tmp, "0.40") == 0)
        snprintf(tmp, sizeof(tmp), "0.4");
    else if (strcmp(tmp, "0.60") == 0)
        snprintf(tmp, sizeof(tmp), "0.6");
    else if (strcmp(tmp, "0.80") == 0)
        snprintf(tmp, sizeof(tmp), "0.8");

    if (strcmp(tmp, "0.25") != 0 &&
        strcmp(tmp, "0.4") != 0 &&
        strcmp(tmp, "0.6") != 0 &&
        strcmp(tmp, "0.8") != 0) {
        snprintf(out, out_sz, "%s", DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_SIZE);
        return -1;
    }

    snprintf(out, out_sz, "%s", tmp);
    return 0;
}

float deneb_print_profile_nozzle_size_ratio(const char *size)
{
    char normalized[24];
    (void)deneb_print_profile_normalize_nozzle_size(size, normalized, sizeof(normalized));
    return strtof(normalized, NULL) / 0.4f;
}

float deneb_print_profile_nozzle_ratio(void)
{
    char size[24];
    deneb_print_profile_read_loaded_nozzle_size(size, sizeof(size));
    return deneb_print_profile_nozzle_size_ratio(size);
}

void deneb_print_profile_normalize_nozzle_id(const char *value,
                                             char *out,
                                             size_t out_sz)
{
    char tmp[24];
    size_t len;

    if (!out || out_sz == 0)
        return;

    /* Pending-job registration normalizes the installed size in place. */
    snprintf(tmp, sizeof(tmp), "%s",
             value && *value ? value : DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_SIZE);
    len = strlen(tmp);
    while (len > 0 && isspace((unsigned char)tmp[len - 1]))
        tmp[--len] = '\0';

    if (strstr(tmp, "mm"))
        snprintf(out, out_sz, "%s", tmp);
    else
        snprintf(out, out_sz, "%s mm", tmp);
}

void deneb_print_profile_read_loaded_nozzle_id(char *out, size_t out_sz)
{
    char nozzle[16];

    deneb_print_profile_read_loaded_nozzle_size(nozzle, sizeof(nozzle));
    deneb_print_profile_normalize_nozzle_id(nozzle, out, out_sz);
}

static bool imported_material(const char *guid, deneb_material_record_t *out)
{
    return deneb_print_is_cluster_guid(guid) &&
           !deneb_material_catalog_lookup(guid, out) && out->brand[0];
}

/* The same identity and labels are used for printer status, active jobs
 * and the Digital Factory fallback when the local status API is down. */
void deneb_print_profile_material_details(const char *guid, deneb_material_record_t *out)
{
    if (!out)
        return;
    const deneb_print_profile_material_choice_t *choice = deneb_print_profile_builtin_from_guid(guid);
    if (!choice && imported_material(guid, out))
        return;
    memset(out, 0, sizeof(*out));
    snprintf(out->guid, sizeof(out->guid), "%s", guid ? guid : "");
    snprintf(out->brand, sizeof(out->brand), "%s",
             choice ? choice->brand : DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_BRAND);
    deneb_print_profile_material_type_from_guid(guid, out->type, sizeof(out->type));
    deneb_print_profile_material_color_from_guid(guid, out->color, sizeof(out->color));
}

int deneb_print_profile_material_full_name(const char *guid, char *out, size_t out_sz)
{
    if (!out || out_sz == 0)
        return -1;
    const char *label = deneb_print_profile_material_label_from_guid(guid);
    deneb_material_record_t record;
    if (label)
        snprintf(out, out_sz, "%s", label);
    else if (imported_material(guid, &record))
        snprintf(out, out_sz, "%s %s %s", record.brand, record.type, record.color);
    else
        out[0] = '\0';
    return out[0] ? 0 : -1;
}

int deneb_print_profile_builtin_print_temp(const deneb_print_profile_material_choice_t *choice,
                                           const deneb_material_record_t *saved)
{
    return saved->version > choice->version && saved->print_temp_c > 0 ?
           saved->print_temp_c : choice->print_temp_c;
}

int deneb_print_profile_material_print_temp(const char *guid)
{
    const deneb_print_profile_material_choice_t *choice = deneb_print_profile_builtin_from_guid(guid);
    if (!choice && !deneb_print_is_cluster_guid(guid))
        return 0;
    deneb_material_record_t record;
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    bool missing;
    DIR *entries = deneb_material_catalog_pin(guid, &record, &lease, &missing);
    if (!entries)
        return choice ? choice->print_temp_c : missing ? 0 : -1;
    bool read = deneb_material_catalog_finish(entries, &lease);
    if (choice)
        return read ? deneb_print_profile_builtin_print_temp(choice, &record) : choice->print_temp_c;
    return read ? record.print_temp_c : -1;
}

void deneb_print_profile_material_name_from_guid(const char *guid,
                                                 char *out,
                                                 size_t out_sz)
{
    size_t i;

    if (!out || out_sz == 0)
        return;

    for (i = 0; guid && *guid && i < deneb_print_profile_material_choice_count(); i++) {
        if (strcasecmp(material_choices[i].guid, guid) == 0) {
            snprintf(out, out_sz, "%s", material_choices[i].type);
            return;
        }
    }

    /* Pending job names also supply the material type for registration. */
    deneb_material_record_t record;
    if (imported_material(guid, &record) && !deneb_print_is_cluster_guid(record.type))
        snprintf(out, out_sz, "%s", record.type);
    else
        snprintf(out, out_sz, "Unknown");
}

void deneb_print_profile_material_type_from_guid(const char *guid,
                                                 char *out,
                                                 size_t out_sz)
{
    size_t i;

    if (!out || out_sz == 0)
        return;

    for (i = 0; guid && *guid && i < deneb_print_profile_material_choice_count(); i++) {
        if (strcasecmp(material_choices[i].guid, guid) == 0) {
            snprintf(out, out_sz, "%s", material_choices[i].type);
            return;
        }
    }

    snprintf(out, out_sz, "%s", DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_TYPE);
}

void deneb_print_profile_material_color_from_guid(const char *guid,
                                                  char *out,
                                                  size_t out_sz)
{
    size_t i;

    if (!out || out_sz == 0)
        return;

    for (i = 0; guid && *guid && i < deneb_print_profile_material_choice_count(); i++) {
        if (strcasecmp(material_choices[i].guid, guid) == 0) {
            snprintf(out, out_sz, "%s", material_choices[i].color);
            return;
        }
    }

    snprintf(out, out_sz, "%s", DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_COLOR);
}
