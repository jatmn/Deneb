/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_MATERIAL_BROWSER_H
#define DENEB_MATERIAL_BROWSER_H

#include "material_catalog.h"
#include "print_profile.h"
#include "print_state_rules.h"
#include "settings_store.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* Keep built-ins usable even if the card catalog cannot fit in memory. */
typedef struct {
    deneb_material_record_t builtins[DENEB_PRINT_PROFILE_BUILTIN_COUNT];
    deneb_material_record_t *entries;
    unsigned count;
    unsigned depth;
    unsigned filter[2];
    unsigned page[3];
    bool limited, unavailable, low_memory;
} material_browser_t;

static void browser_clear(material_browser_t *b)
{
    if (b->entries != b->builtins)
        free(b->entries);
    memset(b, 0, sizeof(*b));
}

/* Alphabetical, ignoring case. The exact spelling breaks a tie, so each
 * group of identical names stays together and zero still means equal. */
static int compare_label(const char *a, const char *b)
{
    int n = strcasecmp(a, b);
    return n ? n : strcmp(a, b);
}

static int compare_material(const void *a, const void *b)
{
    const deneb_material_record_t *x = a, *y = b;
    int n = compare_label(x->brand, y->brand);
    if (!n) n = compare_label(x->type, y->type);
    if (!n) n = compare_label(x->color, y->color);
    return n ? n : strcmp(x->guid, y->guid);
}

static void browser_load(material_browser_t *b)
{
    browser_clear(b);
    unsigned capacity = deneb_print_profile_material_choice_count();
    b->entries = b->builtins;
    for (unsigned i = 0; i < capacity; i++) {
        const deneb_print_profile_material_choice_t *choice = deneb_print_profile_material_choice(i);
        deneb_material_record_t *entry = &b->entries[b->count++];
        snprintf(entry->guid, sizeof(entry->guid), "%s", choice->guid);
        snprintf(entry->brand, sizeof(entry->brand), "%s", choice->brand);
        snprintf(entry->type, sizeof(entry->type), "%s", choice->type);
        snprintf(entry->color, sizeof(entry->color), "%s", choice->color);
        entry->print_temp_c = choice->print_temp_c;
    }
    unsigned builtins = b->count;
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    deneb_catalog_status_t status;
    DIR *dir = deneb_material_catalog_open(DENEB_MATERIAL_CATALOG_DIR, &lease, &status);
    b->unavailable = status != DENEB_CATALOG_OK;
    if (!dir)
        goto sort;
    int fd = dirfd(dir);
    bool failed = false;
    unsigned scanned = 0;
    for (;;) {
        errno = 0;
        struct dirent *ent = readdir(dir);
        if (!ent) {
            failed = errno != 0;
            break;
        }
        if (++scanned > 2 * DENEB_MATERIAL_CARD_LIMIT) { b->limited = true; break; }
        deneb_material_record_t item;
        if (ent->d_name[0] == '.' || deneb_material_catalog_read(fd, ent->d_name, &item) ||
            !deneb_print_is_cluster_guid(item.guid))
            continue;
        unsigned i = builtins;
        while (i < b->count && strcasecmp(item.guid, b->entries[i].guid))
            ++i;
        if (i < b->count) {
            if (deneb_material_catalog_prefer(&item, &b->entries[i]))
                b->entries[i] = item;
        } else {
            if (b->count == capacity) {
                if (b->limited || capacity == builtins + DENEB_MATERIAL_CARD_LIMIT) {
                    b->limited = true;
                    continue;
                }
                unsigned next = capacity + 32;
                if (next > builtins + DENEB_MATERIAL_CARD_LIMIT)
                    next = builtins + DENEB_MATERIAL_CARD_LIMIT;
                bool first = b->entries == b->builtins;
                deneb_material_record_t *entries = realloc(first ? NULL : b->entries,
                                                            next * sizeof(*entries));
                if (!entries) {
                    b->low_memory = true;
                    break;
                }
                if (first)
                    memcpy(entries, b->builtins, sizeof(b->builtins));
                b->entries = entries;
                capacity = next;
            }
            b->entries[b->count++] = item;
        }
    }
    b->unavailable = !deneb_material_catalog_finish(dir, &lease) || failed;
    if (b->unavailable || b->low_memory) {
        if (b->entries != b->builtins)
            free(b->entries);
        b->entries = b->builtins;
        b->count = builtins;
        b->limited = false;
        goto sort;
    }
    /* A winning identity-only version must hide any older labels. One of a
     * built-in material can only change its temperature. */
    unsigned visible = builtins;
    for (unsigned i = builtins; i < b->count; i++) {
        const deneb_print_profile_material_choice_t *choice =
            deneb_print_profile_builtin_from_guid(b->entries[i].guid);
        if (choice)
            b->entries[choice - deneb_print_profile_material_choice(0)].print_temp_c =
                deneb_print_profile_builtin_print_temp(choice, &b->entries[i]);
        else if (b->entries[i].brand[0])
            b->entries[visible++] = b->entries[i];
    }
    b->count = visible;

sort:
    qsort(b->entries, b->count, sizeof(*b->entries), compare_material);
}

static const char *browser_row(const material_browser_t *b, unsigned i)
{
    if (i >= b->count)
        return NULL;
    const deneb_material_record_t *entry = b->entries + i;
    bool same_brand = i && !strcmp(entry->brand, b->entries[i-1].brand);
    if (b->depth == 0)
        return same_brand ? NULL : entry->brand;
    if (strcmp(entry->brand, b->entries[b->filter[0]].brand))
        return NULL;
    if (b->depth == 1)
        return same_brand && !strcmp(entry->type, b->entries[i-1].type) ? NULL : entry->type;
    return strcmp(entry->type, b->entries[b->filter[1]].type) ? NULL : entry->color;
}

/* Page the visible choices, not the backing records. Multiple profiles
 * with the same brand and type form one row at the first two levels. */
enum { MATERIAL_PAGE_SIZE = 16 };
typedef struct {
    unsigned rows[MATERIAL_PAGE_SIZE];
    unsigned count, pages;
} material_page_t;

static material_page_t browser_page(const material_browser_t *b)
{
    material_page_t result = {0};
    unsigned first = b->page[b->depth] * MATERIAL_PAGE_SIZE;
    unsigned visible = 0;
    for (unsigned i = 0; i < b->count; ++i) {
        if (!browser_row(b, i))
            continue;
        if (visible++ >= first && result.count < MATERIAL_PAGE_SIZE)
            result.rows[result.count++] = i;
    }
    result.pages = (visible + MATERIAL_PAGE_SIZE - 1) / MATERIAL_PAGE_SIZE;
    return result;
}

static DIR *browser_pin(const deneb_material_record_t *entry, deneb_sd_lease_t *lease,
                        bool *stale)
{
    deneb_material_record_t now;
    DIR *dir = deneb_material_catalog_pin(entry->guid, &now, lease, stale);
    if (dir && (now.version != entry->version || compare_material(&now, entry))) {
        *stale = deneb_material_catalog_finish(dir, lease);
        return NULL;
    }
    return dir;
}

enum { MATERIAL_UNAVAILABLE = -3, MATERIAL_STALE = -4, MATERIAL_SAVED_CARD_LOST = 1 };

static inline const char *browser_save_error_key(int result)
{
    if (result == MATERIAL_UNAVAILABLE)
        return "storage.unavailable";
    if (result == MATERIAL_STALE)
        return "material.changed";
    return deneb_save_error_key(result);
}

/* From the list as loaded, so that saving reads no other file on the card. A
 * material without a known temperature can be the hottest one, so it counts as
 * that and stays recorded. */
static int browser_print_temp(const material_browser_t *b, const char *guid)
{
    for (unsigned i = 0; i < b->count; ++i)
        if (deneb_print_profile_same_material(guid, b->entries[i].guid) && b->entries[i].print_temp_c > 0)
            return b->entries[i].print_temp_c;
    return INT_MAX;
}

typedef struct {
    const material_browser_t *browser;
    const char *guid, *current;
    bool in_nozzle;
    char assignment[sizeof(DENEB_PROFILE_MATERIAL_KEY "=") + 36];
    char before[sizeof(DENEB_PROFILE_NOZZLE_MATERIAL_KEY "=") + 36];
    char *changes[3];
} browser_selection_t;

static int browser_plan(const deneb_print_profile_materials_t *now, void *context)
{
    browser_selection_t *next = context;
    if (!deneb_print_profile_same_material(now->selected, next->current))
        return MATERIAL_STALE;
    /* The material selected so far can still be in the nozzle, like one that
     * is already recorded. Keep the hotter one: both have to melt. */
    const char *older = next->in_nozzle ? "" :
        deneb_print_is_cluster_guid(now->selected) &&
        !deneb_print_profile_same_material(now->selected, next->guid) &&
        (!now->older[0] || browser_print_temp(next->browser, now->selected) >
                           browser_print_temp(next->browser, now->older)) ?
        now->selected : now->older;
    if (strcmp(older, now->older)) {
        snprintf(next->before, sizeof(next->before), DENEB_PROFILE_NOZZLE_MATERIAL_KEY "=%.36s", older);
        next->changes[1] = next->before;
    }
    return 1;
}

/* in_nozzle: the person says that clean filament of this material already came
 * out, so nothing older is left. */
static int browser_save(const material_browser_t *b, const deneb_material_record_t *entry,
                        deneb_material_guid_t current_guid, bool in_nozzle)
{
    browser_selection_t next = {.browser = b, .guid = entry->guid, .current = current_guid,
                                .in_nozzle = in_nozzle};
    next.changes[0] = next.assignment;
    if (deneb_print_profile_material_assignment(entry->guid, next.assignment, sizeof(next.assignment)))
        return -1;
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    DIR *dir = NULL;
    if (!deneb_print_profile_material_label_from_guid(entry->guid)) {
        bool stale;
        dir = browser_pin(entry, &lease, &stale);
        if (!dir)
            return stale ? MATERIAL_STALE : MATERIAL_UNAVAILABLE;
    }
    int rc = deneb_settings_save_planned(browser_plan, &next, next.changes);
    bool current = !dir || deneb_material_catalog_finish(dir, &lease);
    if (rc)
        return rc;
    /* Losing access to the profile cannot undo a confirmed UCI commit. */
    snprintf(current_guid, sizeof(deneb_material_guid_t), "%s", entry->guid);
    return current ? 0 : MATERIAL_SAVED_CARD_LOST;
}
#endif
